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
    bool ready = false, partial = false;
    void clear() {
        bytes.reset();
        capacity = used = cursor = checkpoint = resumeAt = 0;
        ready = partial = false;
    }
    void begin(size_t size) {
        clear();
        if (size <= 180000) allocate(Limit);
    }
    void beginAnimation() {
        clear();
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
    // DHF1 rectangles include their original delay and XOR flag.
    template <class Rect>
    bool rectangle(Rect& rect) {
        if (!bytes || (!ready && partial)) return true;
        size_t pos = ready ? cursor : used;
        if (ready) {
            if (pos + sizeof(rect) > used) return false;
            memcpy(&rect, bytes.get()+pos, sizeof(rect));
        }
        const size_t size = size_t(rect.w)*rect.h*2;
        const size_t end = pos + sizeof(rect) + size;
        if (ready) {
            if (end > used || rect.x+rect.w > DisplayWidth || rect.y+rect.h > DisplayHeight) return false;
            memcpy(decodedFrame, bytes.get()+pos+sizeof(rect), size);
            cursor = end == used ? 0 : end;
        } else if (end > capacity) {
            overflow();
        } else {
            memcpy(bytes.get()+pos, &rect, sizeof(rect));
            memcpy(bytes.get()+pos+sizeof(rect), decodedFrame, size);
            used = end;
        }
        return true;
    }
    void exchange(Damage& damage, uint16_t& period) {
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
                for (unsigned j=y*16; j<std::min(DisplayHeight,(y+1)*16); ++j) {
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
