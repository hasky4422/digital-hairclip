#pragma once

#include <stdint.h>
#include <string.h>

namespace text_motion {
// Prepare one gradient row in place. Each pixel is still addressable so
// either end can be clipped without scanning from the start of the strip.
// Untouched RGBA for partial opacity, otherwise [RGB565, run length, alpha].
inline void prepareRow(uint8_t* row, unsigned width) {
    unsigned run = 0, previous = 0;
    for (unsigned x = width; x-- > 0;) {
        uint8_t* p = row + 4*x;
        if (p[3] && p[3] != 255) { run = 0; continue; }
        const uint16_t rgb = p[3] ? ((p[0] & 248) << 8) | ((p[1] & 252) << 3) | (p[2] >> 3) : 0;
        const unsigned key = (unsigned(p[3]) << 16) | rgb;
        run = key == previous && run < 255 ? run + 1 : 1;
        previous = key;
        memcpy(p, &rgb, sizeof(rgb));
        p[2] = run;
    }
}

inline void gradientRow(uint16_t* out, const uint8_t* row, int width, int sx, int count,
                        const uint8_t* bg, const uint16_t* colors) {
    int i = 0;
    while (i < count) {
        const int x = sx + i;
        const uint8_t* p = x >= 0 && x < width ? row + 4*x : nullptr;
        if (!p || !p[3]) {
            int n = p ? p[2] : (x < 0 ? -x : count-i);
            if (n > count-i) n = count-i;
            memcpy(out+i, colors+i, n*sizeof(*out));
            i += n;
        } else if (p[3] == 255) {
            uint16_t rgb;
            memcpy(&rgb, p, sizeof(rgb));
            const int end = p[2] < count-i ? i+p[2] : count;
            while (i < end) out[i++] = rgb;
        } else {
            const unsigned alpha = p[3];
            auto blend = [&](int c) {
                return (p[c]*alpha + bg[3*i+c]*(255-alpha) + 127)/255;
            };
            out[i] = ((blend(0) & 248) << 8) | ((blend(1) & 252) << 3) | (blend(2) >> 3);
            ++i;
        }
    }
}

struct Frame {
    int offset;
    uint32_t waitMs;
};

// DHT1 carries four pixels of padding at each end of the glyph strip.
// Width is 8..4096 px and period is 1000..30000 ms, validated on load.
constexpr Frame frame(uint32_t screenWidth, uint32_t width, uint32_t period,
                      bool right, uint32_t elapsed) {
    const uint32_t travel = screenWidth + width - 8;
    const uint32_t maxSteps = period * 60 / 1000;
    // Keep the stride constant. Any rounding is outside the visible pass.
    const uint32_t stride = (travel + maxSteps - 1) / maxSteps;
    const uint32_t steps = (travel + stride - 1) / stride;
    const uint32_t phase = elapsed % period;
    const uint32_t step = phase * steps / period;
    const int distance = int(step * stride);
    // Round up to the first millisecond of the next step. A late wake-up
    // shortens this wait rather than shifting every subsequent deadline.
    const uint32_t next = ((step + 1) * period + steps - 1) / steps;
    return {right ? 4 - int(width) + distance : int(screenWidth) - 4 - distance,
            next - phase};
}
}
