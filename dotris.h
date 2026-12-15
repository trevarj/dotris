#ifndef DOTRIS_H
#define DOTRIS_H

#include <stdbool.h>
#include <stdint.h>

#define VERSION           "1.0.0"
#define GRID_WIDTH        10
#define GRID_HIDDEN_ROWS  2
#define GRID_VISIBLE_ROWS 20
#define GRID_HEIGHT       (GRID_HIDDEN_ROWS + GRID_VISIBLE_ROWS)
#define NEXT_COUNT        3
#define SPRINT_LINES      40
#define DAILY_DIG_ROWS    8
#define GARBAGE_TILE      (TETRIMINO_CNT + 1)
#define PERFECT_CLEAR_BONUS 2000
#define LINES_PER_LEVEL   10
#define CLEAR_DELAY_MS    180
#define LOCK_DELAY_MS     500

typedef enum TetriminoType { I, J, L, O, S, T, Z, TETRIMINO_CNT } TetriminoType;

typedef enum TetriminoState {
    FIRST_STATE,
    SECOND_STATE,
    THIRD_STATE,
    FOURTH_STATE,
} TetriminoState;

typedef struct Tetrimino {
    TetriminoType type;
    TetriminoState state;
    const uint8_t (*states)[4][4][4];
    int x, y;
} Tetrimino;

typedef enum GameMode { GAME_MARATHON, GAME_SPRINT, GAME_DAILY_DIG, GAME_MODE_COUNT } GameMode;
typedef enum GameStatus { GAME_PLAYING, GAME_TOP_OUT, GAME_WON } GameStatus;
typedef enum GameAction {
    GAME_LEFT,
    GAME_RIGHT,
    GAME_SOFT_DROP,
    GAME_HARD_DROP,
    GAME_CW,
    GAME_CCW,
    GAME_HOLD,
} GameAction;

typedef struct Game {
    uint8_t board[GRID_HEIGHT][GRID_WIDTH];
    Tetrimino active, impact;
    TetriminoType next[NEXT_COUNT];
    int held;
    bool has_active, hold_used;
    GameMode mode;
    GameStatus status;
    int64_t score, now_ms, impact_at, clear_at;
    int level, lines, combo, last_clear, hard_drop_rows;
    bool back_to_back, perfect_clear;
    int perfect_clears, dig_remaining;
    uint32_t clear_mask, dig_mask;

    uint32_t rng;
    TetriminoType bag[TETRIMINO_CNT];
    int bag_left;
    int64_t fall_at, lock_at;
    int lock_resets;
    bool grounded;
} Game;

Tetrimino tetrimino_create(TetriminoType type);
void game_start(Game *g, GameMode mode, uint32_t seed);
void game_tick(Game *g, int64_t now_ms, bool effects);
void game_action(Game *g, GameAction action, bool effects);
int game_ghost_y(const Game *g);

#endif
