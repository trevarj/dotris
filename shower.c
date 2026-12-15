#include "shower.h"

static uint32_t scatter(uint32_t n) {
    n ^= n >> 16;
    n *= UINT32_C(0x7feb352d);
    n ^= n >> 15;
    n *= UINT32_C(0x846ca68b);
    return n ^ (n >> 16);
}

void shower_draw(int age, ShowerPlot plot, void *target) {
    for (unsigned i = 0; i < 84; ++i) {
        uint32_t spark = scatter(i + 1);
        int flight = age - (int)(spark % 360);
        int life = 530 + (int)(spark >> 11 & 255) * 3 / 2;
        if (flight < 0 || flight >= life)
            continue;

        int t = flight * SHOWER_UNITS / life;
        int x = (int)(spark >> 20) * SHOWER_UNITS / 4096;
        int drift = (int)(spark >> 8 & 127) - 63;
        int sway = (flight + (int)(spark >> 12 & 255)) % 240;
        sway = sway <= 120 ? sway : 240 - sway;
        x += drift * t / SHOWER_UNITS + (sway - 60) / 3;
        if (x < 0 || x >= SHOWER_UNITS)
            continue;

        unsigned alpha = (unsigned)(life - flight) * 255 / 160;
        if (alpha > 255)
            alpha = 255;
        ShowerSpark dot = {
            .x = x,
            .y = t * (SHOWER_UNITS + t) / (2 * SHOWER_UNITS),
            .tone = (spark >> 18) % SHOWER_TONES,
            .alpha = alpha,
            .star = (spark >> 7 & 3) == 0,
        };
        plot(&dot, target);
    }
}
