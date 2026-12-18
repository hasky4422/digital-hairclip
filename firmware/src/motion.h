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
struct PanelStats {
    uint32_t pixels = 0, windows = 0, skipped = 0, cached = 0, fast = 0;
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

// Bound memory and keep room for the web server. A partial loop is never
// replayed. Cache only the changed RGB565 runs, including a full first frame.
struct LoopCache {
    static constexpr size_t Limit = 3 * 1024 * 1024;
    std::unique_ptr<uint8_t, decltype(&free)> bytes{nullptr,free};
    size_t used = 0, cursor = 0;
    bool ready = false;
    void clear() {
        bytes.reset(); used = cursor = 0; ready = false;
    }
    void begin(size_t size) {
        clear();
        if (partialVideo && size <= 180000 && !radio &&
            heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > Limit + 1800000)
            bytes.reset(static_cast<uint8_t*>(ps_malloc(Limit)));
    }
    void finish() {
        if (!bytes || !used) return;
        ready = true;
        cursor = 0;
    }
    void exchange(Damage& damage, uint16_t& period) {
        if (!bytes) return;
        size_t pos = ready ? cursor : used;
        auto copy = [&](void* field, size_t length) {
            if (pos + length > (ready ? used : Limit)) return false;
            if (ready) memcpy(field, bytes.get()+pos, length);
            else memcpy(bytes.get()+pos, field, length);
            pos += length;
            return true;
        };
        if (!copy(&period,sizeof(period)) || !copy(&damage,sizeof(damage))) return clear();
        for (unsigned y=0;y<11;++y) {
            unsigned mask = damage.rows[y];
            while (mask) {
                const unsigned left = __builtin_ctz(mask);
                const unsigned width = __builtin_ctz(~(mask >> left));
                for (unsigned j=y*16; j<std::min(DisplayHeight,(y+1)*16); ++j) {
                    if (!copy(decodedFrame+j*DisplayWidth+left*16,width*32)) return clear();
                }
                mask &= ~(((1u<<width)-1)<<left);
            }
        }
        if (ready) cursor = pos == used ? 0 : pos;
        else used = pos;
    }
};
LoopCache loopCache;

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
