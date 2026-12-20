// Compile with C++17 and -fsyntax-only. Tests run at compile time, including
// with the ESP32-S3 cross compiler, without connecting a display.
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
