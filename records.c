#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "records.h"

static char *records_path(void) {
    const char *base = getenv("XDG_STATE_HOME");
    const char *tail = "/dotris/records";
    if (!base || base[0] != '/') {
        base = getenv("HOME");
        if (!base || base[0] != '/')
            return NULL;
        tail = "/.local/state/dotris/records";
    }

    size_t base_len = strlen(base), tail_len = strlen(tail) + 1;
    char  *path = malloc(base_len + tail_len);
    if (path) {
        memcpy(path, base, base_len);
        memcpy(path + base_len, tail, tail_len);
    }
    return path;
}

static bool read_value(char **input, int64_t *value) {
    char *end;
    errno = 0;
    intmax_t n = strtoimax(*input, &end, 10);
    if (errno || end == *input || n < 0 || n > INT64_MAX || (*end && !isspace((unsigned char)*end)))
        return false;
    *input = end;
    *value = n;
    return true;
}

static bool record_end(char **input) {
    while (isspace((unsigned char)**input))
        ++*input;
    return !**input;
}

Records records_load(void) {
    Records records = { .path = records_path() };
    FILE   *file = records.path ? fopen(records.path, "r") : NULL;
    if (!file)
        return records;

    char line[96];
    if (fgets(line, sizeof(line), file)) {
        int64_t score, sprint, day = 0, dig = 0;
        char   *cursor = line;
        if (read_value(&cursor, &score) && read_value(&cursor, &sprint) &&
            (record_end(&cursor) ||
             (read_value(&cursor, &day) && day <= UINT32_MAX && read_value(&cursor, &dig) &&
              (day == 0) == (dig == 0) && record_end(&cursor)))) {
            records.best_score     = score;
            records.best_sprint_ms = sprint;
            records.best_dig_day   = (uint32_t)day;
            records.best_dig_ms    = dig;
        }
    }
    fclose(file);
    return records;
}

static bool create_parents(char *path) {
    for (char *p = path + 1; *p; ++p) {
        if (*p != '/')
            continue;
        *p = '\0';
        bool ok = mkdir(path, 0700) == 0 || errno == EEXIST;
        *p = '/';
        if (!ok)
            return false;
    }
    return true;
}

static void records_save(const Records *records) {
    if (!records->path || !create_parents(records->path))
        return;

    const char suffix[] = ".XXXXXX";
    size_t     length   = strlen(records->path);
    char      *temp     = malloc(length + sizeof(suffix));
    if (!temp)
        return;
    memcpy(temp, records->path, length);
    memcpy(temp + length, suffix, sizeof(suffix));

    int fd = mkstemp(temp);
    if (fd >= 0) {
        FILE *file = fdopen(fd, "w");
        if (file) {
            bool written = fprintf(file, "%" PRId64 " %" PRId64 " %" PRIu32 " %" PRId64 "\n",
                                   records->best_score, records->best_sprint_ms,
                                   records->best_dig_day, records->best_dig_ms) >= 0;
            if (fclose(file) != 0 || !written || rename(temp, records->path) != 0)
                unlink(temp);
        } else {
            close(fd);
            unlink(temp);
        }
    }
    free(temp);
}

void records_update(Records *records, const Game *game, uint32_t daily_day) {
    if (game->mode == GAME_MARATHON && game->score > records->best_score) {
        records->best_score = game->score;
    } else if (game->mode == GAME_SPRINT && game->status == GAME_WON &&
               (!records->best_sprint_ms || game->now_ms < records->best_sprint_ms)) {
        records->best_sprint_ms = game->now_ms;
    } else if (game->mode == GAME_DAILY_DIG && game->status == GAME_WON &&
               (daily_day > records->best_dig_day ||
                (daily_day == records->best_dig_day && game->now_ms < records->best_dig_ms))) {
        records->best_dig_day = daily_day;
        records->best_dig_ms  = game->now_ms > 0 ? game->now_ms : 1;
    } else {
        return;
    }
    records_save(records);
}
