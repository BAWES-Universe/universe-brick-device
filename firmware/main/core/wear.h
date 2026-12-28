/*
 * What the Brick puts on, from the approved mock, on its own 32-square grid. It is part of the
 * Brick: it squashes, leans, turns and flies with it.
 */
#pragma once

#include <stdint.h>

#include "living.h"

/* the grid with room round the Brick for a hat, an umbrella and a cup */
#define WEAR_LEFT 4
#define WEAR_TOP 8
#define BRICK_GRID_W 44
#define BRICK_GRID_H 44

typedef struct { uint8_t what, colour; int8_t x, y; uint8_t w, h; } wear_rect_t;

static const uint32_t WEAR_COLOUR[] = {
    0xd8343f, 0xf7ede0, 0xb3232f, 0xf06a6f, 0xdccfbd, 0xffffff, 0x17141c, 0x7fd4ff, 0x5a63d8, 0xe9ecff,
    0xffda6b, 0x7f88f0, 0x8a5a34, 0x1d5fc4, 0x2f7df0, 0x7fb0ff, 0xa5461c,
};
enum { W_RED, W_CREAM, W_DARKRED, W_PINK, W_TAN, W_WHITE, W_INK, W_GLINT, W_CAP, W_PALE, W_GOLD, W_CAPLIGHT,
       W_WOOD, W_UMB_DARK, W_UMB, W_UMB_LIGHT, W_TEA, W_COLOURS };

/* in the order they are put on */
static const wear_rect_t WEAR_RECT[] = {
    { WEAR_BEANIE, W_RED, 4, 4, 24, 5 }, { WEAR_BEANIE, W_RED, 5, 2, 22, 2 }, { WEAR_BEANIE, W_RED, 8, 1, 16, 1 },
    { WEAR_BEANIE, W_PINK, 7, 3, 4, 5 }, { WEAR_BEANIE, W_DARKRED, 22, 2, 5, 7 },
    { WEAR_BEANIE, W_CREAM, 3, 8, 26, 3 }, { WEAR_BEANIE, W_TAN, 6, 8, 1, 3 }, { WEAR_BEANIE, W_TAN, 10, 8, 1, 3 },
    { WEAR_BEANIE, W_TAN, 14, 8, 1, 3 }, { WEAR_BEANIE, W_TAN, 18, 8, 1, 3 }, { WEAR_BEANIE, W_TAN, 22, 8, 1, 3 },
    { WEAR_BEANIE, W_TAN, 26, 8, 1, 3 }, { WEAR_BEANIE, W_WHITE, 13, -3, 6, 4 },

    { WEAR_NIGHTCAP, W_CAP, 5, 7, 22, 3 }, { WEAR_NIGHTCAP, W_CAP, 8, 4, 17, 3 },
    { WEAR_NIGHTCAP, W_CAP, 13, 1, 13, 3 }, { WEAR_NIGHTCAP, W_CAP, 20, -1, 8, 2 },
    { WEAR_NIGHTCAP, W_CAP, 25, 1, 4, 4 }, { WEAR_NIGHTCAP, W_PALE, 4, 9, 24, 2 },
    { WEAR_NIGHTCAP, W_GOLD, 25, 4, 5, 4 }, { WEAR_NIGHTCAP, W_CAPLIGHT, 10, 5, 3, 2 },
    { WEAR_NIGHTCAP, W_CAPLIGHT, 16, 3, 3, 2 },

    { WEAR_UMBRELLA, W_WOOD, 30, 2, 2, 25 }, { WEAR_UMBRELLA, W_WOOD, 28, 26, 4, 2 },
    { WEAR_UMBRELLA, W_UMB_DARK, -2, 2, 36, 3 }, { WEAR_UMBRELLA, W_UMB, 0, -1, 32, 3 },
    { WEAR_UMBRELLA, W_UMB, 4, -4, 24, 3 }, { WEAR_UMBRELLA, W_UMB, 9, -6, 14, 2 },
    { WEAR_UMBRELLA, W_UMB_LIGHT, 9, -4, 5, 6 }, { WEAR_UMBRELLA, W_UMB_LIGHT, 6, -1, 6, 3 },
    { WEAR_UMBRELLA, W_GOLD, -2, 5, 5, 2 }, { WEAR_UMBRELLA, W_GOLD, 8, 5, 5, 2 },
    { WEAR_UMBRELLA, W_GOLD, 18, 5, 5, 2 }, { WEAR_UMBRELLA, W_GOLD, 29, 5, 5, 2 },

    { WEAR_SHADES, W_INK, 7, 21, 8, 4 }, { WEAR_SHADES, W_INK, 17, 21, 8, 4 }, { WEAR_SHADES, W_INK, 15, 21, 2, 1 },
    { WEAR_SHADES, W_INK, 4, 21, 3, 1 }, { WEAR_SHADES, W_INK, 25, 21, 4, 1 }, { WEAR_SHADES, W_GLINT, 8, 22, 2, 1 },
    { WEAR_SHADES, W_GLINT, 18, 22, 2, 1 },

    { WEAR_SCARF, W_RED, 3, 27, 26, 3 }, { WEAR_SCARF, W_CREAM, 6, 27, 2, 3 }, { WEAR_SCARF, W_CREAM, 12, 27, 2, 3 },
    { WEAR_SCARF, W_CREAM, 18, 27, 2, 3 }, { WEAR_SCARF, W_CREAM, 24, 27, 2, 3 },
    { WEAR_SCARF, W_DARKRED, 20, 30, 5, 4 }, { WEAR_SCARF, W_CREAM, 20, 32, 5, 1 },

    { WEAR_TEA, W_CREAM, 31, 25, 6, 1 }, { WEAR_TEA, W_CREAM, 32, 26, 4, 3 }, { WEAR_TEA, W_CREAM, 31, 29, 6, 1 },
    { WEAR_TEA, W_TEA, 32, 25, 4, 3 },
};

#define WEAR_RECTS (int)(sizeof WEAR_RECT / sizeof WEAR_RECT[0])

/* How far the Brick and what it has on reach, in its own pixels: left, top, right, bottom. */
static inline void wear_reach(unsigned wear, int *u0, int *v0, int *u1, int *v1)
{
    *u0 = *v0 = 0;
    *u1 = *v1 = 32;
    for (int i = 0; wear && i < WEAR_RECTS; i++) {
        const wear_rect_t *w = &WEAR_RECT[i];
        if (!(wear & w->what)) continue;
        if (w->x < *u0) *u0 = w->x;
        if (w->y < *v0) *v0 = w->y;
        if (w->x + w->w > *u1) *u1 = w->x + w->w;
        if (w->y + w->h > *v1) *v1 = w->y + w->h;
    }
}
