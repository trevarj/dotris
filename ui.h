#ifndef DOTRIS_UI_H
#define DOTRIS_UI_H

#include "dotris.h"

typedef enum UiScreen {
    UI_MENU, UI_PLAY, UI_PAUSE, UI_HELP, UI_RESULT
} UiScreen;

typedef struct UiView {
    const Game *game;
    UiScreen screen;
    GameMode selected;
    int64_t best_score, best_sprint_ms, best_dig_ms;
    uint32_t daily_day;
    bool ghost, effects;
    int64_t wall_ms;
} UiView;

void ui_init(bool monochrome);
bool ui_prepare_graphics(void);
void ui_end(void);
bool ui_fits(void);
void ui_draw(const UiView *view);

#endif
