#include <string.h>

#include "dotris.h"

#define LOCK_RESETS 15

static uint32_t random_index(uint32_t *rng, uint32_t count) {
    uint32_t limit = UINT32_MAX - UINT32_MAX % count;
    do {
        *rng ^= *rng << 13;
        *rng ^= *rng >> 17;
        *rng ^= *rng << 5;
    } while (*rng > limit);
    return *rng % count;
}

static TetriminoType draw_piece(Game *g) {
    if (!g->bag_left) {
        for (int i = 0; i < TETRIMINO_CNT; ++i)
            g->bag[i] = (TetriminoType)i;
        g->bag_left = TETRIMINO_CNT;
    }
    int i = random_index(&g->rng, g->bag_left);
    TetriminoType type = g->bag[i];
    g->bag[i] = g->bag[--g->bag_left];
    return type;
}

static TetriminoType take_next(Game *g) {
    TetriminoType type = g->next[0];
    for (int i = 1; i < NEXT_COUNT; ++i)
        g->next[i - 1] = g->next[i];
    g->next[NEXT_COUNT - 1] = draw_piece(g);
    return type;
}

static int gravity_ms(int level) {
    static const int intervals[] = {1000, 800, 640, 510, 410, 330, 260, 210, 170, 130, 100, 80, 65, 50};
    int count = sizeof(intervals) / sizeof(intervals[0]);
    return intervals[level < count ? level - 1 : count - 1];
}

static bool fits(const Game *g, TetriminoState state, int x, int y) {
    const uint8_t (*cells)[4] = (*g->active.states)[state];
    for (int dy = 0; dy < 4; ++dy) {
        for (int dx = 0; dx < 4; ++dx) {
            if (!cells[dy][dx])
                continue;
            if (x + dx < 0 || x + dx >= GRID_WIDTH || y + dy < 0 || y + dy >= GRID_HEIGHT ||
                g->board[y + dy][x + dx])
                return false;
        }
    }
    return true;
}

int game_ghost_y(const Game *g) {
    const Tetrimino *t = &g->active;
    int y = t->y;
    while (fits(g, t->state, t->x, y + 1))
        ++y;
    return y;
}

static void moved(Game *g) {
    const Tetrimino *t = &g->active;
    bool was_grounded = g->grounded;
    g->grounded = !fits(g, t->state, t->x, t->y + 1);
    if (!was_grounded && !g->grounded)
        return;
    if (g->lock_resets < LOCK_RESETS) {
        g->lock_at = g->now_ms + LOCK_DELAY_MS;
        if (was_grounded)
            ++g->lock_resets;
    } else if (g->lock_at < g->now_ms) {
        g->lock_at = g->now_ms;
    }
    if (!g->grounded) {
        g->fall_at = g->now_ms + gravity_ms(g->level);
        if (g->lock_resets == LOCK_RESETS && g->fall_at > g->lock_at)
            g->fall_at = g->lock_at;
    }
}

static void spawn(Game *g, TetriminoType type) {
    g->active = tetrimino_create(type);
    g->has_active = fits(g, g->active.state, g->active.x, g->active.y);
    if (!g->has_active) {
        g->status = GAME_TOP_OUT;
        return;
    }
    g->fall_at = g->now_ms + gravity_ms(g->level);
    g->lock_resets = 0;
    g->grounded = false;
    moved(g);
}

static void seed_garbage(Game *g) {
    uint32_t rng = g->rng * UINT32_C(0x85ebca6b);
    int upper_hole = random_index(&rng, GRID_WIDTH);
    int lower_hole = random_index(&rng, GRID_WIDTH - 1);
    lower_hole += lower_hole >= upper_hole;
    for (int y = GRID_HEIGHT - DAILY_DIG_ROWS; y < GRID_HEIGHT; ++y) {
        memset(g->board[y], GARBAGE_TILE, sizeof(g->board[y]));
        int hole = y < GRID_HEIGHT - DAILY_DIG_ROWS / 2 ? upper_hole : lower_hole;
        g->board[y][hole] = 0;
        g->dig_mask |= UINT32_C(1) << y;
    }
    g->dig_remaining = DAILY_DIG_ROWS;
}

void game_start(Game *g, GameMode mode, uint32_t seed) {
    *g = (Game){
        .mode = mode,
        .status = GAME_PLAYING,
        .level = 1,
        .held = -1,
        .impact_at = -1,
        .clear_at = -1,
        .rng = seed ? seed : UINT32_C(0x9e3779b9),
    };
    if (mode == GAME_DAILY_DIG)
        seed_garbage(g);
    for (int i = 0; i < NEXT_COUNT; ++i)
        g->next[i] = draw_piece(g);
    spawn(g, take_next(g));
}

static bool try_move(Game *g, TetriminoState state, int x, int y) {
    if (!fits(g, state, x, y))
        return false;
    g->active.state = state;
    g->active.x = x;
    g->active.y = y;
    moved(g);
    return true;
}

typedef struct Kick {
    int8_t x, y;
} Kick;

static void rotate(Game *g, int direction) {
    static const Kick cw[4][5] = {
        {{0, 0}, {-1, 0}, {-1, -1}, {0, 2}, {-1, 2}},
        {{0, 0}, {1, 0}, {1, 1}, {0, -2}, {1, -2}},
        {{0, 0}, {1, 0}, {1, -1}, {0, 2}, {1, 2}},
        {{0, 0}, {-1, 0}, {-1, 1}, {0, -2}, {-1, -2}},
    };
    static const Kick cw_i[4][5] = {
        {{0, 0}, {-2, 0}, {1, 0}, {-2, 1}, {1, -2}},
        {{0, 0}, {-1, 0}, {2, 0}, {-1, -2}, {2, 1}},
        {{0, 0}, {2, 0}, {-1, 0}, {2, -1}, {-1, 2}},
        {{0, 0}, {1, 0}, {-2, 0}, {1, 2}, {-2, -1}},
    };
    const Tetrimino *t = &g->active;
    TetriminoState next = (t->state + 4 + direction) % 4;
    int from = direction > 0 ? t->state : next;
    const Kick *kicks = t->type == I ? cw_i[from] : cw[from];
    for (int i = 0; i < 5; ++i) {
        if (try_move(g, next, t->x + direction * kicks[i].x, t->y + direction * kicks[i].y))
            return;
    }
}

static void finish_clear(Game *g) {
    int dest = GRID_HEIGHT;
    uint32_t dig_mask = 0;
    for (int y = GRID_HEIGHT - 1; y >= 0; --y) {
        uint32_t row = UINT32_C(1) << y;
        if (g->clear_mask & row)
            continue;
        if (--dest != y)
            memcpy(g->board[dest], g->board[y], sizeof(g->board[y]));
        if (g->dig_mask & row)
            dig_mask |= UINT32_C(1) << dest;
    }
    memset(g->board, 0, dest * sizeof(g->board[0]));
    g->dig_mask = dig_mask;
    g->clear_mask = 0;
    if (g->status == GAME_PLAYING)
        spawn(g, take_next(g));
}

static bool is_perfect_clear(const Game *g) {
    static const uint8_t empty[GRID_WIDTH];
    for (int y = 0; y < GRID_HEIGHT; ++y) {
        if (!(g->clear_mask & (UINT32_C(1) << y)) &&
            memcmp(g->board[y], empty, sizeof(empty)))
            return false;
    }
    return true;
}

static void score_clear(Game *g, int count) {
    static const int base[] = {0, 40, 100, 300, 1200};
    g->back_to_back = count == 4 && g->last_clear == 4;
    g->last_clear = count;
    g->clear_at = g->now_ms;
    g->perfect_clear = is_perfect_clear(g);
    g->perfect_clears += g->perfect_clear;
    g->score += (base[count] + 50LL * g->combo + (g->back_to_back ? 600 : 0) +
                 (g->perfect_clear ? PERFECT_CLEAR_BONUS : 0)) * g->level;
    ++g->combo;
    g->lines += count;
    g->level = 1 + g->lines / LINES_PER_LEVEL;
    if ((g->mode == GAME_SPRINT && g->lines >= SPRINT_LINES) ||
        (g->mode == GAME_DAILY_DIG && !g->dig_remaining))
        g->status = GAME_WON;
}

static void lock_piece(Game *g, int drop_rows, bool effects) {
    const Tetrimino *t = &g->active;
    g->impact = *t;
    g->impact_at = g->now_ms;
    g->hard_drop_rows = drop_rows;
    g->has_active = false;
    g->hold_used = false;
    int cleared = 0;
    bool visible = false;
    for (int dy = 0; dy < 4; ++dy) {
        int y = t->y + dy;
        bool occupied = false;
        for (int dx = 0; dx < 4; ++dx) {
            if ((*t->states)[t->state][dy][dx]) {
                g->board[y][t->x + dx] = t->type + 1;
                occupied = true;
            }
        }
        if (!occupied)
            continue;
        if (y >= GRID_HIDDEN_ROWS)
            visible = true;
        if (!memchr(g->board[y], 0, sizeof(g->board[y]))) {
            uint32_t row = UINT32_C(1) << y;
            g->clear_mask |= row;
            if (g->dig_mask & row) {
                g->dig_mask &= ~row;
                --g->dig_remaining;
            }
            ++cleared;
        }
    }
    if (cleared) {
        score_clear(g, cleared);
        if (!effects || g->status == GAME_WON)
            finish_clear(g);
    } else {
        g->combo = 0;
        if (!visible)
            g->status = GAME_TOP_OUT;
        else
            spawn(g, take_next(g));
    }
}

void game_tick(Game *g, int64_t now_ms, bool effects) {
    while (g->status == GAME_PLAYING) {
        int64_t event = g->grounded ? g->lock_at : g->fall_at;
        if (g->clear_mask)
            event = effects ? g->clear_at + CLEAR_DELAY_MS : g->now_ms;
        if (event > now_ms) {
            g->now_ms = now_ms;
            return;
        }
        g->now_ms = event;
        if (g->clear_mask) {
            finish_clear(g);
        } else if (g->grounded) {
            lock_piece(g, 0, effects);
        } else {
            ++g->active.y;
            g->fall_at = event + gravity_ms(g->level);
            moved(g);
        }
    }
}

void game_action(Game *g, GameAction action, bool effects) {
    if (!g->has_active)
        return;
    Tetrimino *t = &g->active;
    switch (action) {
    case GAME_LEFT:
    case GAME_RIGHT:
        try_move(g, t->state, t->x + (action == GAME_LEFT ? -1 : 1), t->y);
        break;
    case GAME_SOFT_DROP:
        if (!g->grounded) {
            ++t->y;
            ++g->score;
            moved(g);
        }
        break;
    case GAME_HARD_DROP: {
        int y = game_ghost_y(g);
        int rows = y - t->y;
        t->y = y;
        g->score += 2 * rows;
        lock_piece(g, rows, effects);
        break;
    }
    case GAME_CW:
    case GAME_CCW:
        rotate(g, action == GAME_CW ? 1 : -1);
        break;
    case GAME_HOLD:
        if (!g->hold_used) {
            TetriminoType replacement = g->held < 0 ? take_next(g) : (TetriminoType)g->held;
            g->held = t->type;
            g->hold_used = true;
            spawn(g, replacement);
        }
        break;
    }
}
