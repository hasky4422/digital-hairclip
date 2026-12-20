#pragma once

#include <stdint.h>

namespace text_motion {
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
