#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <curses.h>
#include <zlib.h>

#include "kitty.h"

#define APC "\033_G"
#define ST  "\033\\"

enum { SLOT_COUNT = 7, PROBE_MS = 300, PAYLOAD_MAX = 4096 };

static bool supported;
static unsigned active_slots;
static uint32_t image_base;
static uint8_t *compressed;
static size_t compression_capacity;

static int64_t monotonic_ms(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
        return -1;
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static bool env_set(const char *name) {
    const char *value = getenv(name);
    return value && *value;
}

static bool probe_reply(uint32_t id) {
    char prefix[sizeof APC + sizeof "i=4294967295;"];
    size_t prefix_len = (size_t)snprintf(prefix, sizeof prefix, APC "i=%" PRIu32 ";", id);
    int keys[96];
    size_t count = 0, matched = 0, start = 0;
    bool ok = false;
    int64_t now = monotonic_ms();
    if (now < 0)
        return false;
    int64_t deadline = now + PROBE_MS;
    int delay = wgetdelay(stdscr), escdelay = get_escdelay();
    if (escdelay > 10)
        set_escdelay(10);

    while (count < sizeof keys / sizeof *keys && now >= 0 && now < deadline) {
        wtimeout(stdscr, (int)(deadline - now));
        int key = wgetch(stdscr);
        if (key == ERR)
            break;
        keys[count++] = key;
        if (matched < prefix_len) {
            matched = key == prefix[matched] ? matched + 1 : (key == '\033');
            if (matched == prefix_len)
                start = count - prefix_len;
        } else if (keys[count - 2] == '\033' && key == '\\') {
            size_t payload = start + prefix_len;
            ok = count == payload + 4 && keys[payload] == 'O' && keys[payload + 1] == 'K';
            count = start;
            break;
        } else if (keys[count - 2] == '\033' || (key != '\033' && (key < ' ' || key > '~'))) {
            matched = key == '\033';
        }
        now = monotonic_ms();
    }

    if (escdelay > 10)
        set_escdelay(escdelay);
    wtimeout(stdscr, delay);
    while (count)
        ungetch(keys[--count]);
    return ok;
}

bool kitty_init(void) {
    const char *term = getenv("TERM");
    if (env_set("TMUX") || env_set("STY") ||
        (term && (!strncmp(term, "tmux", 4) || !strncmp(term, "screen", 6))) ||
        (!(term && !strcmp(term, "xterm-kitty")) && !env_set("KITTY_WINDOW_ID")) ||
        !isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO))
        return false;

    image_base = UINT32_C(0x80000000) | (((uint32_t)getpid() << 3) & UINT32_C(0x7ffffff8));
    if (doupdate() == ERR ||
        fprintf(stdout, APC "a=q,t=d,i=%" PRIu32 ",s=1,v=1,f=24;AAAA" ST, image_base) < 0 ||
        fflush(stdout) == EOF)
        return false;
    supported = probe_reply(image_base);
    return supported;
}

bool kitty_cell_size(int *width, int *height) {
    struct winsize size;
    if (!supported || ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) < 0 ||
        !size.ws_col || !size.ws_row || size.ws_xpixel < size.ws_col || size.ws_ypixel < size.ws_row)
        return false;
    *width = size.ws_xpixel / size.ws_col;
    *height = size.ws_ypixel / size.ws_row;
    return true;
}

static size_t base64(char *out, const uint8_t *input, size_t len) {
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t n = 0;
    while (len >= 3) {
        out[n++] = alphabet[input[0] >> 2];
        out[n++] = alphabet[((input[0] & 3) << 4) | (input[1] >> 4)];
        out[n++] = alphabet[((input[1] & 15) << 2) | (input[2] >> 6)];
        out[n++] = alphabet[input[2] & 63];
        input += 3;
        len -= 3;
    }
    if (len) {
        unsigned b = len == 2 ? input[1] : 0;
        out[n++] = alphabet[input[0] >> 2];
        out[n++] = alphabet[((input[0] & 3) << 4) | (b >> 4)];
        out[n++] = len == 2 ? alphabet[(b & 15) << 2] : '=';
        out[n++] = '=';
    }
    return n;
}

bool kitty_show(unsigned slot, int row, int col, int cols, int rows,
                int width, int height, const uint8_t *rgba) {
    if (!supported || slot < 1 || slot > SLOT_COUNT || row < 0 || row >= LINES ||
        col < 0 || col >= COLS || cols < 1 || cols > COLS - col || rows < 1 || rows > LINES - row ||
        width < 1 || height < 1 || !rgba)
        return false;

    uint64_t bytes = (uint64_t)width * height * 4;
    if (bytes > SIZE_MAX || bytes > ULONG_MAX)
        return false;
    uLongf compressed_len = compressBound((uLong)bytes);
    if (compressed_len < bytes || compressed_len > SIZE_MAX)
        return false;
    if (compressed_len > compression_capacity) {
        uint8_t *buffer = realloc(compressed, (size_t)compressed_len);
        if (!buffer)
            return false;
        compressed = buffer;
        compression_capacity = (size_t)compressed_len;
    }
    if (compress2(compressed, &compressed_len, rgba, (uLong)bytes, Z_BEST_SPEED) != Z_OK)
        return false;

    active_slots |= 1u << slot;
    bool ok = fprintf(stdout, "\0337\033[%d;%dH", row + 1, col + 1) >= 0;
    for (size_t pos = 0; ok && pos < compressed_len;) {
        size_t len = compressed_len - pos;
        if (len > PAYLOAD_MAX / 4 * 3)
            len = PAYLOAD_MAX / 4 * 3;
        char payload[PAYLOAD_MAX];
        size_t encoded = base64(payload, compressed + pos, len);
        int more = pos + len < compressed_len;
        int header = pos ? fprintf(stdout, APC "m=%d,q=2;", more) :
            fprintf(stdout, APC "a=T,i=%" PRIu32 ",f=32,o=z,s=%d,v=%d,c=%d,r=%d,z=-1,C=1,q=2,m=%d;",
                    image_base | (uint32_t)slot, width, height, cols, rows, more);
        ok = header >= 0 && fwrite(payload, 1, encoded, stdout) == encoded && fputs(ST, stdout) != EOF;
        pos += len;
    }
    if (fputs("\0338", stdout) == EOF || fflush(stdout) == EOF)
        return false;
    return ok;
}

void kitty_remove(unsigned slot) {
    if (slot < 1 || slot > SLOT_COUNT || !(active_slots & (1u << slot)))
        return;
    if (fprintf(stdout, APC "a=d,d=I,i=%" PRIu32 ",q=2" ST, image_base | (uint32_t)slot) >= 0 &&
        fflush(stdout) != EOF)
        active_slots &= ~(1u << slot);
}

void kitty_end(void) {
    for (unsigned slot = 1; slot <= SLOT_COUNT; ++slot)
        kitty_remove(slot);
    free(compressed);
    compressed = NULL;
    compression_capacity = 0;
    supported = false;
}
