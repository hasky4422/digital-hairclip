#pragma once
#include <stdint.h>

// Called once per second with the single connected station's RSSI.
// Discovery, unknown samples and multiple clients use the original limit.
struct EditorSignal {
    unsigned strong=0;
    bool reduce(int rssi, bool reduced) {
        if (rssi>=0 || rssi<=-65) {
            strong=0;
            return false;
        }
        if (reduced) return true;
        if (rssi<-55) strong=0;
        else if (strong<3) ++strong;
        return strong==3;
    }
};

// Short video gaps only. Never move a frame deadline. Reserve time for
// sleep exit and housekeeping, and back off if a wake-up is too slow.
struct VideoNap {
    uint32_t guardUs=1000;
    unsigned cooldown=0;
    uint32_t request(int32_t remainingUs) {
        if (cooldown) { --cooldown; return 0; }
        if (remainingUs<int32_t(guardUs+1600)) return 0;
        return remainingUs-guardUs;
    }
    void record(bool slept, uint32_t elapsedUs, uint32_t requestedUs) {
        if (!slept || elapsedUs>=requestedUs+guardUs) {
            cooldown=64;
            guardUs=1600;
        } else if (elapsedUs>requestedUs+guardUs-400 && guardUs<1600) {
            guardUs+=200;
        }
    }
};
