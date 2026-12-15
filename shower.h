#ifndef SHOWER_H
#define SHOWER_H

#include <stdbool.h>
#include <stdint.h>

enum { SHOWER_UNITS = 1024, SHOWER_DURATION = 1260, SHOWER_FRAME_MS = 42, SHOWER_TONES = 4 };

typedef struct ShowerSpark {
    int x, y;
    unsigned tone, alpha;
    bool star;
} ShowerSpark;

typedef void (*ShowerPlot)(const ShowerSpark *spark, void *target);

void shower_draw(int age, ShowerPlot plot, void *target);

#endif
