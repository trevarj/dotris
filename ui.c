#ifndef _XOPEN_SOURCE_EXTENDED
#define _XOPEN_SOURCE_EXTENDED 1
#endif

#include "kitty.h"
#include "shower.h"
#include "ui.h"

#include <curses.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum {
    MIN_COLS = 9, MIN_ROWS = 8,
    PACK_W = GRID_WIDTH / 2, PACK_H = GRID_VISIBLE_ROWS / 4,
    SIDE_COLS = 37,
    ART_FRAME_MS = 90, SWEEP_FRAMES = 42, GLINT_FRAMES = 40
};

enum Pair {
    P_TEXT = 1, P_MUTED, P_CYAN, P_GOLD, P_ALERT, PAIR_COUNT
};

enum TileFlag {
    TILE_TYPE = 0x0f, TILE_ACTIVE = 0x10, TILE_GHOST = 0x20,
    TILE_TRAIL = 0x40, TILE_FLASH = 0x80
};

enum LayerSlot {
    LAYER_WELL, LAYER_HOLD, LAYER_NEXT, LAYER_ART = LAYER_NEXT + NEXT_COUNT, LAYER_SHOWER,
    LAYER_COUNT
};
enum { SHOWER_STEPS = (SHOWER_DURATION + SHOWER_FRAME_MS - 1) / SHOWER_FRAME_MS };
enum Artwork {
    ART_MENU, ART_PAUSE = ART_MENU + GAME_MODE_COUNT,
    ART_WIN, ART_CROWN, ART_TOP_OUT, ART_PERFECT
};

typedef uint8_t Playfield[GRID_VISIBLE_ROWS][GRID_WIDTH];

typedef struct DotLayer {
    int row, col, cols, rows;
    bool dim;
    enum Artwork art;
    int phase;
    Playfield dots;
} DotLayer;

static struct {
    bool supported, drawing;
    unsigned probes_left, queued, live;
    int width, height, last_width, last_height, last_rows, last_cols;
    DotLayer next[LAYER_COUNT], current[LAYER_COUNT];
    uint8_t *pixels;
    size_t capacity;
} images;

static const unsigned char braille_bit[4][2] = {
    {0x01, 0x08}, {0x02, 0x10}, {0x04, 0x20}, {0x40, 0x80}
};
static bool colored, basic_palette;
static int rows, cols, well_row, well_col;
static int64_t result_since = -1;

void ui_init(bool monochrome)
{
    static const short palette[PAIR_COUNT] = {
        0, 252, 247, 80, 221, 203
    };
    static const short basic[PAIR_COUNT] = {
        0, COLOR_WHITE, COLOR_WHITE, COLOR_CYAN, COLOR_YELLOW, COLOR_RED
    };

    colored = !monochrome && has_colors() && start_color() == OK &&
              COLORS >= 8 && COLOR_PAIRS >= PAIR_COUNT;
    basic_palette = colored && COLORS < 256;
    if (colored) {
        for (short pair = P_TEXT; pair < PAIR_COUNT; ++pair) {
            if (init_pair(pair, basic_palette ? basic[pair] : palette[pair],
                          basic_palette ? COLOR_BLACK : 234) == ERR) {
                colored = false;
                break;
            }
        }
    }
    wbkgdset(stdscr, ' ' | (colored ? COLOR_PAIR(P_TEXT) : A_NORMAL));
    images.probes_left = monochrome ? 0 : 2;
}

bool ui_prepare_graphics(void)
{
    if (images.supported || !images.probes_left)
        return false;
    --images.probes_left;
    images.supported = kitty_init();
    return images.supported;
}

void ui_end(void)
{
    kitty_end();
    free(images.pixels);
    memset(&images, 0, sizeof(images));
}

static DotLayer *image_layer(unsigned slot, int row, int col, int width, int height, bool dim)
{
    images.queued |= 1u << slot;
    DotLayer *layer = &images.next[slot];
    layer->row = row;
    layer->col = col;
    layer->cols = width;
    layer->rows = height;
    layer->dim = dim;
    return layer;
}

static double coverage(double dist2, double radius)
{
    double edge = radius + 0.5;
    double amount = (edge * edge - dist2) / (2 * radius);
    return amount < 0 ? 0 : amount > 1 ? 1 : amount;
}

static void raster_dot(int width, int height, int columns, int rows, int x, int y, uint8_t tile,
                       bool dim)
{
    static const uint8_t rgb[GARBAGE_TILE][3] = {
        {96, 231, 255}, {105, 157, 255}, {255, 175, 103}, {255, 209, 102},
        {140, 236, 133}, {196, 155, 255}, {255, 114, 159},
        [GARBAGE_TILE - 1] = {128, 148, 166}
    };
    double step_x = (double)width / columns, step_y = (double)height / rows;
    double pitch = step_x < step_y ? step_x : step_y;
    double cx = (x + 0.5) * step_x, cy = (y + 0.5) * step_y;
    double radius = pitch * (tile & TILE_TRAIL ? 0.22 : 0.36);
    bool ring = (tile & TILE_GHOST) && pitch >= 4;
    unsigned alpha = (tile & TILE_TRAIL) ? 106 : (tile & TILE_GHOST) ? 155 : dim ? 125 : 255;
    const uint8_t *color = rgb[(tile & TILE_TYPE) - 1];

    for (int py = y * height / rows; py < (y + 1) * height / rows; ++py) {
        for (int px = x * width / columns; px < (x + 1) * width / columns; ++px) {
            double dx = px + 0.5 - cx, dy = py + 0.5 - cy;
            double dist2 = dx * dx + dy * dy;
            double fill = coverage(dist2, radius);
            if (ring)
                fill *= 1 - coverage(dist2, radius * 0.5);
            if (fill <= 0)
                continue;
            uint8_t *pixel = images.pixels + ((size_t)py * width + px) * 4;
            unsigned light = (tile & TILE_FLASH) ? 3 :
                (tile & TILE_ACTIVE) && dist2 < radius * radius / 3 ? 1 : 0;
            for (int c = 0; c < 3; ++c)
                pixel[c] = (uint8_t)((color[c] * (4 - light) + 255 * light) / 4);
            pixel[3] = (uint8_t)(fill * alpha);
        }
    }
}

static void artwork(int row, int col, int width, int height, enum Artwork art,
                    bool effects, int64_t time)
{
    if (!images.drawing)
        return;
    DotLayer *layer = image_layer(LAYER_ART, row, col, width, height, false);
    layer->art = art;
    layer->phase = effects ? (int)(time / ART_FRAME_MS % (SWEEP_FRAMES * GLINT_FRAMES)) : -1;
}

typedef struct ArtInk {
    uint8_t color[3];
} ArtInk;

static void jewel(int width, int height, int x, int y, ArtInk ink,
                  int glow, int opacity, double radius)
{
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            int px = x + dx, py = y + dy;
            if (px < 0 || px >= width || py < 0 || py >= height)
                continue;
            unsigned alpha = (unsigned)(opacity * coverage(dx * dx + dy * dy, radius));
            if (!alpha)
                continue;
            uint8_t *pixel = images.pixels + ((size_t)py * width + px) * 4;
            if (alpha < pixel[3])
                continue;
            for (int c = 0; c < 3; ++c)
                pixel[c] = (uint8_t)(ink.color[c] + (255 - ink.color[c]) * glow / 100);
            pixel[3] = (uint8_t)alpha;
        }
    }
}

static void glint(int w, int h, int x, int y, ArtInk ink, int flash)
{
    int reach = flash >= 45 ? 3 : 2;
    for (int d = 1; d <= reach; ++d) {
        int opacity = (150 + flash) / d;
        jewel(w, h, x - d, y, ink, flash, opacity, 0.62);
        jewel(w, h, x + d, y, ink, flash, opacity, 0.62);
        jewel(w, h, x, y - d, ink, flash, opacity, 0.62);
        jewel(w, h, x, y + d, ink, flash, opacity, 0.62);
    }
    jewel(w, h, x, y, ink, 30 + flash, 255, 1.25);
}

static void paint_art(const DotLayer *layer, int w, int h)
{
    static const ArtInk spectra[][2] = {
        [ART_MENU + GAME_MARATHON] = {{{62, 232, 255}}, {{178, 103, 255}}},
        [ART_MENU + GAME_SPRINT] = {{{255, 193, 72}}, {{255, 76, 158}}},
        [ART_MENU + GAME_DAILY_DIG] = {{{105, 255, 180}}, {{40, 167, 255}}},
        [ART_PAUSE] = {{{91, 220, 255}}, {{149, 124, 255}}},
        [ART_WIN] = {{{255, 202, 72}}, {{255, 118, 171}}},
        [ART_CROWN] = {{{255, 212, 99}}, {{209, 104, 255}}},
        [ART_TOP_OUT] = {{{255, 107, 129}}, {{171, 106, 255}}},
        [ART_PERFECT] = {{{255, 107, 238}}, {{86, 248, 255}}}
    };
    static const uint8_t brand[6][7] = {
        {30, 17, 17, 17, 17, 17, 30},
        {14, 17, 17, 17, 17, 17, 14},
        {31, 4, 4, 4, 4, 4, 4},
        {30, 17, 17, 30, 20, 18, 17},
        {31, 4, 4, 4, 4, 4, 31},
        {15, 16, 16, 14, 1, 1, 30}
    };
    static const uint16_t badges[][7] = {
        [0] = {0, 108, 108, 108, 108, 108, 0},
        [ART_WIN - ART_PAUSE] = {511, 325, 325, 238, 56, 16, 124},
        [ART_CROWN - ART_PAUSE] = {16, 273, 443, 511, 254, 254, 0},
        [ART_TOP_OUT - ART_PAUSE] = {0, 68, 40, 16, 40, 68, 0},
        [ART_PERFECT - ART_PAUSE] = {16, 56, 108, 455, 108, 56, 16}
    };
    static const uint8_t stars[][2] = {
        {9, 7}, {21, 14}, {13, 24}, {116, 5}, {106, 17}, {120, 25}
    };
    ArtInk first = spectra[layer->art][0], second = spectra[layer->art][1];
    bool menu = layer->art < ART_PAUSE;
    int phase = layer->phase;
    int sweep = phase < 0 ? -30 : (phase % SWEEP_FRAMES) * (w + 48) / SWEEP_FRAMES - 24;
    int middle = h / 2, radius = w / 2 - 3;
    int square = radius * radius;
    for (int x = 3; x < w - 2; x += 2) {
        int dx = x - w / 2, arc = (middle - 2) * (square - dx * dx) / square;
        int distance = abs(x - sweep);
        int light = distance < 15 ? (15 - distance) * 3 : 0;
        jewel(w, h, x, middle - arc, first, light, 110 + light * 3, 0.85);
        jewel(w, h, w - 1 - x, middle + arc, second, light, 110 + light * 3, 0.85);
        if (abs(dx) >= w / 3 && h > 8) {
            jewel(w, h, x, middle - arc / 2 - 3, second, light, 125, 0.77);
            jewel(w, h, w - 1 - x, middle + arc / 2 + 3, first, light, 125, 0.77);
        }
    }

    for (int i = 0; i < (int)(sizeof stars / sizeof *stars); ++i) {
        int beat = phase < 0 ? GLINT_FRAMES / 2 : (phase + i * 11) % GLINT_FRAMES;
        int flash = beat < 10 ? (10 - abs(2 * beat - 9)) * 7 : 0;
        if (h > 8 || i % 2 == 0)
            glint(w, h, stars[i][0] * w / 128, stars[i][1] * h / 32,
                  i % 2 ? first : second, flash);
    }

    if (layer->art == ART_WIN || layer->art == ART_CROWN || layer->art == ART_PERFECT) {
        for (int i = 0; i < 8; ++i) {
            int age = ((phase < 0 ? 6 : phase) + i * 7) % 20;
            int distance = w / 8 + age * w / 54;
            int px = w / 2 + (i % 2 ? distance : -distance);
            int spread = (i / 2 + 1) * (age + 4) * h / 200;
            int py = middle + (i & 2 ? spread : -spread);
            jewel(w, h, px, py, i & 4 ? first : second, 65 - 2 * age, 255 - 9 * age, 0.8);
        }
    }

    if (menu) {
        int left = w / 2 - 34;
        int anchor = (2 * (layer->art - ART_MENU) + 1) * w / (2 * GAME_MODE_COUNT);
        for (int dx = -4; dx <= 4; dx += 2)
            jewel(w, h, anchor + dx, h - 2, first, 44 - abs(dx) * 8, 230, 0.88);
        for (int i = 0; i < 6; ++i) {
            for (int y = 0; y < 7; ++y) {
                for (int x = 0; x < 5; ++x) {
                    if (!(brand[i][y] & (16u >> x)))
                        continue;
                    int px = left + i * 12 + x * 2;
                    int distance = abs(px - sweep + y * 2);
                    int light = distance < 17 ? (17 - distance) * 5 : 0;
                    ArtInk ink;
                    int mix = i * 12 + y * 4;
                    for (int c = 0; c < 3; ++c)
                        ink.color[c] = (uint8_t)((first.color[c] * (100 - mix) +
                                                  second.color[c] * mix) / 100);
                    jewel(w, h, px, 6 + y * 3, ink, 12 + light, 255, 1.26);
                }
            }
        }
    } else if (h > 8) {
        for (int y = 0; y < 7; ++y) {
            for (int x = 0; x < 9; ++x) {
                if (!(badges[layer->art - ART_PAUSE][y] & (256u >> x)))
                    continue;
                int px = w / 2 + 3 * (x - 4), distance = abs(px - sweep + y * 2);
                int light = distance < 15 ? (15 - distance) * 4 : 0;
                jewel(w, h, px, 2 + y * 2, y < 4 ? first : second, 20 + light, 255, 1.1);
            }
        }
    }
}

static bool outside_well(int row, int col)
{
    return well_col < 0 || col < well_col || col > well_col + PACK_W + 1 ||
           row < well_row || row > well_row + PACK_H + 1;
}

typedef struct ShowerRaster {
    int width, height;
} ShowerRaster;

static void paint_spark(const ShowerSpark *spark, void *target)
{
    static const uint8_t rgb[SHOWER_TONES][3] = {
        {96, 238, 255}, {255, 215, 106}, {255, 105, 179}, {196, 146, 255}
    };
    const ShowerRaster *raster = target;
    int x = spark->x * raster->width / SHOWER_UNITS, y = spark->y * raster->height / SHOWER_UNITS;
    int spread = spark->star ? 2 : 0;
    for (int dy = -2; dy <= spread; ++dy) {
        for (int dx = -spread; dx <= spread; ++dx) {
            if (dx && dy)
                continue;
            int px = x + dx, py = y + dy;
            if (px < 0 || px >= raster->width || py < 0 || py >= raster->height ||
                !outside_well(py * rows / raster->height, px * cols / raster->width))
                continue;
            unsigned alpha = spark->alpha / (1 + abs(dx) + abs(dy));
            uint8_t *pixel = images.pixels + ((size_t)py * raster->width + px) * 4;
            if (alpha <= pixel[3])
                continue;
            for (int c = 0; c < 3; ++c)
                pixel[c] = rgb[spark->tone][c];
            pixel[3] = (uint8_t)alpha;
        }
    }
}

static bool paint_layer(unsigned slot, const DotLayer *layer)
{
    bool art = slot == LAYER_ART, shower = slot == LAYER_SHOWER;
    int width = layer->cols * (art ? 4 : images.width);
    int height = layer->rows * (art ? 8 : images.height);
    if (shower) {
        while (width > 400 || height > 288) {
            width = (width + 1) / 2;
            height = (height + 1) / 2;
        }
    }
    size_t bytes = (size_t)width * height * 4;
    if (images.capacity < bytes) {
        uint8_t *pixels = realloc(images.pixels, bytes);
        if (!pixels)
            return false;
        images.pixels = pixels;
        images.capacity = bytes;
    }
    memset(images.pixels, 0, bytes);
    if (shower) {
        ShowerRaster raster = {.width = width, .height = height};
        shower_draw(layer->phase % SHOWER_STEPS * SHOWER_FRAME_MS, paint_spark, &raster);
    } else if (art) {
        paint_art(layer, width, height);
    } else {
        int dot_cols = layer->cols * 2, dot_rows = layer->rows * 4;
        for (int y = 0; y < dot_rows; ++y)
            for (int x = 0; x < dot_cols; ++x)
                if (layer->dots[y][x])
                    raster_dot(width, height, dot_cols, dot_rows, x, y, layer->dots[y][x], layer->dim);
    }
    return kitty_show(slot + 1, layer->row, layer->col, layer->cols, layer->rows, width, height,
                      images.pixels);
}

static bool present_layers(bool redraw)
{
    redraw |= images.width != images.last_width || images.height != images.last_height ||
              rows != images.last_rows || cols != images.last_cols;
    for (unsigned i = 0; i < LAYER_COUNT; ++i) {
        unsigned bit = 1u << i;
        bool live = (images.live & bit) != 0;
        if (!(images.queued & bit)) {
            if (live) {
                kitty_remove(i + 1);
                images.live &= ~bit;
            }
            continue;
        }

        const DotLayer *next = &images.next[i];
        DotLayer *current = &images.current[i];
        if (!redraw && live && current->row == next->row && current->col == next->col &&
            current->cols == next->cols && current->rows == next->rows &&
            (i == LAYER_SHOWER ? current->phase == next->phase :
             i == LAYER_ART ? current->art == next->art && current->phase == next->phase :
             current->dim == next->dim && !memcmp(current->dots, next->dots, sizeof(Playfield))))
            continue;
        images.live |= bit;
        if (!paint_layer(i, next))
            return false;
        *current = *next;
    }
    images.last_width = images.width;
    images.last_height = images.height;
    images.last_rows = rows;
    images.last_cols = cols;
    return true;
}

bool ui_fits(void)
{
    return COLS >= MIN_COLS && LINES >= MIN_ROWS;
}

static attr_t style(enum Pair pair, attr_t flags)
{
    if (colored) {
        if (!basic_palette && pair == P_MUTED)
            flags &= ~A_DIM;
        return flags | COLOR_PAIR(pair);
    }
    return flags;
}

static int room(int y, int x)
{
    if (y < 0 || y >= rows || x < 0 || x >= cols)
        return 0;
    /* A write to the physical lower-right would try to scroll stdscr. */
    return cols - x - (y == rows - 1);
}

static void glyph(int y, int x, wchar_t ch, attr_t attrs)
{
    if (room(y, x) > 0) {
        wchar_t value[] = {ch, L'\0'};
        cchar_t cell;
        setcchar(&cell, value, attrs & ~A_COLOR, PAIR_NUMBER(attrs), NULL);
        mvwadd_wch(stdscr, y, x, &cell);
    }
}

static void text(int y, int x, int width, const char *s, attr_t attrs)
{
    int available = room(y, x);
    if (available < width)
        width = available;
    if (width > 0) {
        wattrset(stdscr, attrs);
        mvwaddnstr(stdscr, y, x, s, width);
    }
}

static void centered(int y, const char *s, attr_t attrs)
{
    int width = (int)strlen(s);
    text(y, width < cols ? (cols - width) / 2 : 0, width, s, attrs);
}

static int hint_width(const char *line)
{
    int width = 0;
    for (; *line; ++line)
        if (!strchr("[]{}", *line))
            ++width;
    return width;
}

static void hints(int y, int x, const char *line)
{
    attr_t label = style(P_MUTED, A_DIM), ink = label;
    while (*line) {
        int n = (int)strcspn(line, "[]{}");
        if (n) {
            text(y, x, n, line, ink);
            x += n;
            line += n;
        }
        if (!*line)
            break;
        ink = *line == '[' ? style(P_CYAN, A_BOLD) :
              *line == '{' ? style(P_GOLD, A_BOLD | A_REVERSE) : label;
        ++line;
    }
}

static void centered_hints(int y, const char *line)
{
    int width = hint_width(line);
    hints(y, width < cols ? (cols - width) / 2 : 0, line);
}

static const char *mode_name(GameMode mode)
{
    static const char *const names[GAME_MODE_COUNT] = {
        [GAME_MARATHON] = "MARATHON", [GAME_SPRINT] = "SPRINT", [GAME_DAILY_DIG] = "DAILY DIG"
    };
    return names[mode];
}

static void clock_text(char buf[32], int64_t ms)
{
    snprintf(buf, 32, "%02" PRId64 ":%02" PRId64 ".%02" PRId64,
             ms / 60000, ms / 1000 % 60, ms / 10 % 100);
}

static void best_text(char buf[32], const UiView *view, GameMode mode)
{
    if (mode == GAME_SPRINT && view->best_sprint_ms > 0)
        clock_text(buf, view->best_sprint_ms);
    else if (mode == GAME_DAILY_DIG && view->best_dig_ms > 0)
        clock_text(buf, view->best_dig_ms);
    else if (mode == GAME_MARATHON && view->best_score > 0)
        snprintf(buf, 32, "%" PRId64, view->best_score);
    else
        strcpy(buf, "--");
}

static void utc_text(char buf[32], uint32_t date)
{
    snprintf(buf, 32, "UTC %04" PRIu32 "-%02" PRIu32 "-%02" PRIu32,
             date / 10000, date / 100 % 100, date % 100);
}

static void overlay_piece(Playfield cells, const Tetrimino *piece, int y, uint8_t tile)
{
    for (int dy = 0; dy < 4; ++dy) {
        int row = y + dy - GRID_HIDDEN_ROWS;
        if (row < 0 || row >= GRID_VISIBLE_ROWS)
            continue;
        for (int dx = 0; dx < 4; ++dx) {
            int col = piece->x + dx;
            if (col >= 0 && col < GRID_WIDTH && !cells[row][col] &&
                (*piece->states)[piece->state][dy][dx])
                cells[row][col] = tile;
        }
    }
}

static void hard_drop_trail(Playfield cells, const Game *g, int64_t age)
{
    const Tetrimino *p = &g->impact;
    int first = p->y - g->hard_drop_rows - GRID_HIDDEN_ROWS;
    int fade = (int)(age / 24);
    for (int dx = 0; dx < 4; ++dx) {
        int col = p->x + dx;
        if (col < 0 || col >= GRID_WIDTH)
            continue;
        int dy = 0;
        while (dy < 4 && !(*p->states)[p->state][dy][dx])
            ++dy;
        if (dy == 4)
            continue;
        int top = first + dy + fade;
        int bottom = first + dy + g->hard_drop_rows;
        for (int y = top < 0 ? 0 : top; y < bottom && y < GRID_VISIBLE_ROWS; ++y) {
            if (!cells[y][col] && (y + dx) % (fade >= 3 ? 3 : 2) == 0)
                cells[y][col] = (uint8_t)(p->type + 1) | TILE_TRAIL;
        }
    }
}

static void compose(Playfield cells, const UiView *view)
{
    const Game *g = view->game;
    memcpy(cells, g->board + GRID_HIDDEN_ROWS, sizeof(Playfield));
    if (g->has_active) {
        uint8_t type = (uint8_t)(g->active.type + 1);
        overlay_piece(cells, &g->active, g->active.y, type | TILE_ACTIVE);
        if (view->ghost)
            overlay_piece(cells, &g->active, game_ghost_y(g), type | TILE_GHOST);
    }
    if (!view->effects)
        return;

    int64_t impact_age = g->now_ms - g->impact_at;
    if (g->impact_at >= 0 && g->hard_drop_rows > 0 && impact_age < 145)
        hard_drop_trail(cells, g, impact_age);
    if (g->clear_mask) {
        int64_t age = g->now_ms - g->clear_at;
        for (int y = 0; y < GRID_VISIBLE_ROWS; ++y) {
            if (!(g->clear_mask & (UINT32_C(1) << (y + GRID_HIDDEN_ROWS))))
                continue;
            for (int x = 0; x < GRID_WIDTH; ++x) {
                int distance = abs(2 * x - (GRID_WIDTH - 1));
                if (age >= 55 + 9 * distance)
                    cells[y][x] = 0;
                else
                    cells[y][x] |= TILE_FLASH;
            }
        }
    }
}

static void well_frame(const UiView *view, int y, int x, attr_t attrs)
{
    const Game *g = view->game;
    bool grounded = g->has_active && g->grounded;
    int64_t clear_age = g->clear_at >= 0 ? g->now_ms - g->clear_at : -1;
    int64_t remaining = g->lock_at - g->now_ms;
    int fuse = !grounded ? 0 : !view->effects ? PACK_W :
        (int)((remaining * PACK_W + LOCK_DELAY_MS - 1) / LOCK_DELAY_MS);
    attr_t fuse_style = style(fuse <= 2 ? P_ALERT : P_CYAN, A_BOLD);
    attr_t spark_style = style(g->perfect_clear && clear_age / 65 % 2 ? P_CYAN : P_GOLD, A_BOLD);

    glyph(y, x, L'╭', attrs);
    glyph(y, x + PACK_W + 1, L'╮', attrs);
    glyph(y + PACK_H + 1, x, L'╰', attrs);
    glyph(y + PACK_H + 1, x + PACK_W + 1, L'╯', attrs);
    for (int j = 0; j < PACK_W; ++j) {
        int delay = 22 * abs(2 * j - (PACK_W - 1));
        bool spark = view->effects && clear_age >= delay &&
                     clear_age < delay + (g->perfect_clear ? 530 : 90);
        bool charged = j < fuse;
        glyph(y, x + j + 1, spark ? L'━' : L'─', spark ? spark_style : attrs);
        glyph(y + PACK_H + 1, x + j + 1, (charged || spark) ? L'━' : L'─',
              charged ? fuse_style : spark ? spark_style : attrs);
    }
    for (int i = 1; i <= PACK_H; ++i) {
        int delay = 38 * abs(2 * i - (PACK_H + 1));
        bool spark = view->effects && g->perfect_clear &&
                     clear_age >= delay && clear_age < delay + 450;
        glyph(y + i, x, spark ? L'┃' : L'│', spark ? spark_style : attrs);
        glyph(y + i, x + PACK_W + 1, spark ? L'┃' : L'│', spark ? spark_style : attrs);
    }
}

static void draw_well(const UiView *view, int y, int x)
{
    well_row = y;
    well_col = x;
    const Game *g = view->game;
    bool danger = false;
    for (int row = GRID_HIDDEN_ROWS; !danger && row < GRID_HIDDEN_ROWS + 3; ++row)
        for (int col = 0; !danger && col < GRID_WIDTH; ++col)
            danger = g->board[row][col] != 0;
    bool pulse = view->effects && g->now_ms / 170 % 2;
    attr_t frame = danger ? style(P_ALERT, pulse ? A_BOLD : A_NORMAL)
                          : style(P_MUTED, A_DIM);
    if (view->effects && g->impact_at >= 0 && g->now_ms - g->impact_at < 55 &&
        g->hard_drop_rows > 0)
        frame = style(P_CYAN, A_BOLD);
    well_frame(view, y, x, frame);

    if (images.drawing) {
        DotLayer *layer = image_layer(LAYER_WELL, y + 1, x + 1, PACK_W, PACK_H, false);
        compose(layer->dots, view);
        return;
    }
    Playfield cells;
    compose(cells, view);
    for (int row = 0; row < PACK_H; ++row) {
        for (int col = 0; col < PACK_W; ++col) {
            unsigned dots = 0, guide = 0, flags = 0;
            bool only_garbage = true;
            for (int dy = 0; dy < 4; ++dy) {
                for (int dx = 0; dx < 2; ++dx) {
                    uint8_t tile = cells[row * 4 + dy][col * 2 + dx];
                    if (!tile)
                        continue;
                    if (tile & (TILE_GHOST | TILE_TRAIL)) {
                        guide |= braille_bit[dy][dx];
                    } else {
                        dots |= braille_bit[dy][dx];
                        flags |= tile;
                        only_garbage &= (tile & TILE_TYPE) == GARBAGE_TILE;
                    }
                }
            }
            if (dots || guide) {
                bool garbage = dots && only_garbage;
                attr_t attrs = dots && !garbage ? A_NORMAL : A_DIM;
                if (flags & TILE_ACTIVE)
                    attrs |= A_BOLD;
                if (flags & TILE_FLASH)
                    attrs |= A_REVERSE;
                glyph(y + 1 + row, x + 1 + col, (wchar_t)(0x2800 + (dots ? dots : guide)),
                      style(garbage ? P_MUTED : P_TEXT, attrs));
            }
        }
    }
}

static void preview(unsigned slot, int y, int x, int type, bool dim)
{
    attr_t muted = style(P_MUTED, A_DIM);
    if (type < 0) {
        text(y, x, 2, "--", muted);
        return;
    }
    Tetrimino piece = tetrimino_create((TetriminoType)type);
    const uint8_t (*shape)[4] = (*piece.states)[FIRST_STATE];
    int top = 4, bottom = 0, left = 4, right = 0;
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            if (!shape[row][col])
                continue;
            if (row < top) top = row;
            if (row > bottom) bottom = row;
            if (col < left) left = col;
            if (col > right) right = col;
        }
    }
    if (images.drawing) {
        DotLayer *layer = image_layer(slot, y, x, (right - left + 2) / 2, 1, dim);
        memset(layer->dots, 0, sizeof(layer->dots));
        for (int row = top; row <= bottom; ++row)
            for (int col = left; col <= right; ++col)
                if (shape[row][col])
                    layer->dots[row - top][col - left] = (uint8_t)(type + 1);
        return;
    }

    attr_t attrs = dim ? muted : style(P_TEXT, A_BOLD);
    for (int col = left; col <= right; col += 2) {
        unsigned dots = 0;
        for (int row = top; row <= bottom; ++row)
            for (int dx = 0; dx < 2 && col + dx <= right; ++dx)
                if (shape[row][col + dx])
                    dots |= braille_bit[row - top][dx];
        glyph(y, x++, (wchar_t)(0x2800 + dots), attrs);
    }
}

static void progress(const Game *g, int y, int x)
{
    int goal = g->mode == GAME_DAILY_DIG ? DAILY_DIG_ROWS :
               g->mode == GAME_SPRINT ? SPRINT_LINES : LINES_PER_LEVEL;
    int current = g->mode == GAME_DAILY_DIG ? DAILY_DIG_ROWS - g->dig_remaining :
                  g->mode == GAME_SPRINT ? g->lines : g->lines % LINES_PER_LEVEL;
    int dots = current * PACK_W * 8 / goal;
    for (int i = 0; i < PACK_W; ++i) {
        unsigned pattern = 0;
        for (int bit = 0; bit < 8 && i * 8 + bit < dots; ++bit)
            pattern |= braille_bit[bit / 2][bit % 2];
        glyph(y, x + i, pattern ? (wchar_t)(0x2800 + pattern) : L'·',
              pattern ? style(P_CYAN, A_BOLD) : style(P_MUTED, A_DIM));
    }
}

static const char *clear_name(int count)
{
    static const char *const names[] = {"", "SINGLE", "DOUBLE", "TRIPLE", "TETRIS"};
    return count >= 1 && count <= 4 ? names[count] : names[0];
}

static bool recent_clear(const Game *g)
{
    return g->clear_at >= 0 && g->now_ms - g->clear_at < 1800;
}

static void banner(const Game *g, int y, int x, int width)
{
    if (!recent_clear(g))
        return;
    char combo[24];
    text(y, x, width, g->perfect_clear ? "PERFECT CLEAR" : clear_name(g->last_clear),
         style(P_GOLD, A_BOLD));
    if (g->combo > 1) {
        snprintf(combo, sizeof combo, "COMBO x%d", g->combo);
        text(++y, x, width, combo, style(P_GOLD, A_NORMAL));
    }
    if (g->last_clear == 4 && g->back_to_back)
        text(y + 1, x, width, "BACK-TO-BACK", style(P_CYAN, A_BOLD));
}

static void run_line(int y, int x, int width, const Game *g)
{
    char line[40];
    if (g->mode == GAME_DAILY_DIG)
        snprintf(line, sizeof line, "DIG LEFT %d/%d", g->dig_remaining, DAILY_DIG_ROWS);
    else if (g->mode == GAME_SPRINT)
        snprintf(line, sizeof line, "LINES %02d/%d", g->lines, SPRINT_LINES);
    else
        snprintf(line, sizeof line, "LINES %d", g->lines);
    text(y, x, width, line, style(P_TEXT, A_NORMAL));
}

static void draw_sides(const UiView *view, int y, int x)
{
    const Game *g = view->game;
    const int well = x + 14, queue = x + 23;
    attr_t label = style(P_MUTED, A_DIM), value = style(P_TEXT, A_BOLD);
    char number[40];

    text(y, x, 12, mode_name(g->mode), style(P_CYAN, A_BOLD));
    snprintf(number, sizeof number, "S %" PRId64, g->score);
    text(y + 1, x, 13, number, value);
    snprintf(number, sizeof number, "LEVEL %d", g->level);
    text(y + 2, x, 13, number, value);
    run_line(y + 3, x, 13, g);
    progress(g, y + 4, x);
    clock_text(number, g->now_ms);
    text(y + 5, x, 13, number, value);
    best_text(number, view, g->mode);
    char best[48];
    snprintf(best, sizeof best, "BEST %s", number);
    text(y + 6, x, 13, best, label);

    draw_well(view, y, well);
    text(y, queue, 13, "HOLD", label);
    preview(LAYER_HOLD, y, queue + 5, g->held, g->hold_used);
    if (g->hold_used)
        text(y, queue + 8, 5, "USED", label);
    text(y + 1, queue, 13, "NEXT", label);
    for (int i = 0; i < NEXT_COUNT; ++i)
        preview(LAYER_NEXT + i, y + 1, queue + 5 + 3 * i, g->next[i], false);
    banner(g, y + 3, queue, 13);
    if (g->perfect_clear && view->effects && recent_clear(g))
        artwork(y + 6, queue, 13, 1, ART_PERFECT, true, g->now_ms - g->clear_at);
    hints(y + 7, x, "[P] PAUSE  [?] HELP  [G] GHOST  [E] FX");
    if (y >= 2) {
        centered(y - 2, "D O T R I S   /   A R C A D E", style(P_CYAN, A_BOLD));
        centered_hints(y + 8, "[Z/X] ROTATE  [SPACE] DROP  [C] HOLD");
    }
}

static void draw_small(const UiView *view)
{
    const Game *g = view->game;
    int extra = rows - MIN_ROWS;
    int y = extra > 6 ? (extra - 6) / 2 : 0;
    attr_t label = style(P_MUTED, A_DIM), value = style(P_TEXT, A_BOLD);
    char number[40];

    if (cols >= 19) {
        int x = (cols - 19) / 2, side = x + 9;
        draw_well(view, y, x);
        text(y, side, 10, mode_name(g->mode), style(P_CYAN, A_BOLD));
        snprintf(number, sizeof number, "S %" PRId64, g->score);
        text(y + 1, side, 10, number, value);
        if (g->mode == GAME_DAILY_DIG)
            snprintf(number, sizeof number, "DIG LEFT %d", g->dig_remaining);
        else if (g->mode == GAME_SPRINT)
            snprintf(number, sizeof number, "L:%d %d/%d", g->level, g->lines, SPRINT_LINES);
        else
            snprintf(number, sizeof number, "L:%d LNS:%d", g->level, g->lines);
        text(y + 2, side, 10, number, value);
        clock_text(number, g->now_ms);
        text(y + 3, side, 10, number, label);
        text(y + 4, side, 10, "HOLD", label);
        preview(LAYER_HOLD, y + 4, side + 5, g->held, g->hold_used);
        text(y + 5, side, 10, "NEXT", label);
        for (int i = 0; i < NEXT_COUNT; ++i)
            preview(LAYER_NEXT + i, y + 6, side + 3 * i, g->next[i], false);
        if (recent_clear(g)) {
            if (g->perfect_clear) {
                centered(y + 7, "PERFECT CLEAR", style(P_GOLD, A_BOLD));
            } else if (g->combo > 1) {
                snprintf(number, sizeof number, "%s x%d", clear_name(g->last_clear), g->combo);
                centered(y + 7, number, style(P_GOLD, A_BOLD));
            } else {
                centered(y + 7, clear_name(g->last_clear), style(P_GOLD, A_BOLD));
            }
        } else {
            centered_hints(y + 7, "[P] PAUSE  [?] HELP");
        }
        if (extra >= 1) {
            best_text(number, view, g->mode);
            char best[48];
            snprintf(best, sizeof best, "BEST %s", number);
            centered(y + 8, best, label);
        }
        if (extra >= 2)
            centered_hints(y + 9, "[G] GHOST  [E] FX");
        return;
    }

    draw_well(view, y, (cols - PACK_W - 2) / 2);
    if (recent_clear(g)) {
        if (g->mode == GAME_DAILY_DIG) {
            snprintf(number, sizeof number, "DIG %d", g->dig_remaining);
            centered(y, number, style(P_CYAN, A_BOLD));
        }
        if (g->perfect_clear) {
            centered(y + 7, cols >= 14 ? "PERFECT CLEAR" : "PERFECT!", style(P_GOLD, A_BOLD));
        } else {
            snprintf(number, sizeof number, "%s%s", clear_name(g->last_clear),
                     g->combo > 1 ? "+" : "");
            centered(y + 7, number, style(P_GOLD, A_BOLD));
        }
    } else {
        if (g->mode == GAME_DAILY_DIG)
            snprintf(number, sizeof number, "DIG %d/%d", g->dig_remaining, DAILY_DIG_ROWS);
        else if (g->mode == GAME_SPRINT)
            snprintf(number, sizeof number, "%d/%d L%d", g->lines, SPRINT_LINES, g->level);
        else
            snprintf(number, sizeof number, "L%d S%" PRId64, g->level, g->score);
        centered(y + 7, number, value);
    }
    if (extra >= 1) {
        clock_text(number, g->now_ms);
        centered(y + 8, number, label);
    }
    if (extra >= 2) {
        int side = (cols - 8) / 2;
        text(y + 9, side, 8, "HOLD", label);
        preview(LAYER_HOLD, y + 9, side + 5, g->held, g->hold_used);
    }
    if (extra >= 3) {
        int side = (cols - 8) / 2;
        text(y + 10, side, 8, "N", label);
        for (int i = 0; i < NEXT_COUNT; ++i)
            preview(LAYER_NEXT + i, y + 10, side + 2 + 2 * i, g->next[i], false);
    }
    if (extra >= 4)
        centered_hints(y + 11, "[?] HELP");
}

static void draw_play(const UiView *view)
{
    if (cols >= SIDE_COLS)
        draw_sides(view, (rows - MIN_ROWS) / 2, (cols - SIDE_COLS) / 2);
    else
        draw_small(view);
}

static void menu_option(int y, int x, int width, const char *name, bool selected)
{
    int length = (int)strlen(name);
    int start = x + (width - length) / 2;
    attr_t ink = selected ? style(P_GOLD, A_BOLD | A_REVERSE) : style(P_MUTED, A_DIM);
    text(y, start, length, name, ink);
    if (selected && width >= length + 2) {
        text(y, start - 1, 1, " ", ink);
        text(y, start + length, 1, " ", ink);
    }
}

static void menu_stat(int y, const char *label, const char *value)
{
    int prefix = (int)strlen(label), length = (int)strlen(value);
    int x = prefix + length < cols ? (cols - prefix - length) / 2 : 0;
    if (prefix)
        text(y, x, prefix, label, style(P_MUTED, A_DIM));
    text(y, x + prefix, length, value, style(P_TEXT, A_BOLD));
}

static void menu_details(int y, const UiView *view)
{
    GameMode mode = view->selected;
    char line[40], best[32];
    attr_t mute = style(P_MUTED, A_DIM);
    if (mode == GAME_DAILY_DIG) {
        char date[32];
        if (cols >= 10)
            utc_text(date, view->daily_day);
        else
            snprintf(date, sizeof date, "%08" PRIu32, view->daily_day);
        if (cols >= 32) {
            snprintf(line, sizeof line, "Dig %d rows  /  ", DAILY_DIG_ROWS);
            menu_stat(y, line, date);
        } else {
            menu_stat(y, "", cols >= 10 && cols < 14 ? date + 4 : date);
        }
    } else if (mode == GAME_SPRINT) {
        snprintf(line, sizeof line, cols >= 32 ? "Clear %d lines against the clock" : "%d lines",
                 SPRINT_LINES);
        centered(y, line, mute);
    } else {
        centered(y, cols >= 20 ? "Chase the high score" : "Endless", mute);
    }

    best_text(best, view, mode);
    const char *label = mode == GAME_MARATHON ? "BEST SCORE  " : "BEST TIME  ";
    int space = cols - (int)strlen(best);
    if (space < (int)strlen(label))
        label = space >= 5 ? "BEST " : "";
    menu_stat(y + 1, label, best);
}

static void menu_controls(int y, bool horizontal)
{
    const char *help = cols >= 15 ? "[?] HELP  [Q] QUIT" : "[?] HELP";
    const char *start = cols >= 15 ? "{ENTER} START" : "{ENTER}";
    const char *move = cols >= 39 ? " SELECT  " : "  ";
    int nav = 2 + (int)strlen(move), play = hint_width(start);
    int width = nav + play + (horizontal ? 2 + hint_width(help) : 0);
    int x = (cols - width) / 2;
    attr_t key = style(P_CYAN, A_BOLD);

    wattrset(stdscr, key);
    glyph(y, x, horizontal ? L'←' : L'↑', key);
    glyph(y, x + 1, horizontal ? L'→' : L'↓', key);
    text(y, x + 2, nav - 2, move, style(P_MUTED, A_DIM));
    hints(y, x + nav, start);
    if (horizontal)
        hints(y, x + nav + play + 2, help);
    else
        centered_hints(y + 1, help);
}

static void draw_menu(const UiView *view)
{
    bool horizontal = cols >= 32;
    bool marquee = horizontal && rows >= 11 && images.drawing;
    bool spaced = horizontal || rows >= 10;
    int height = marquee ? 11 : spaced && !horizontal ? 10 : MIN_ROWS;
    int y = (rows - height) / 2;
    int width = cols < 36 ? cols : 36, x = (cols - width) / 2;

    if (marquee)
        artwork(y, x, width, 4, ART_MENU + view->selected, view->effects, view->wall_ms);
    else
        centered(y, cols >= 11 ? "D O T R I S" : "DOTRIS", style(P_CYAN, A_BOLD));

    int options = y + (marquee ? 5 : spaced ? 2 : 1);
    for (int i = 0; i < GAME_MODE_COUNT; ++i) {
        GameMode mode = (GameMode)i;
        if (horizontal) {
            int left = i * width / GAME_MODE_COUNT, right = (i + 1) * width / GAME_MODE_COUNT;
            menu_option(options, x + left, right - left, mode_name(mode), mode == view->selected);
        } else {
            menu_option(options + i, 0, cols, mode_name(mode), mode == view->selected);
        }
    }
    menu_details(options + (horizontal ? 2 : GAME_MODE_COUNT), view);
    menu_controls(y + height - (horizontal ? 1 : 2), horizontal);
}

static void draw_help(void)
{
    static const char *const controls[] = {
        "[Arrows] / [A D S W]    Move, soft drop, rotate",
        "[X] / [Z]               Rotate right / left",
        "[Space]               Hard drop",
        "[C]                   Hold / swap",
        "[P] / [Esc]             Pause",
        "[G] / [E]               Toggle ghost / effects",
        "[R] / [M]               Restart / menu (paused or finished)",
        "[Q]                   Quit"
    };
    static const char *const medium[] = {
        "[Left] / [Right] or [A] / [D]  Move",
        "[Down] / [S]          Soft drop",
        "[Up] / [W] / [X]       Turn right",
        "[Z]                 Turn left",
        "[Space]             Hard drop",
        "[C]               Hold / swap",
        "[P] / [Esc]        Pause / back",
        "[G] / [E]       Ghost / effects",
        "[R] / [M]        Restart / menu",
        "[Q]                      Quit"
    };
    static const char *const compact[] = {
        "[Arrows] move / rotate", "[X] / [Z] rotate", "[Space] hard drops", "[C] hold   [P] pause",
        "[G] ghost  [E] effects", "[R] retry  [M] menu  [Q] quit"
    };
    static const char *const tiny[] = {
        "[Arrows]", "[Z/X] turn", "[Space] v", "[C] hold", "[P] pause", "[G/E] fx"
    };
    attr_t title = style(P_CYAN, A_BOLD);
    if (rows >= 13 && cols >= 55) {
        int y = (rows - 13) / 2, x = (cols - 55) / 2;
        centered(y, "F I E L D   G U I D E", title);
        for (int i = 0; i < 8; ++i)
            hints(y + 2 + i, x, controls[i]);
        centered_hints(y + 12, "{ENTER} / [ESC]  BACK");
    } else if (rows >= 14 && cols >= 28) {
        int y = (rows - 14) / 2, x = (cols - 28) / 2;
        centered(y, "F I E L D   G U I D E", title);
        for (int i = 0; i < (int)(sizeof medium / sizeof *medium); ++i)
            hints(y + 2 + i, x, medium[i]);
        centered_hints(y + 13, "{ENTER} / [ESC]  BACK");
    } else {
        int y = (rows - MIN_ROWS) / 2;
        centered(y, "CONTROLS", title);
        for (int i = 0; i < 6; ++i)
            centered_hints(y + 1 + i, cols >= 24 ? compact[i] : tiny[i]);
        centered_hints(y + 7, cols >= 13 ? "{ENTER} / [ESC]" : "{ESC} BACK");
    }
}

static void draw_intermission(const UiView *view)
{
    const Game *g = view->game;
    bool paused = view->screen == UI_PAUSE;
    bool won = g->status == GAME_WON;
    bool sprint = g->mode == GAME_SPRINT, dig = g->mode == GAME_DAILY_DIG;
    bool timed = sprint || dig;
    bool large = rows >= 14 && cols >= 31;
    int y = (rows - (large ? 14 : 8)) / 2;
    attr_t label = style(P_MUTED, A_DIM), value = style(P_TEXT, A_BOLD);
    attr_t accent = style(paused ? P_CYAN : won ? P_GOLD : P_ALERT, A_BOLD);
    char score[32], time[32], best[32], line[96];
    snprintf(score, sizeof score, "%" PRId64, g->score);
    clock_text(time, g->now_ms);
    best_text(best, view, g->mode);

    if (large) {
        snprintf(line, sizeof line, "%s / %s", mode_name(g->mode), paused ? "INTERMISSION" : "RUN RESULT");
        centered(y, line, label);
        centered(y + 2, paused ? "P A U S E D" : !won ? "T O P   O U T" :
                 dig ? "D I G   C L E A R E D" : "F I N I S H   L I N E", accent);
        snprintf(line, sizeof line, timed ? "TIME  %s" : "SCORE  %s", timed ? time : score);
        centered(y + 4, line, value);
        if (dig) {
            utc_text(line, view->daily_day);
            centered(y + 5, line, label);
            snprintf(line, sizeof line, "DIG LEFT %d/%d   SCORE %s", g->dig_remaining, DAILY_DIG_ROWS, score);
        } else if (sprint) {
            snprintf(line, sizeof line, "LINES %d / %d   SCORE %s", g->lines, SPRINT_LINES, score);
        } else {
            snprintf(line, sizeof line, "LEVEL %d   LINES %d   %s", g->level, g->lines, time);
        }
        centered(y + 6, line, label);
        snprintf(line, sizeof line, "BEST %s  %s", timed ? "TIME" : "SCORE", best);
        centered(y + 7, line, label);
        enum Artwork art = paused ? ART_PAUSE : won ? ART_WIN : ART_TOP_OUT;
        if (paused ? g->perfect_clear && recent_clear(g) : g->perfect_clears > 0)
            art = won ? ART_CROWN : ART_PERFECT;
        artwork(y + 8, (cols - 29) / 2, 29, 2, art, view->effects, view->wall_ms);
        centered_hints(y + 10, paused ? "{ENTER}  RESUME" : "{R}  PLAY AGAIN");
        centered_hints(y + 12, paused ? "[R] RESTART   [M] MENU   [?] HELP" :
                                        "[M/ESC] MENU   [?] HELP   [Q] QUIT");
    } else {
        centered(y, paused ? "PAUSED" : won ? dig ? "CLEARED" : "FINISHED" : "TOP OUT", accent);
        centered(y + 1, mode_name(g->mode), label);
        centered(y + 2, timed ? time : score, value);
        if (dig)
            snprintf(line, sizeof line, "DIG %d/%d", g->dig_remaining, DAILY_DIG_ROWS);
        else if (sprint)
            snprintf(line, sizeof line, "%d/%d LINES", g->lines, SPRINT_LINES);
        else
            snprintf(line, sizeof line, "LV %d / %dL", g->level, g->lines);
        centered(y + 3, line, label);
        snprintf(line, sizeof line, "BEST %s", best);
        centered(y + 4, cols >= (int)strlen(line) ? line : best, label);
        centered_hints(y + 6, paused ? (cols >= 13 ? "{ENTER} RESUME" : "{ENTER}")
                                     : (cols >= 12 ? "{R} PLAY AGAIN" : "{R} RETRY"));
        centered_hints(y + 7, cols >= 16 ? "[M] MENU  [?] HELP" : "[M] MENU");
    }

    if (g->perfect_clears > 0) {
        snprintf(line, sizeof line, "PERFECT CLEAR x%d", g->perfect_clears);
        centered(y + (large ? 11 : 5),
                 (int)strlen(line) <= cols ? line : cols >= 13 ? "PERFECT CLEAR" : "PERFECT!",
                 style(P_GOLD, A_BOLD));
    }
}

static void text_spark(const ShowerSpark *spark, void *target)
{
    (void)target;
    static const enum Pair colors[SHOWER_TONES] = {P_CYAN, P_GOLD, P_ALERT, P_TEXT};
    int row = spark->y * rows / SHOWER_UNITS, col = spark->x * cols / SHOWER_UNITS;
    if (spark->alpha < 110 || !outside_well(row, col) || room(row, col) <= 0)
        return;

    cchar_t cell;
    wchar_t value[CCHARW_MAX];
    attr_t attrs;
    short pair;
    if (mvwin_wch(stdscr, row, col, &cell) == ERR ||
        getcchar(&cell, value, &attrs, &pair, NULL) == ERR || value[0] != L' ')
        return;

    wchar_t mark = spark->star ? L'✦' : spark->alpha > 195 ? L'⠂' : L'·';
    glyph(row, col, mark, style(colors[spark->tone], spark->star ? A_BOLD : A_NORMAL));
}

static void draw_tetris_shower(const UiView *view)
{
    const Game *g = view->game;
    if (!g || g->status != GAME_WON)
        result_since = -1;
    if (!g || !view->effects || g->clear_at < 0 || g->last_clear != 4)
        return;

    int64_t age;
    if (view->screen == UI_PLAY) {
        age = g->now_ms - g->clear_at;
    } else if (view->screen == UI_RESULT && g->status == GAME_WON && g->clear_at == g->now_ms) {
        if (result_since < 0)
            result_since = view->wall_ms;
        age = view->wall_ms - result_since;
    } else {
        return;
    }
    if (age < 0 || age >= SHOWER_DURATION)
        return;

    int frame = (int)age / SHOWER_FRAME_MS;
    if (images.drawing) {
        DotLayer *layer = image_layer(LAYER_SHOWER, 0, 0, cols, rows, false);
        layer->phase = frame + (view->screen == UI_RESULT ? SHOWER_STEPS : 0);
    } else {
        shower_draw(frame * SHOWER_FRAME_MS, text_spark, NULL);
    }
}

void ui_draw(const UiView *view)
{
    getmaxyx(stdscr, rows, cols);
    bool fits = ui_fits();
    well_col = -1;
    images.queued = 0;
    images.drawing = images.supported && fits && view->screen != UI_HELP &&
                     kitty_cell_size(&images.width, &images.height) &&
                     images.width >= 4 && images.height >= 8 &&
                     images.width <= 128 && images.height <= 256;
    werase(stdscr);
    if (!fits) {
        if (rows < 2)
            centered(0, "RESIZE", style(P_GOLD, A_BOLD));
        else {
            int y = (rows - 2) / 2;
            centered(y, "RESIZE", style(P_GOLD, A_BOLD));
            if (cols >= 3)
                centered(y + 1, cols >= 13 ? "9x8 minimum" : "9x8", style(P_MUTED, A_DIM));
        }
    } else {
        switch (view->screen) {
        case UI_MENU:   draw_menu(view); break;
        case UI_PLAY:   draw_play(view); break;
        case UI_PAUSE:
        case UI_RESULT: draw_intermission(view); break;
        case UI_HELP:   draw_help(); break;
        }
        draw_tetris_shower(view);
    }
    wattrset(stdscr, A_NORMAL);
    wnoutrefresh(stdscr);
    bool redraw = is_cleared(curscr);
    doupdate();
    if ((images.queued || images.live) && !present_layers(redraw)) {
        ui_end();
        ui_draw(view);
    }
}
