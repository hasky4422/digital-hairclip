// Displayed pixels are retained in decodedFrame. The MPEG reference planes
// always advance, even for frames which require no panel transactions.
constexpr uint32_t AllColumns = (1u << 20) - 1;
struct Damage {
    uint32_t rows[11]{};
    void full() { std::fill_n(rows, 11, AllColumns); }
};
struct Band {
    unsigned x, y, w, h;
    unsigned size() const { return w*h; }
};

bool partialVideo = true, forceRedraw = true;
unsigned movieMHz = 160;
uint32_t costAverage = 0;

// Learn during two passes: the cold start often runs the first pictures at
// 240 MHz, hiding their normal cost until the first replay at 160 MHz.
// A sparse set of predictable spikes is handled independently of the moving
// average. Sustained load stays under the original governor's control.
struct ReplayTiming {
    uint32_t slow[(MaxMediaFrames+31)/32]{};
    unsigned index=0, length=0, marked=0, passes=0;
    void rewind() {
        if (!index || index>MaxMediaFrames || (length && length!=index)) {
            *this = {};
            return;
        }
        length=index;
        index=0;
        if (passes<2) ++passes;
    }
    bool boost() const {
        if (!length || marked*5>length || index>length) return false;
        const unsigned i = index==length ? 0 : index;
        return slow[i/32] & (1u<<(i%32));
    }
    void record(bool missedAt160) {
        if (passes<2 && missedAt160 && index<MaxMediaFrames) {
            const uint32_t bit = 1u<<(index%32);
            if (!(slow[index/32] & bit)) {
                slow[index/32] |= bit;
                ++marked;
            }
        }
        ++index;
    }
};
ReplayTiming replayTiming;
struct PanelStats {
    uint32_t pixels = 0, windows = 0, skipped = 0, cached = 0, fast = 0;
    uint32_t videoUs = 0, deadlineUs = 0;
    uint32_t jpegFrames = 0;
    uint64_t jpegRead = 0, jpegDecode = 0, jpegSend = 0;
};
PanelStats intervalPanel, lastPanel;
Damage jpegDamage;

static void trackPanel() {
    if (!batteryLogging) return;
    intervalPanel.pixels += lastPanel.pixels;
    intervalPanel.windows += lastPanel.windows;
    intervalPanel.skipped += lastPanel.skipped;
    intervalPanel.cached += lastPanel.cached;
    intervalPanel.fast += lastPanel.fast;
}

// PSRAM-only animation format. A band begins with one flag per row.
// Only encode a row when strictly shorter. Tokens count literal RGB565
// values or copies of one exact value, including zeros in XOR rectangles.
struct PackedRow {
    static constexpr uint16_t Repeat = 0x8000;
    static unsigned pack(const uint16_t* src, unsigned width, uint16_t* dst) {
        unsigned i=0, literal=0, out=0;
        while (i+3<width) {
            const uint16_t v=src[i];
            if (src[i+1]!=v || src[i+2]!=v || src[i+3]!=v) {
                // Sample alternate starts. Missing a run only costs space.
                i+=2;
                continue;
            }
            if (i>literal) {
                const unsigned n=i-literal;
                if (out+n+3>=width) return 0;
                dst[out++]=n;
                memcpy(dst+out,src+literal,2*n);
                out+=n;
            }
            const unsigned start=i;
            i+=4;
            while (i<width && src[i]==v) ++i;
            dst[out++]=Repeat | (i-start);
            dst[out++]=v;
            literal=i;
        }
        if (!out) return 0;
        if (literal<width) {
            const unsigned n=width-literal;
            if (out+n+1>=width) return 0;
            dst[out++]=n;
            memcpy(dst+out,src+literal,2*n);
            out+=n;
        }
        return out;
    }
    static unsigned unpack(const uint16_t* src, size_t words, uint16_t* dst, unsigned width) {
        unsigned in=0, out=0;
        while (out<width) {
            if (in>=words) return 0;
            const uint16_t token=src[in++];
            const unsigned n=token & ~Repeat;
            if (!n || n>width-out) return 0;
            if (token & Repeat) {
                if (in>=words) return 0;
                std::fill_n(dst+out,n,src[in++]);
            } else {
                if (in+n>words) return 0;
                memcpy(dst+out,src+in,n*2);
                in+=n;
            }
            out+=n;
        }
        return in;
    }
};

// Keep room for the editor. MPEG needs the entire loop (reference frames).
// GIFs can resume from the file at an independent frame or block boundary.
struct LoopCache {
    static constexpr size_t Limit = 3 * 1024 * 1024;
    static constexpr size_t AnimationLimit = 6 * 1024 * 1024;
    static constexpr size_t Reserve = 1800000 + 4096;
    size_t capacity = 0;
    std::unique_ptr<uint8_t, decltype(&free)> bytes{nullptr,free};
    size_t used = 0, cursor = 0;
    size_t checkpoint = 0, resumeAt = 0;
    bool ready = false, partial = false, animation = false;
    void clear() {
        bytes.reset();
        capacity = used = cursor = checkpoint = resumeAt = 0;
        ready = partial = animation = false;
    }
    void begin(size_t size) {
        clear();
        if (size <= 180000) allocate(Limit);
    }
    void beginAnimation() {
        clear();
        animation = true;
        allocate(AnimationLimit);
    }
    void allocate(size_t limit) {
        if (!partialVideo || radio) return;
        const size_t available = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        if (available <= Reserve) return;
        const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
        size_t request = std::min({limit, available-Reserve, largest});
        // Include allocator rounding in the reserve. A fragmented heap may
        // still fit a prefix. Never grow or relocate this arena during a frame.
        request -= request % 65536;
        while (request >= 2 * DisplayWidth * DisplayHeight + 64) {
            bytes.reset(static_cast<uint8_t*>(ps_malloc(request)));
            if (bytes) { capacity = request; return; }
            request /= 2;
        }
    }
    void commitAnimationFrame(size_t nextOffset) {
        if (!bytes || partial || ready) return;
        checkpoint = used;
        resumeAt = nextOffset;
    }
    void overflow() {
        if (!checkpoint || ready) return clear();
        used = checkpoint;
        partial = true;
    }
    void finish() {
        if (!bytes || !used) return;
        ready = true;
        cursor = 0;
    }
    // A cached prefix is followed by normal decoding of the remaining
    // frames. The file is already positioned at the first uncached block.
    template <class FileType>
    bool advanceAnimation(FileType& file, size_t start, bool replay, bool boundary) {
        if (replay) {
            if (!cursor && partial) ready = false;
            return true;
        }
        if (!boundary) return true;
        const size_t next = file.position();
        commitAnimationFrame(next);
        if (next != file.size()) return true;
        finish();
        return file.seek(partial ? resumeAt : start);
    }
    // Only GIF/JPEG animations pay for packing. The tight MPEG path
    // retains its original row layout. Recheck slack between bands.
    bool pixels(size_t& pos, uint16_t* base, unsigned width, unsigned height,
                unsigned stride, uint32_t startMs, unsigned periodMs, unsigned reserveMs) {
        const size_t end=ready ? used : capacity;
        for (unsigned y=0;y<height;y+=16) {
            const unsigned rows=std::min(16u,height-y);
            const bool attempt=!ready && periodMs>reserveMs &&
                uint32_t(millis()-startMs)<periodMs-reserveMs;
            const size_t header=pos;
            uint16_t flags=0;
            if (pos+2>end) return false;
            if (ready) memcpy(&flags,bytes.get()+pos,2);
            pos+=2;
            for (unsigned r=0;r<rows;++r) {
                uint16_t* src=base+(y+r)*stride;
                if (flags & (1u<<r)) {
                    const unsigned words=PackedRow::unpack(
                        reinterpret_cast<const uint16_t*>(bytes.get()+pos),(end-pos)/2,src,width);
                    if (!words) return false;
                    pos+=words*2;
                    continue;
                }
                static uint16_t scratch[DisplayWidth];
                const unsigned packed=attempt ? PackedRow::pack(src,width,scratch) : 0;
                const unsigned length=2*(packed ? packed : width);
                if (pos+length>end) return false;
                if (ready) memcpy(src,bytes.get()+pos,length);
                else memcpy(bytes.get()+pos,packed ? scratch : src,length);
                if (packed) flags |= 1u<<r;
                pos+=length;
            }
            if (!ready) memcpy(bytes.get()+header,&flags,2);
        }
        return true;
    }
    // DHF1 rectangles include their original delay and XOR flag.
    template <class Rect>
    bool rectangle(Rect& rect, uint32_t startMs) {
        if (!bytes || (!ready && partial)) return true;
        size_t pos = ready ? cursor : used;
        if (ready) {
            if (pos + sizeof(rect) > used) return false;
            memcpy(&rect, bytes.get()+pos, sizeof(rect));
            if (!rect.w || !rect.h || rect.x+rect.w > DisplayWidth || rect.y+rect.h > DisplayHeight) return false;
        } else {
            if (pos+sizeof(rect)>capacity) { overflow(); return true; }
            memcpy(bytes.get()+pos,&rect,sizeof(rect));
        }
        pos+=sizeof(rect);
        // Canvas composition and display transfer still follow the cache fill.
        if (!pixels(pos,decodedFrame,rect.w,rect.h,rect.w,startMs,rect.duration,25)) {
            if (ready) return false;
            overflow();
        } else if (ready) cursor = pos == used ? 0 : pos;
        else used=pos;
        return true;
    }
    void exchange(Damage& damage, uint16_t& period, uint32_t startMs=0) {
        if (!bytes || (!ready && partial)) return;
        size_t pos = ready ? cursor : used;
        auto copy = [&](void* field, size_t length) {
            if (pos + length > (ready ? used : capacity)) return false;
            if (ready) memcpy(field, bytes.get()+pos, length);
            else memcpy(bytes.get()+pos, field, length);
            pos += length;
            return true;
        };
        if (!copy(&period,sizeof(period)) || !copy(&damage,sizeof(damage))) return overflow();
        for (unsigned y=0;y<11;++y) {
            unsigned mask = damage.rows[y];
            while (mask) {
                const unsigned left = __builtin_ctz(mask);
                const unsigned width = __builtin_ctz(~(mask >> left));
                if (animation) {
                    if (!pixels(pos,decodedFrame+y*16*DisplayWidth+left*16,width*16,
                                std::min(16u,DisplayHeight-y*16),DisplayWidth,startMs,period,8))
                        return overflow();
                } else for (unsigned j=y*16; j<std::min(DisplayHeight,(y+1)*16); ++j) {
                    if (!copy(decodedFrame+j*DisplayWidth+left*16,width*32)) return overflow();
                }
                mask &= ~(((1u<<width)-1)<<left);
            }
        }
        if (ready) cursor = pos == used ? 0 : pos;
        else used = pos;
    }
};
LoopCache loopCache;

static unsigned playbackClock(bool anticipate = true) {
    if (presetCpuMHz) return presetCpuMHz;
    if (anticipate && !radio && !loopCache.ready && replayTiming.boost()) return 240;
    return movieMHz;
}

static void adaptSpeed(unsigned elapsedUs, unsigned periodMs) {
    if (presetCpuMHz || radio) return;
    // Hysteresis avoids changing the clock on every I picture.
    const unsigned load = (elapsedUs/periodMs) * (movieMHz/80);
    costAverage = costAverage ? (costAverage*15 + load)/16 : load;
    if (costAverage > 1670) movieMHz = 240;
    else if (costAverage < 1330) movieMHz = 160;
}

// The bus is returned to TFT_eSPI before buttons, badges or sleep are serviced.
bool queueBand(const Band& rect, unsigned slot);
bool finishBand();

static void displayChanges(Damage damage, const plm_frame_t* source, uint32_t& convertUs) {
    const bool full = forceRedraw || !partialVideo;
    forceRedraw = false;
    if (full) damage.full();
    Band bands[6];
    unsigned n=0, pixels=0;
    for (unsigned row=0;row<11;row+=2) {
        const uint32_t columns = damage.rows[row] | (row<10 ? damage.rows[row+1] : 0);
        if (!columns) continue;
        const unsigned x=__builtin_ctz(columns)*16;
        bands[n] = {x,row*16,(32u-__builtin_clz(columns))*16-x,std::min(32u,DisplayHeight-row*16)};
        pixels += bands[n++].size();
    }
    lastPanel = {};
    lastPanel.fast = getCpuFrequencyMhz()==240;
    const auto convert = [&](unsigned y, unsigned h) {
        if (!source) return;
        const uint32_t t = micros();
        convertVideoFrame(*source,damage.rows,y,y+h);
        convertUs += uint32_t(micros()-t);
    };
    if (!n) { lastPanel.skipped=1; return; }
    // Large windows are cheaper as a single direct transfer. For smaller
    // windows, overlap conversion and packing with DMA of the previous band.
    bool direct = full || pixels > DisplayWidth*DisplayHeight*3/4;
    if (!direct) {
        for (unsigned i=0;i<n;i++) {
            convert(bands[i].y,bands[i].h);
            if (!queueBand(bands[i],i&1)) { direct=true; break; }
        }
        if (!finishBand()) direct=true;
    }
    if (direct) {
        convert(0,DisplayHeight);
        presentMotionFrame();
        pixels=DisplayWidth*DisplayHeight;
        n=1;
    }
    lastPanel.windows=n;
    lastPanel.pixels=pixels;
}
