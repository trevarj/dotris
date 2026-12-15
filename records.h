#ifndef RECORDS_H
#define RECORDS_H

#include "dotris.h"

typedef struct Records {
    char   *path;
    int64_t best_score, best_sprint_ms, best_dig_ms;
    uint32_t best_dig_day;
} Records;

Records records_load(void);
void    records_update(Records *records, const Game *game, uint32_t daily_day);

#endif
