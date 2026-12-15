#ifndef KITTY_H
#define KITTY_H

#include <stdbool.h>
#include <stdint.h>

bool kitty_init(void);
bool kitty_cell_size(int *width, int *height);
bool kitty_show(unsigned slot, int row, int col, int cols, int rows,
                int width, int height, const uint8_t *rgba);
void kitty_remove(unsigned slot);
void kitty_end(void);

#endif
