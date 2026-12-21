#ifdef NDEBUG
#undef NDEBUG  // These tests use assert even in optimized desktop builds.
#endif
// C++17. Timing checks run at compile time. Run the binary for gradient pixel checks.
#include <cassert>
#include <vector>
#include "../firmware/src/text_motion.h"

using text_motion::frame;

constexpr bool pass(unsigned width, unsigned period, int stride, unsigned count) {
    unsigned deadline = 0;
    int left = 316;
    int right = 4 - int(width);
    for (unsigned n = 0; n < count; ++n) {
        auto a = frame(320, width, period, false, deadline);
        auto b = frame(320, width, period, true, deadline);
        if (a.offset != left || b.offset != right || a.waitMs != b.waitMs) return false;
        if (a.waitMs < 16 || a.waitMs < period/count || a.waitMs > (period+count-1)/count) return false;
        // A delayed wake-up still targets the same next boundary.
        auto late = frame(320, width, period, false, deadline + n%6);
        if (late.offset != left || late.waitMs + n%6 != a.waitMs) return false;
        deadline += a.waitMs;
        left -= stride;
        right += stride;
    }
    return deadline == period && frame(320, width, period, false, deadline).offset == 316;
}

static_assert(pass(8, 30000, 1, 320));
static_assert(pass(168, 16000, 1, 480));  // 30 px/s
static_assert(pass(328, 16000, 1, 640));  // 40 px/s
static_assert(pass(648, 16000, 1, 960));  // 60 px/s
static_assert(pass(649, 16000, 2, 481));  // odd travel
static_assert(pass(4096, 1000, 74, 60));
static_assert(pass(4096, 30000, 3, 1470));

// Resume at the current position after a long stall or millis() wrapping.
static_assert(frame(320, 328, 16000, false, 16103).offset == 312);
static_assert(frame(320, 328, 16000, false, 16103).waitMs == 22);
static_assert(frame(320, 328, 16000, true, uint32_t(7U - 0xfffffff0U)).waitMs == 2);

static unsigned rgb565(unsigned r,unsigned g,unsigned b) {
    return (r>>3)<<11 | (g>>2)<<5 | (b>>3);
}

int main() {
    uint8_t bg[3*320];
    uint16_t colors[320], out[320];
    for (int i=0;i<320;++i) {
        bg[3*i]=i; bg[3*i+1]=255-i; bg[3*i+2]=3*i;
        colors[i]=rgb565(bg[3*i],bg[3*i+1],bg[3*i+2]);
    }
    for (int width : {8,168,648,4096}) {
        std::vector<uint8_t> row(4*width);
        for (int x=0;x<width;++x) {
            auto* p=row.data()+4*x;
            p[0]=x; p[1]=x*17; p[2]=x*7; p[3]=x;
            if (x>=256 && x<580) p[3]=0;
            if (x>=580 && x<930) { p[0]=86; p[1]=32; p[2]=153; p[3]=255; }
        }
        const auto original=row;
        text_motion::prepareRow(row.data(),width);
        for (int offset=-width;offset<=320;++offset) {
            for (int left : {0,17,305}) {
                const int count=320-left;
                text_motion::gradientRow(out,row.data(),width,left-offset,count,bg+3*left,colors+left);
                for (int x=left;x<320;++x) {
                    const int sx=x-offset;
                    unsigned expected=colors[x];
                    if (sx>=0 && sx<width) {
                        const auto* fg=original.data()+4*sx;
                        auto channel=[&](int c){
                            return (fg[c]*fg[3]+bg[3*x+c]*(255-fg[3])+127)/255;
                        };
                        expected=rgb565(channel(0),channel(1),channel(2));
                    }
                    assert(out[x-left]==expected);
                }
            }
        }
    }
}
