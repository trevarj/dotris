#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <check.h>

#include "dotris.h"

#define STEP_MS 16
#define TIME_LIMIT_MS 30000

static void assert_board(const Game *g, const void *expected_board) {
    const uint8_t (*expected)[GRID_WIDTH] = (const uint8_t (*)[GRID_WIDTH])expected_board;
    for (int y = 0; y < GRID_HEIGHT; ++y) {
        for (int x = 0; x < GRID_WIDTH; ++x) {
            ck_assert_msg(g->board[y][x] == expected[y][x],
                          "board[%d][%d]: got %u, expected %u", y, x,
                          (unsigned)g->board[y][x], (unsigned)expected[y][x]);
        }
    }
}

static void assert_piece(const Tetrimino *actual, const Tetrimino *expected) {
    ck_assert_int_eq(actual->type, expected->type);
    ck_assert_int_eq(actual->state, expected->state);
    ck_assert_int_eq(actual->x, expected->x);
    ck_assert_int_eq(actual->y, expected->y);
}

static void assert_queue(const Game *g, const TetriminoType expected[NEXT_COUNT]) {
    for (int i = 0; i < NEXT_COUNT; ++i)
        ck_assert_int_eq(g->next[i], expected[i]);
}

static void assert_queue_advanced(const Game *g, const TetriminoType previous[NEXT_COUNT]) {
    ck_assert(g->has_active);
    ck_assert_int_eq(g->active.type, previous[0]);
    for (int i = 1; i < NEXT_COUNT; ++i)
        ck_assert_int_eq(g->next[i - 1], previous[i]);
}

static bool fits(const Game *g, const Tetrimino *p) {
    for (int dy = 0; dy < 4; ++dy) {
        for (int dx = 0; dx < 4; ++dx) {
            if (!(*p->states)[p->state][dy][dx])
                continue;
            int x = p->x + dx;
            int y = p->y + dy;
            if (x < 0 || x >= GRID_WIDTH || y < 0 || y >= GRID_HEIGHT || g->board[y][x])
                return false;
        }
    }
    return true;
}

static Tetrimino piece_at(Tetrimino p, int left, int top) {
    int min_x = 4;
    int min_y = 4;
    for (int dy = 0; dy < 4; ++dy) {
        for (int dx = 0; dx < 4; ++dx) {
            if ((*p.states)[p.state][dy][dx]) {
                if (dx < min_x)
                    min_x = dx;
                if (dy < min_y)
                    min_y = dy;
            }
        }
    }
    p.x = left - min_x;
    p.y = top - min_y;
    return p;
}

static Tetrimino square_at(int left, int top) {
    return piece_at(tetrimino_create(O), left, top);
}

static void fill_square_well(Game *g, int bottom, int count) {
    const int gap = GRID_WIDTH / 2 - 1;
    for (int y = bottom - count; y < bottom; ++y) {
        for (int x = 0; x < GRID_WIDTH; ++x) {
            if (x != gap && x != gap + 1)
                g->board[y][x] = J + 1;
        }
    }
}

static void prepare_clear(Game *g, int count) {
    memset(g->board, 0, sizeof g->board);
    g->active = square_at(GRID_WIDTH / 2 - 1, GRID_HEIGHT - 6);
    fill_square_well(g, GRID_HEIGHT, count);
}

static void clear_instantly(Game *g, int count) {
    prepare_clear(g, count);
    game_action(g, GAME_HARD_DROP, false);
}

START_TEST(test_bag_queue_and_seed_replay) {
    Game first, replay, other;
    game_start(&first, GAME_MARATHON, 137);
    game_start(&other, GAME_MARATHON, 987654321);
    game_start(&replay, GAME_MARATHON, 137);

    bool different_seed_changed_order = false;
    for (int bag = 0; bag < 3; ++bag) {
        unsigned seen = 0;
        for (int i = 0; i < TETRIMINO_CNT; ++i) {
            ck_assert(first.has_active && replay.has_active && other.has_active);
            ck_assert_int_eq(first.status, GAME_PLAYING);
            assert_piece(&first.active, &replay.active);
            assert_queue(&first, replay.next);
            if (first.active.type != other.active.type)
                different_seed_changed_order = true;

            ck_assert((unsigned)first.active.type < TETRIMINO_CNT);
            unsigned piece = 1u << first.active.type;
            ck_assert((seen & piece) == 0);
            seen |= piece;

            TetriminoType previous[NEXT_COUNT];
            memcpy(previous, first.next, sizeof previous);
            memset(first.board, 0, sizeof first.board);
            memset(replay.board, 0, sizeof replay.board);
            memset(other.board, 0, sizeof other.board);
            game_action(&first, GAME_HARD_DROP, false);
            game_action(&other, GAME_HARD_DROP, false);
            game_action(&replay, GAME_HARD_DROP, false);
            assert_queue_advanced(&first, previous);
        }
        ck_assert_uint_eq(seen, (1u << TETRIMINO_CNT) - 1u);
    }
    ck_assert(different_seed_changed_order);
}
END_TEST

static uint32_t row_mask(int top, int count) {
    return ((UINT32_C(1) << count) - 1) << top;
}

static int garbage_gap(const Game *g, int y) {
    int gap = -1;
    for (int x = 0; x < GRID_WIDTH; ++x) {
        if (g->board[y][x]) {
            ck_assert_int_eq(g->board[y][x], GARBAGE_TILE);
        } else {
            ck_assert_int_eq(gap, -1);
            gap = x;
        }
    }
    ck_assert_int_ge(gap, 0);
    return gap;
}

static Tetrimino vertical_i_at(int left, int top) {
    Tetrimino piece = tetrimino_create(I);
    piece.state = SECOND_STATE;
    return piece_at(piece, left, top);
}

START_TEST(test_daily_dig_seed_replay_and_garbage_tiers) {
    const uint32_t dates[] = {20240229, 20240301, 20261215, 20261216, 20261231, 20270101};
    const int first = GRID_HEIGHT - 8;
    int first_upper = -1, first_lower = -1;
    bool changed = false;
    for (unsigned i = 0; i < sizeof dates / sizeof dates[0]; ++i) {
        Game dig, replay;
        game_start(&dig, GAME_DAILY_DIG, dates[i]);
        game_start(&replay, GAME_DAILY_DIG, dates[i]);
        ck_assert_int_eq(dig.status, GAME_PLAYING);
        ck_assert(dig.has_active && replay.has_active);
        assert_board(&dig, replay.board);
        assert_piece(&dig.active, &replay.active);
        assert_queue(&dig, replay.next);
        ck_assert_int_eq(dig.dig_remaining, 8);
        ck_assert_uint_eq(dig.dig_mask, row_mask(first, 8));

        for (int y = 0; y < first; ++y) {
            for (int x = 0; x < GRID_WIDTH; ++x)
                ck_assert_int_eq(dig.board[y][x], 0);
        }
        int upper = garbage_gap(&dig, first);
        int lower = garbage_gap(&dig, first + 4);
        ck_assert_int_ne(upper, lower);
        for (int offset = 1; offset < 4; ++offset) {
            ck_assert_int_eq(garbage_gap(&dig, first + offset), upper);
            ck_assert_int_eq(garbage_gap(&dig, first + 4 + offset), lower);
        }
        if (!i) {
            first_upper = upper;
            first_lower = lower;
        } else if (upper != first_upper || lower != first_lower) {
            changed = true;
        }
    }
    ck_assert_msg(changed, "all tested UTC dates had the same garbage pattern");
}
END_TEST

START_TEST(test_daily_dig_garbage_does_not_change_piece_sequence) {
    const uint32_t date = 20261215;
    Game dig, marathon;
    game_start(&dig, GAME_DAILY_DIG, date);
    game_start(&marathon, GAME_MARATHON, date);

    const int shelf = GRID_HEIGHT - DAILY_DIG_ROWS - 1;
    for (int i = 0; i < 3 * TETRIMINO_CNT; ++i) {
        ck_assert(dig.has_active && marathon.has_active);
        ck_assert_int_eq(dig.active.type, marathon.active.type);
        assert_queue(&dig, marathon.next);

        memset(dig.board, 0, (shelf + 1) * sizeof dig.board[0]);
        memset(marathon.board, 0, sizeof marathon.board);
        dig.board[shelf][GRID_WIDTH / 2 - 1] = J + 1;
        game_action(&dig, GAME_HARD_DROP, false);
        game_action(&marathon, GAME_HARD_DROP, false);
    }
}
END_TEST

START_TEST(test_daily_dig_tags_follow_rows_after_lower_clear) {
    Game dig;
    game_start(&dig, GAME_DAILY_DIG, 20261215);
    const int first = GRID_HEIGHT - DAILY_DIG_ROWS;
    const uint32_t initial_mask = dig.dig_mask;
    uint8_t expected[GRID_HEIGHT][GRID_WIDTH];
    memcpy(expected, dig.board, sizeof expected);

    memmove(dig.board + first - 2, dig.board + first, DAILY_DIG_ROWS * sizeof dig.board[0]);
    dig.dig_mask >>= 2;
    memset(dig.board + GRID_HEIGHT - 2, 0, 2 * sizeof dig.board[0]);
    fill_square_well(&dig, GRID_HEIGHT, 2);
    dig.active = square_at(GRID_WIDTH / 2 - 1, GRID_HEIGHT - 2);
    game_action(&dig, GAME_HARD_DROP, true);
    ck_assert_uint_eq(dig.clear_mask, row_mask(GRID_HEIGHT - 2, 2));
    ck_assert_int_eq(dig.dig_remaining, DAILY_DIG_ROWS);
    ck_assert_int_eq(dig.status, GAME_PLAYING);

    game_tick(&dig, dig.clear_at + CLEAR_DELAY_MS, true);
    ck_assert_uint_eq(dig.clear_mask, 0);
    ck_assert_uint_eq(dig.dig_mask, initial_mask);
    ck_assert_int_eq(dig.dig_remaining, DAILY_DIG_ROWS);
    ck_assert_int_eq(dig.lines, 2);
    assert_board(&dig, expected);

    dig.active = vertical_i_at(garbage_gap(&dig, first), first - 1);
    game_action(&dig, GAME_HARD_DROP, false);
    ck_assert_int_eq(dig.lines, 6);
    ck_assert_int_eq(dig.dig_remaining, 4);
    ck_assert_uint_eq(dig.dig_mask, row_mask(GRID_HEIGHT - 4, 4));
    memset(expected + first, 0, 4 * sizeof expected[0]);
    assert_board(&dig, expected);
}
END_TEST

START_TEST(test_daily_dig_wins_on_last_tag_at_lock_time) {
    Game dig;
    game_start(&dig, GAME_DAILY_DIG, 20261215);
    const int first = GRID_HEIGHT - DAILY_DIG_ROWS;
    const uint32_t initial_mask = dig.dig_mask;
    uint8_t initial_board[GRID_HEIGHT][GRID_WIDTH];
    memcpy(initial_board, dig.board, sizeof initial_board);
    for (int lines = 0; lines < DAILY_DIG_ROWS; lines += 2) {
        fill_square_well(&dig, first, 2);
        dig.active = square_at(GRID_WIDTH / 2 - 1, first - 6);
        game_action(&dig, GAME_HARD_DROP, false);
        ck_assert_int_eq(dig.lines, lines + 2);
        ck_assert_int_eq(dig.status, GAME_PLAYING);
        ck_assert_int_eq(dig.dig_remaining, DAILY_DIG_ROWS);
        ck_assert_uint_eq(dig.dig_mask, initial_mask);
        assert_board(&dig, initial_board);
    }

    dig.active = vertical_i_at(garbage_gap(&dig, first), first - 1);
    game_action(&dig, GAME_HARD_DROP, false);
    ck_assert_int_eq(dig.status, GAME_PLAYING);
    ck_assert_int_eq(dig.dig_remaining, 4);
    ck_assert_int_eq(dig.lines, DAILY_DIG_ROWS + 4);

    const int64_t grounded_ms = 321;
    const int64_t finish_ms = grounded_ms + LOCK_DELAY_MS;
    game_tick(&dig, grounded_ms, true);
    dig.active = vertical_i_at(garbage_gap(&dig, GRID_HEIGHT - 4), GRID_HEIGHT - 5);
    game_action(&dig, GAME_SOFT_DROP, true);
    game_tick(&dig, finish_ms - 1, true);
    ck_assert_int_eq(dig.status, GAME_PLAYING);
    ck_assert_int_eq(dig.dig_remaining, 4);

    Game instant = dig;
    game_tick(&instant, finish_ms, false);
    game_tick(&dig, finish_ms + STEP_MS, true);
    ck_assert_int_eq(instant.status, GAME_WON);
    ck_assert_int_eq(dig.status, GAME_WON);
    ck_assert(!dig.has_active);
    ck_assert_uint_eq(dig.clear_mask, 0);
    ck_assert_uint_eq(dig.dig_mask, 0);
    ck_assert_int_eq(dig.dig_remaining, 0);
    ck_assert_int_eq(dig.lines, 2 * DAILY_DIG_ROWS);
    ck_assert(dig.now_ms == finish_ms);
    ck_assert(dig.clear_at == finish_ms);
    ck_assert(instant.now_ms == finish_ms);
    ck_assert(dig.score == instant.score);
    ck_assert(dig.perfect_clear);
    ck_assert_int_eq(dig.perfect_clears, 1);
    assert_board(&dig, (uint8_t[GRID_HEIGHT][GRID_WIDTH]){{0}});
}
END_TEST

START_TEST(test_hold_once_then_swap_without_consuming_queue) {
    Game g;
    game_start(&g, GAME_MARATHON, 81);
    Tetrimino original = g.active;
    TetriminoType previous[NEXT_COUNT];
    memcpy(previous, g.next, sizeof previous);
    ck_assert_int_eq(g.held, -1);

    game_action(&g, GAME_LEFT, false);
    game_action(&g, GAME_SOFT_DROP, false);
    game_action(&g, GAME_CW, false);
    ck_assert(g.active.x != original.x || g.active.y != original.y ||
              g.active.state != original.state);
    game_action(&g, GAME_HOLD, false);
    ck_assert_int_eq(g.held, original.type);
    ck_assert(g.hold_used);
    assert_queue_advanced(&g, previous);
    Tetrimino replacement = g.active;
    memcpy(previous, g.next, sizeof previous);

    game_action(&g, GAME_HOLD, false);
    assert_piece(&g.active, &replacement);
    assert_queue(&g, previous);
    ck_assert_int_eq(g.held, original.type);

    game_action(&g, GAME_HARD_DROP, false);
    ck_assert(!g.hold_used);
    assert_queue_advanced(&g, previous);
    TetriminoType outgoing = g.active.type;
    memcpy(previous, g.next, sizeof previous);
    game_action(&g, GAME_HOLD, false);
    ck_assert(g.has_active && g.hold_used);
    assert_piece(&g.active, &original);
    ck_assert_int_eq(g.held, outgoing);
    assert_queue(&g, previous);

    game_action(&g, GAME_HOLD, false);
    assert_piece(&g.active, &original);
    ck_assert_int_eq(g.held, outgoing);
    assert_queue(&g, previous);
}
END_TEST

START_TEST(test_ghost_and_drop_score_on_a_stack) {
    Game g;
    game_start(&g, GAME_MARATHON, 25);
    g.active = square_at(2, 4);
    g.score = INT32_MAX - 1;
    g.board[GRID_HEIGHT - 3][2] = S + 1;
    uint8_t expected[GRID_HEIGHT][GRID_WIDTH] = {{0}};
    expected[GRID_HEIGHT - 3][2] = S + 1;

    Tetrimino before = g.active;
    TetriminoType preview[NEXT_COUNT];
    memcpy(preview, g.next, sizeof preview);
    int64_t score = g.score;
    int distance = GRID_HEIGHT - 5 - 4;
    ck_assert_int_eq(game_ghost_y(&g), before.y + distance);
    assert_piece(&g.active, &before);
    assert_queue(&g, preview);
    assert_board(&g, expected);
    ck_assert(g.score == score);

    game_action(&g, GAME_SOFT_DROP, false);
    ck_assert_int_eq(g.active.y, before.y + 1);
    ck_assert(g.score == score + 1);
    assert_board(&g, expected);

    game_action(&g, GAME_HARD_DROP, false);
    ck_assert_int_eq(g.hard_drop_rows, distance - 1);
    ck_assert(g.score == score + 1 + 2 * (distance - 1));
    ck_assert_int_eq(g.lines, 0);
    for (int y = GRID_HEIGHT - 5; y < GRID_HEIGHT - 3; ++y) {
        expected[y][2] = O + 1;
        expected[y][3] = O + 1;
    }
    assert_board(&g, expected);
}
END_TEST

START_TEST(test_level_rollover_preserves_board_and_excess_lines) {
    Game g;
    game_start(&g, GAME_MARATHON, 45);
    int starting_level = g.level;
    for (int i = 0; i < (LINES_PER_LEVEL - 2) / 2; ++i)
        clear_instantly(&g, 2);
    clear_instantly(&g, 1);
    ck_assert_int_eq(g.lines, LINES_PER_LEVEL - 1);
    ck_assert_int_eq(g.level, starting_level);

    prepare_clear(&g, 2);
    g.board[0][0] = L + 1;
    g.board[1][GRID_WIDTH - 1] = Z + 1;
    g.board[GRID_HEIGHT - 4][1] = S + 1;
    game_action(&g, GAME_HARD_DROP, false);
    ck_assert_int_eq(g.last_clear, 2);
    ck_assert_int_eq(g.lines, LINES_PER_LEVEL + 1);
    ck_assert_int_eq(g.level, starting_level + 1);
    ck_assert_int_eq(g.status, GAME_PLAYING);
    uint8_t expected[GRID_HEIGHT][GRID_WIDTH] = {{0}};
    expected[2][0] = L + 1;
    expected[3][GRID_WIDTH - 1] = Z + 1;
    expected[GRID_HEIGHT - 2][1] = S + 1;
    assert_board(&g, expected);

    for (int i = 0; i < (LINES_PER_LEVEL - 2) / 2; ++i)
        clear_instantly(&g, 2);
    ck_assert_int_eq(g.lines, 2 * LINES_PER_LEVEL - 1);
    ck_assert_int_eq(g.level, starting_level + 1);
    clear_instantly(&g, 1);
    ck_assert_int_eq(g.lines, 2 * LINES_PER_LEVEL);
    ck_assert_int_eq(g.level, starting_level + 2);
}
END_TEST

START_TEST(test_nonadjacent_clears_keep_the_row_between_them) {
    Game g;
    game_start(&g, GAME_MARATHON, 99);
    g.active = piece_at(tetrimino_create(I), 2, 6);
    game_action(&g, GAME_CW, false);
    const int gap = GRID_WIDTH / 2;
    g.active = piece_at(g.active, gap, GRID_HEIGHT - 8);
    for (int y = GRID_HEIGHT - 3; y < GRID_HEIGHT; y += 2) {
        for (int x = 0; x < GRID_WIDTH; ++x) {
            if (x != gap)
                g.board[y][x] = J + 1;
        }
    }
    g.board[GRID_HEIGHT - 2][0] = T + 1;

    game_action(&g, GAME_HARD_DROP, false);
    ck_assert_int_eq(g.lines, 2);
    ck_assert_uint_eq(g.clear_mask, 0);
    uint8_t expected[GRID_HEIGHT][GRID_WIDTH] = {{0}};
    expected[GRID_HEIGHT - 2][gap] = I + 1;
    expected[GRID_HEIGHT - 1][gap] = I + 1;
    expected[GRID_HEIGHT - 1][0] = T + 1;
    assert_board(&g, expected);
}
END_TEST

static void block_spawn(Game *g, const Tetrimino *spawn) {
    for (int dy = 0; dy < 4; ++dy) {
        for (int dx = 0; dx < 4; ++dx) {
            if ((*spawn->states)[spawn->state][dy][dx] && spawn->y + dy >= 0) {
                g->board[spawn->y + dy][spawn->x + dx] = Z + 1;
                return;
            }
        }
    }
    ck_abort_msg("spawn has no cells in the board to obstruct");
}

START_TEST(test_hard_drop_tops_out_on_blocked_spawn) {
    Game g;
    game_start(&g, GAME_MARATHON, 137);
    g.active = square_at(0, 7);
    Game open = g;
    game_action(&open, GAME_HARD_DROP, false);
    ck_assert(open.has_active);
    block_spawn(&g, &open.active);

    uint8_t expected[GRID_HEIGHT][GRID_WIDTH];
    memcpy(expected, g.board, sizeof expected);
    for (int y = GRID_HEIGHT - 2; y < GRID_HEIGHT; ++y) {
        expected[y][0] = O + 1;
        expected[y][1] = O + 1;
    }
    game_action(&g, GAME_HARD_DROP, false);
    ck_assert_int_eq(g.status, GAME_TOP_OUT);
    ck_assert(!g.has_active);
    assert_board(&g, expected);
}
END_TEST

START_TEST(test_hold_tops_out_on_blocked_spawn) {
    for (int occupied = 0; occupied <= 1; ++occupied) {
        Game g;
        game_start(&g, GAME_MARATHON, 137);
        if (occupied) {
            game_action(&g, GAME_HOLD, false);
            game_action(&g, GAME_HARD_DROP, false);
        }
        ck_assert(g.has_active && !g.hold_used);
        g.active.y = 7;

        Game open = g;
        game_action(&open, GAME_HOLD, false);
        ck_assert(open.has_active);
        block_spawn(&g, &open.active);
        uint8_t expected[GRID_HEIGHT][GRID_WIDTH];
        memcpy(expected, g.board, sizeof expected);

        game_action(&g, GAME_HOLD, false);
        ck_assert_int_eq(g.status, GAME_TOP_OUT);
        ck_assert(!g.has_active);
        assert_board(&g, expected);
    }
}
END_TEST

static void assert_wall_kick(const Game *empty, GameAction action, TetriminoState target) {
    for (int direction = -1; direction <= 1; direction += 2) {
        Game g = *empty;
        Tetrimino wall = g.active;
        while (fits(&g, &wall))
            wall.x += direction;
        wall.x -= direction;
        Tetrimino without_kick = wall;
        without_kick.state = target;
        if (fits(&g, &without_kick))
            continue;

        g.active = wall;
        game_action(&g, action, false);
        ck_assert_int_eq(g.active.state, target);
        ck_assert_int_ne(g.active.x, wall.x);
        ck_assert(fits(&g, &g.active));
        return;
    }
    ck_abort_msg("rotation fixture did not require a wall kick");
}

START_TEST(test_clockwise_and_counterclockwise_wall_kicks) {
    Game g;
    game_start(&g, GAME_MARATHON, 17);
    g.active = tetrimino_create(T);
    g.active.x = GRID_WIDTH / 2 - 2;
    g.active.y = GRID_HEIGHT / 2;
    game_action(&g, GAME_CCW, false);
    ck_assert_int_eq(g.active.state, FOURTH_STATE);
    game_action(&g, GAME_CW, false);
    ck_assert_int_eq(g.active.state, FIRST_STATE);
    game_action(&g, GAME_CW, false);
    ck_assert_int_eq(g.active.state, SECOND_STATE);
    assert_wall_kick(&g, GAME_CW, THIRD_STATE);
    assert_wall_kick(&g, GAME_CCW, FIRST_STATE);
}
END_TEST

START_TEST(test_gravity_locks_without_input) {
    Game g;
    game_start(&g, GAME_MARATHON, 44);
    g.active = square_at(1, GRID_HEIGHT - 4);
    int initial_y = g.active.y;
    int floor_y = game_ghost_y(&g);
    bool fell = false;
    bool waited_on_floor = false;
    for (int t = STEP_MS; t <= TIME_LIMIT_MS && g.impact_at < 0; t += STEP_MS) {
        game_tick(&g, t, false);
        if (g.impact_at < 0 && g.active.y > initial_y)
            fell = true;
        if (g.impact_at < 0 && g.active.y == floor_y)
            waited_on_floor = true;
    }
    ck_assert(fell);
    ck_assert(waited_on_floor);
    ck_assert(g.impact_at >= 0);
    ck_assert_int_eq(g.status, GAME_PLAYING);
    uint8_t expected[GRID_HEIGHT][GRID_WIDTH] = {{0}};
    for (int y = GRID_HEIGHT - 2; y < GRID_HEIGHT; ++y) {
        expected[y][1] = O + 1;
        expected[y][2] = O + 1;
    }
    assert_board(&g, expected);
}
END_TEST

START_TEST(test_grounded_movement_resets_lock_but_cannot_stall_forever) {
    Game idle;
    game_start(&idle, GAME_MARATHON, 44);
    idle.active = square_at(3, GRID_HEIGHT - 4);
    int floor_y = game_ghost_y(&idle);
    for (int t = STEP_MS; t <= TIME_LIMIT_MS && idle.impact_at < 0 && idle.active.y != floor_y;
         t += STEP_MS)
        game_tick(&idle, t, false);
    ck_assert_int_eq(idle.active.y, floor_y);
    ck_assert(idle.impact_at < 0);

    Game moving = idle;
    const int64_t start = idle.now_ms;
    bool right = true;
    for (int64_t t = start + STEP_MS; t <= start + TIME_LIMIT_MS; t += STEP_MS) {
        if (idle.impact_at < 0)
            game_tick(&idle, t, false);
        game_tick(&moving, t, false);
        if (moving.impact_at >= 0)
            break;
        int x = moving.active.x;
        game_action(&moving, right ? GAME_RIGHT : GAME_LEFT, false);
        ck_assert_int_eq(moving.active.x, x + (right ? 1 : -1));
        right = !right;
    }
    ck_assert(idle.impact_at >= 0);
    ck_assert(moving.impact_at > idle.impact_at);
}
END_TEST

START_TEST(test_timed_and_instant_clear_have_same_result) {
    Game animated;
    game_start(&animated, GAME_MARATHON, 111);
    game_tick(&animated, 137, true);
    prepare_clear(&animated, 2);
    animated.board[GRID_HEIGHT - 4][0] = T + 1;
    Game instant = animated;

    game_action(&instant, GAME_HARD_DROP, false);
    ck_assert(instant.has_active);
    ck_assert_uint_eq(instant.clear_mask, 0);
    ck_assert_int_eq(instant.lines, 2);
    ck_assert_int_eq(instant.last_clear, 2);
    ck_assert(instant.score == 100 * animated.level + 2 * instant.hard_drop_rows);

    game_action(&animated, GAME_HARD_DROP, true);
    uint32_t mask = (UINT32_C(1) << (GRID_HEIGHT - 2)) | (UINT32_C(1) << (GRID_HEIGHT - 1));
    ck_assert_uint_eq(animated.clear_mask, mask);
    ck_assert_int_eq(animated.board[GRID_HEIGHT - 4][0], T + 1);
    for (int y = GRID_HEIGHT - 2; y < GRID_HEIGHT; ++y) {
        for (int x = 0; x < GRID_WIDTH; ++x)
            ck_assert(animated.board[y][x]);
    }
    uint8_t pending[GRID_HEIGHT][GRID_WIDTH];
    memcpy(pending, animated.board, sizeof pending);
    game_action(&animated, GAME_HARD_DROP, true);
    ck_assert_uint_eq(animated.clear_mask, mask);
    assert_board(&animated, pending);

    for (int64_t t = animated.now_ms + STEP_MS; t <= TIME_LIMIT_MS && animated.clear_mask;
         t += STEP_MS)
        game_tick(&animated, t, true);
    ck_assert_uint_eq(animated.clear_mask, 0);
    ck_assert(animated.has_active);
    ck_assert_int_eq(animated.lines, instant.lines);
    ck_assert(animated.score == instant.score);
    ck_assert_int_eq(animated.last_clear, instant.last_clear);
    ck_assert(animated.clear_at >= 0);
    assert_board(&animated, instant.board);
    assert_piece(&animated.active, &instant.active);
    assert_queue(&animated, instant.next);
}
END_TEST

START_TEST(test_perfect_clear_scores_once_at_pre_clear_level) {
    Game animated;
    game_start(&animated, GAME_MARATHON, 111);
    const int64_t clear_ms = 137;
    game_tick(&animated, clear_ms, true);
    animated.lines = 2 * LINES_PER_LEVEL - 4;
    animated.level = 2;
    animated.combo = 3;
    animated.last_clear = 4;
    animated.score = 937;

    const int gap = GRID_WIDTH / 2;
    for (int y = GRID_HEIGHT - 4; y < GRID_HEIGHT; ++y) {
        for (int x = 0; x < GRID_WIDTH; ++x) {
            if (x != gap)
                animated.board[y][x] = J + 1;
        }
    }
    animated.active = vertical_i_at(gap, GRID_HEIGHT - 8);
    Game instant = animated;
    const int64_t expected_score = 937 + 2 * 4 + (1200 + 50 * 3 + 600 + 2000) * 2;

    game_action(&instant, GAME_HARD_DROP, false);
    ck_assert(instant.score == expected_score);
    ck_assert(instant.perfect_clear && instant.back_to_back);
    ck_assert_int_eq(instant.perfect_clears, 1);
    ck_assert_int_eq(instant.combo, 4);
    ck_assert_int_eq(instant.level, 3);
    ck_assert(instant.clear_at == clear_ms);
    ck_assert(instant.has_active);
    ck_assert_uint_eq(instant.clear_mask, 0);
    assert_board(&instant, (uint8_t[GRID_HEIGHT][GRID_WIDTH]){{0}});

    game_action(&animated, GAME_HARD_DROP, true);
    ck_assert(animated.score == expected_score);
    ck_assert(animated.perfect_clear && animated.back_to_back);
    ck_assert_int_eq(animated.perfect_clears, 1);
    ck_assert_int_eq(animated.combo, 4);
    ck_assert_int_eq(animated.level, 3);
    ck_assert(animated.clear_at == clear_ms);
    ck_assert(!animated.has_active);
    ck_assert_uint_eq(animated.clear_mask, row_mask(GRID_HEIGHT - 4, 4));

    game_tick(&animated, clear_ms + CLEAR_DELAY_MS - 1, true);
    ck_assert(!animated.has_active);
    ck_assert_uint_eq(animated.clear_mask, row_mask(GRID_HEIGHT - 4, 4));
    game_tick(&animated, clear_ms + CLEAR_DELAY_MS, true);
    ck_assert(animated.has_active);
    ck_assert_uint_eq(animated.clear_mask, 0);
    ck_assert(animated.score == expected_score);
    ck_assert(animated.perfect_clear);
    ck_assert_int_eq(animated.perfect_clears, 1);
    ck_assert(animated.clear_at == clear_ms);
    assert_board(&animated, instant.board);
    assert_piece(&animated.active, &instant.active);
    assert_queue(&animated, instant.next);
}
END_TEST

START_TEST(test_perfect_clear_event_persists_until_next_clear) {
    Game g;
    game_start(&g, GAME_MARATHON, 111);
    game_tick(&g, 137, false);
    clear_instantly(&g, 2);
    const int64_t perfect_ms = g.clear_at;
    ck_assert(perfect_ms == 137 && g.perfect_clear);
    ck_assert_int_eq(g.perfect_clears, 1);

    game_tick(&g, 321, false);
    g.active = square_at(0, GRID_HEIGHT - 2);
    game_action(&g, GAME_HARD_DROP, false);
    ck_assert(g.impact_at == 321);
    ck_assert(g.clear_at == perfect_ms && g.perfect_clear);
    ck_assert_int_eq(g.perfect_clears, 1);

    game_tick(&g, 456, false);
    prepare_clear(&g, 2);
    g.board[0][0] = L + 1;
    const int64_t score = g.score;
    game_action(&g, GAME_HARD_DROP, false);
    ck_assert(g.clear_at == 456 && !g.perfect_clear);
    ck_assert_int_eq(g.perfect_clears, 1);
    ck_assert(g.score == score + 100 + 2 * g.hard_drop_rows);
    uint8_t expected[GRID_HEIGHT][GRID_WIDTH] = {{0}};
    expected[2][0] = L + 1;
    assert_board(&g, expected);
}
END_TEST

START_TEST(test_sprint_wins_without_charging_final_clear_animation) {
    Game animated;
    game_start(&animated, GAME_SPRINT, 82);
    for (int lines = 0; lines < SPRINT_LINES - 2; lines += 2) {
        clear_instantly(&animated, 2);
        ck_assert_int_eq(animated.status, GAME_PLAYING);
    }
    ck_assert_int_eq(animated.lines, SPRINT_LINES - 2);

    const int64_t finish_ms = 321;
    game_tick(&animated, finish_ms, true);
    prepare_clear(&animated, 2);
    Game instant = animated;
    game_action(&instant, GAME_HARD_DROP, false);
    ck_assert_int_eq(instant.status, GAME_WON);
    ck_assert_int_eq(instant.lines, SPRINT_LINES);
    ck_assert(instant.now_ms == finish_ms);
    ck_assert(instant.score == animated.score + 2 * instant.hard_drop_rows +
                               (100 + 50 * animated.combo + 2000) * animated.level);

    game_action(&animated, GAME_HARD_DROP, true);
    for (int64_t t = finish_ms + STEP_MS; t <= TIME_LIMIT_MS && animated.status == GAME_PLAYING;
         t += STEP_MS)
        game_tick(&animated, t, true);
    ck_assert_int_eq(animated.status, GAME_WON);
    ck_assert_int_eq(animated.lines, SPRINT_LINES);
    ck_assert(animated.now_ms == finish_ms);
    ck_assert(animated.score == instant.score);
}
END_TEST

int main(void) {
    Suite *suite = suite_create("Game engine");
    TCase *core = tcase_create("Public behavior");
    tcase_add_test(core, test_bag_queue_and_seed_replay);
    tcase_add_test(core, test_daily_dig_seed_replay_and_garbage_tiers);
    tcase_add_test(core, test_daily_dig_garbage_does_not_change_piece_sequence);
    tcase_add_test(core, test_daily_dig_tags_follow_rows_after_lower_clear);
    tcase_add_test(core, test_daily_dig_wins_on_last_tag_at_lock_time);
    tcase_add_test(core, test_hold_once_then_swap_without_consuming_queue);
    tcase_add_test(core, test_ghost_and_drop_score_on_a_stack);
    tcase_add_test(core, test_level_rollover_preserves_board_and_excess_lines);
    tcase_add_test(core, test_nonadjacent_clears_keep_the_row_between_them);
    tcase_add_test(core, test_hard_drop_tops_out_on_blocked_spawn);
    tcase_add_test(core, test_hold_tops_out_on_blocked_spawn);
    tcase_add_test(core, test_clockwise_and_counterclockwise_wall_kicks);
    tcase_add_test(core, test_gravity_locks_without_input);
    tcase_add_test(core, test_grounded_movement_resets_lock_but_cannot_stall_forever);
    tcase_add_test(core, test_timed_and_instant_clear_have_same_result);
    tcase_add_test(core, test_perfect_clear_scores_once_at_pre_clear_level);
    tcase_add_test(core, test_perfect_clear_event_persists_until_next_clear);
    tcase_add_test(core, test_sprint_wins_without_charging_final_clear_animation);
    suite_add_tcase(suite, core);

    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failures = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
