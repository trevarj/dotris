#include <locale.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

#include <curses.h>

#include "dotris.h"
#include "records.h"
#include "ui.h"

#define ESCAPE 27
#define CTRL_C 3

static int64_t monotonic_ms(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static uint32_t utc_day(void) {
    time_t now = time(NULL);
    struct tm utc;
    if (!gmtime_r(&now, &utc))
        return 19700101;
    return (uint32_t)(utc.tm_year + 1900) * 10000u + (uint32_t)(utc.tm_mon + 1) * 100u +
           (uint32_t)utc.tm_mday;
}

static bool is_enter(int key) {
    return key == '\n' || key == '\r' || key == KEY_ENTER;
}

static void usage(FILE *out) {
    fputs("Usage: dotris [--mono] [--no-effects] [--sound]\n"
          "       dotris -h | --help | -v | --version\n\n"
          "  --mono        Disable graphics and color\n"
          "  --no-effects  Start with reduced motion\n"
          "  --sound       Enable the terminal bell for clears and results\n\n"
          "The 5x5-cell board uses one dot per block. Direct Kitty sessions use\n"
          "per-dot color when graphics support is confirmed; otherwise the\n"
          "board uses grayscale Braille. No terminal configuration is changed.\n"
          "Play Marathon, 40-line Sprint, or the UTC-seeded Daily Dig.\n",
          out);
}

static void play_key(Game *game, int key, bool effects) {
    GameAction action;
    switch (key) {
    case KEY_LEFT:
    case 'a':
        action = GAME_LEFT;
        break;
    case KEY_RIGHT:
    case 'd':
        action = GAME_RIGHT;
        break;
    case KEY_DOWN:
    case 's':
        action = GAME_SOFT_DROP;
        break;
    case KEY_UP:
    case 'w':
    case 'x':
        action = GAME_CW;
        break;
    case 'z':
        action = GAME_CCW;
        break;
    case 'c':
        action = GAME_HOLD;
        break;
    case ' ':
        action = GAME_HARD_DROP;
        break;
    default:
        return;
    }
    game_action(game, action, effects);
}

static UiScreen play_outcome(const Game *game, Records *records, int previous_lines, bool sound,
                             uint32_t daily_day) {
    bool finished = game->status != GAME_PLAYING;
    if (sound && (finished || game->lines > previous_lines)) {
        fputc('\a', stdout);
        fflush(stdout);
    }
    if (finished) {
        records_update(records, game, daily_day);
        return UI_RESULT;
    }
    return UI_PLAY;
}

static void run_game(bool mono, bool effects, bool sound, Game *game, Records *records) {
    bool     started = false, ghost = true, first_frame = true;
    UiScreen screen = UI_MENU, help_from = UI_MENU;
    GameMode selected = GAME_MARATHON;
    int64_t  playing_ms = 0, last_ms = monotonic_ms(), day_check_at = last_ms + 1000;
    uint32_t seed = (uint32_t)time(NULL) ^ (uint32_t)last_ms ^ ((uint32_t)getpid() << 16);
    uint32_t daily_day = utc_day();

    ui_init(mono);
    for (;;) {
        bool fits = ui_fits();
        if (screen == UI_MENU && last_ms >= day_check_at) {
            daily_day = utc_day();
            day_check_at = last_ms + 1000;
        }
        UiView view = {
            .game = started ? game : NULL, .screen = screen, .selected = selected,
            .best_score = records->best_score, .best_sprint_ms = records->best_sprint_ms,
            .best_dig_ms = daily_day == records->best_dig_day ? records->best_dig_ms : 0,
            .daily_day = daily_day, .ghost = ghost, .effects = effects, .wall_ms = last_ms,
        };
        ui_draw(&view);
        if (fits && first_frame) {
            first_frame = false;
            if (ui_prepare_graphics())
                ui_draw(&view);
        }
        timeout(!fits ? -1 : screen == UI_PLAY ? (effects ? 33 : 50) : effects ? 50 :
                (screen == UI_MENU && selected == GAME_DAILY_DIG ? 1000 : -1));
        int     key = getch();
        int64_t now = monotonic_ms();
        int64_t elapsed = now - last_ms;
        last_ms = now;

        if (key == 'q' || key == 'Q' || key == CTRL_C)
            break;
        if (key >= 'A' && key <= 'Z')
            key += 'a' - 'A';
        bool fits_now = key == KEY_RESIZE ? ui_fits() : fits;
        if (screen == UI_PLAY && fits && fits_now) {
            int previous_lines = game->lines;
            playing_ms += elapsed;
            game_tick(game, playing_ms, effects);
            screen = play_outcome(game, records, previous_lines, sound, daily_day);
            if (screen == UI_RESULT)
                continue;
        }
        if (key == 'e') {
            effects = !effects;
            continue;
        }
        if (key == 'g') {
            ghost = !ghost;
            continue;
        }
        if (screen == UI_HELP) {
            if (key == '?' || key == ESCAPE || is_enter(key))
                screen = help_from;
            continue;
        }
        if (key == '?') {
            help_from = screen;
            screen    = UI_HELP;
            continue;
        }
        if (screen == UI_PLAY) {
            if (key == 'p' || key == ESCAPE) {
                screen = UI_PAUSE;
            } else if (fits_now) {
                int previous_lines = game->lines;
                play_key(game, key, effects);
                screen = play_outcome(game, records, previous_lines, sound, daily_day);
            }
            continue;
        }
        bool forward = key == KEY_RIGHT || key == KEY_DOWN || key == 'd' || key == 's';
        bool backward = key == KEY_LEFT || key == KEY_UP || key == 'a' || key == 'w';
        if (screen == UI_MENU && (forward || backward)) {
            selected = (selected + (forward ? 1 : GAME_MODE_COUNT - 1)) % GAME_MODE_COUNT;
        } else if (screen == UI_PAUSE && (key == 'p' || key == ESCAPE || is_enter(key))) {
            screen = UI_PLAY;
        } else if ((screen == UI_MENU && is_enter(key)) ||
                   ((screen == UI_PAUSE || screen == UI_RESULT) && key == 'r')) {
            if (fits_now) {
                if (started)
                    records_update(records, game, daily_day);
                ui_prepare_graphics();
                if (screen == UI_MENU)
                    daily_day = utc_day();
                uint32_t run_seed = selected == GAME_DAILY_DIG ? daily_day :
                    (seed += UINT32_C(0x9e3779b9));
                game_start(game, selected, run_seed);
                started    = true;
                playing_ms = 0;
                last_ms    = monotonic_ms();
                screen     = UI_PLAY;
            }
        } else if ((screen == UI_PAUSE || screen == UI_RESULT) && (key == 'm' || key == ESCAPE)) {
            records_update(records, game, daily_day);
            started = false;
            day_check_at = 0;
            screen = UI_MENU;
        }
    }

    if (started)
        records_update(records, game, daily_day);
}

int main(int argc, char *argv[]) {
    bool mono = false, effects = true, sound = false;
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (!strcmp(arg, "-h") || !strcmp(arg, "--help")) {
            usage(stdout);
            return EXIT_SUCCESS;
        }
        if (!strcmp(arg, "-v") || !strcmp(arg, "--version")) {
            puts("dotris " VERSION);
            return EXIT_SUCCESS;
        }
        if (!strcmp(arg, "--mono")) {
            mono = true;
        } else if (!strcmp(arg, "--no-effects")) {
            effects = false;
        } else if (!strcmp(arg, "--sound")) {
            sound = true;
        } else {
            fprintf(stderr, "dotris: unknown option: %s\n", arg);
            usage(stderr);
            return EXIT_FAILURE;
        }
    }

    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        fputs("dotris: an interactive terminal is required\n", stderr);
        return EXIT_FAILURE;
    }
    if (!setlocale(LC_ALL, "") || wcwidth(L'⣿') != 1) {
        fputs("dotris: a UTF-8 locale with Braille support is required\n", stderr);
        return EXIT_FAILURE;
    }

    SCREEN *terminal = newterm(NULL, stdout, stdin);
    if (!terminal) {
        fputs("dotris: could not initialize the terminal (check TERM)\n", stderr);
        return EXIT_FAILURE;
    }
    raw();
    noecho();
    keypad(stdscr, true);
    curs_set(0);
    set_escdelay(25);

    Game    game    = {0};
    Records records = records_load();
    run_game(mono, effects, sound, &game, &records);
    ui_end();
    endwin();
    delscreen(terminal);
    free(records.path);
    return EXIT_SUCCESS;
}
