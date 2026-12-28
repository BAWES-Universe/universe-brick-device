/* Shared between render.c and draw_apps.c: the display list and how to add to it. */
#pragma once

#include <math.h>

#include "render.h"

enum {
    OP_RECT, OP_LINE, OP_ELLIPSE, OP_RING, OP_BRICK, OP_WALL, OP_CLOUD, OP_PILL, OP_TEXT, OP_WIPE,
    OP_ARC, OP_GLYPH, OP_SPRITE, OP_TRI, OP_LIVE, OP_SPIN, OP_BLUR, OP_BARS,
    OP_QR, OP_NETGLYPH, OP_STICKER, OP_RIPPLE, OP_HUB
};

#define TAU_F 6.2831853f
#define STICK_TURNS 64      /* a sticker turns in this many steps */

static inline int q4(float v) { return (int)floorf(v * 4 + .5f); }
static inline float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static inline uint16_t rgb565(uint32_t c)
{
    /* to the nearest step: cutting the low bits off turns dark greys blue */
    const uint32_t red = (((c >> 16) & 0xFF) * 31 + 127) / 255, green = (((c >> 8) & 0xFF) * 63 + 127) / 255,
                   blue = ((c & 0xFF) * 31 + 127) / 255;
    return (uint16_t)(red << 11 | green << 5 | blue);
}

/* alpha in 0..255, worked out in 32 steps: green sits between red and blue so all three mix at once */
static inline void blend(uint16_t *dst, uint16_t src, int alpha)
{
    const uint32_t a = (uint32_t)(alpha + 4) >> 3;
    if (a >= 32) {
        *dst = src;
        return;
    }
    if (!a) return;
    uint32_t d = (*dst | ((uint32_t)*dst << 16)) & 0x07E0F81Fu;
    const uint32_t s = (src | ((uint32_t)src << 16)) & 0x07E0F81Fu;
    d = (d + (((s - d) * a) >> 5)) & 0x07E0F81Fu;
    *dst = (uint16_t)(d | (d >> 16));
}

/* fminf and fmaxf are calls into a library on the chip: these are a compare and a move */
static inline float minf(float a, float b) { return a < b ? a : b; }
static inline float maxf(float a, float b) { return a > b ? a : b; }

/* n pixels of one colour, two at a time */
/* floor and ceil as whole numbers: this chip has no instruction for them, so floorf() is a call
   into a library, and the painters ask at both ends of every row of every shape */
static inline int ifloor(float v)
{
    const int i = (int)v;
    return i - ((float)i > v);
}
static inline int iceil(float v)
{
    const int i = (int)v;
    return i + ((float)i < v);
}

static inline void fill_run(uint16_t *p, int n, uint16_t color)
{
    typedef uint32_t __attribute__((may_alias)) pair_t;
    if (n <= 0) return;
    if ((uintptr_t)p & 2) {
        *p++ = color;
        n--;
    }
    const uint32_t both = color | (uint32_t)color << 16;
    pair_t *w = (pair_t *)p;
    for (; n >= 8; n -= 8, w += 4) w[0] = w[1] = w[2] = w[3] = both;
    for (; n >= 2; n -= 2) *w++ = both;
    if (n) *(uint16_t *)w = color;
}

/* n pixels with one colour laid over them at one strength, the same as blend() pixel by pixel */
static inline void blend_run(uint16_t *p, int n, uint16_t color, int alpha)
{
    const uint32_t a = (uint32_t)(alpha + 4) >> 3;
    if (a >= 32) {
        fill_run(p, n, color);
        return;
    }
    if (!a) return;
    const uint32_t s = (color | ((uint32_t)color << 16)) & 0x07E0F81Fu;
    for (; n > 0; n--, p++) {
        uint32_t d = (*p | ((uint32_t)*p << 16)) & 0x07E0F81Fu;
        d = (d + (((s - d) * a) >> 5)) & 0x07E0F81Fu;
        *p = (uint16_t)(d | (d >> 16));
    }
}

/* keeps in [*from, *to] the x for which at + (x - x0) * step stays in [0, edge); a px to spare */
static inline void inside(int at, int step, unsigned edge, int x0, int *from, int *to)
{
    if (!step) {
        if ((unsigned)at >= edge) *to = *from - 1;
        return;
    }
    int a = x0 + (step > 0 ? -at : (int)edge - at) / step - 1;
    int z = x0 + (step > 0 ? (int)edge - at : -at) / step + 1;
    if (a > *from) *from = a;
    if (z < *to) *to = z;
}

/*
 * 1 / sqrt(x) to within five parts in a million, from a guess made of the number's own bits and two
 * rounds of Newton. A square root here is a call and a division is done in software, and an oval needs
 * two of one and one of the other for every edge pixel. The same sums on the PC as on the board.
 */
static inline float one_over_root(float x)
{
    union { float f; uint32_t i; } u = { x };
    u.i = 0x5f375a86u - (u.i >> 1);
    float y = u.f;
    y *= 1.5f - .5f * x * y * y;
    y *= 1.5f - .5f * x * y * y;
    return y;
}

/* how many steps from here stay in the same cell, in 16.16; `most` when it never leaves */
static inline int cell_steps(int at, int step, int most)
{
    if (step > 0) return (int)((0x10000u - (at & 0xFFFF) + (unsigned)step - 1) / (unsigned)step);
    if (step < 0) return (int)((unsigned)(at & 0xFFFF) / (unsigned)-step) + 1;
    return most;
}

/*
 * The x in [0, n) for which at + x * step lies in [lo, hi), for a step that goes forward:
 * [*from, *to).
 */
static inline void steps_within(int at, int step, int lo, int hi, int n, int *from, int *to)
{
    const int below = lo - at, above = hi - at;
    *from = below <= 0 ? 0 : (below + step - 1) / step;
    *to = above <= 0 ? 0 : (above + step - 1) / step;
    if (*to > n) *to = n;
}

render_op_t render_op_new(int type, uint32_t color, float alpha);
void render_add(render_t *r, render_op_t op, float x0, float y0, float x1, float y1);
void render_add_rect(render_t *r, float x, float y, float w, float h, uint32_t color, float alpha);
void render_add_ellipse(render_t *r, int type, float cx, float cy, float rx, float ry, uint32_t color, float alpha);
void render_add_brick(render_t *r, float x, float y, float px, float q, float lean, float rot,
                      brick_face_t face, int color, int dx, int dy);

/* from bars.c: a ring of bars pointing in from radius, lengths in unit px, one item in the list */
void render_add_bars(render_t *r, int count, int radius, float width, float unit, uint32_t color,
                     const uint8_t *len, const uint8_t *alpha);     /* alpha NULL: all solid */
void bars_paint(const render_t *r, uint16_t *fb, const render_op_t *op, rect_t clip);
/* marks the tiles the bars paint; given what was there before, only where they changed */
void bars_mark(const render_op_t *op, const uint8_t *len, const uint8_t *alpha,
               const uint8_t *was_len, const uint8_t *was_alpha, int tile, uint32_t *tiles);

/* from draw_apps.c */
void apps_build_static(render_t *r, const world_t *w);  /* what never moves on an app's screen */
void apps_build(render_t *r, const world_t *w);         /* what does */
/* marks the tiles (tile px across, rows of them) that an OP_SPIN paints */
void apps_spin_cover(const render_op_t *op, int tile, uint32_t *tiles, int rows);
/* how near to and how far from the middle an OP_BLUR paints */
void apps_blur_span(int *in, int *out);
void apps_build_ring(render_t *r, const world_t *w);
void apps_build_leaving(render_t *r, const world_t *w);  /* the ring's icons on their way out */
void apps_build_status(render_t *r, const world_t *w);  /* the focus and music marks round the rim */
void apps_build_power(render_t *r, const world_t *w);   /* the cable and battery signs, on every screen */
/* draw_apps.c's words and pills, for draw_net.c */
void apps_words(render_t *r, int font, const char *s, float cx, float cy, uint32_t color);
void apps_pill(render_t *r, int cx, int cy, int width, int height, uint32_t color);
void apps_pill_faded(render_t *r, int cx, int cy, int width, int height, uint32_t color, float alpha);
/* cut short with dots when wider than `width` */
void apps_words_within(render_t *r, int font, const char *s, float width, float cx, float cy, uint32_t color);
int apps_words_width(int font, const char *s);
/* The first `bytes` of UTF-8 text in the caption's letters (FONT_MID's size, any Latin letter). */
int apps_caption_width(const char *s, int bytes);
void apps_caption(render_t *r, const char *s, int bytes, float cx, float cy, uint32_t color);

/* from draw_talk.c: the whole picture while a talk screen is up */
void talk_build_screen(render_t *r, const world_t *w);

/* from draw_net.c */
void net_build(render_t *r, const world_t *w);          /* VIEW_SETUP */
void net_build_home(render_t *r, const world_t *w);     /* the time and the signal sign */
void net_paint(const render_t *r, uint16_t *fb, const render_op_t *op, rect_t clip);

int apps_bg_key(const world_t *w);
/* returns the one colour it put there, or -1 if there is more than one */
uint16_t apps_bg_color(const world_t *w);
/* The drawing's ink in one row of the still picture: whether there is any, and putting it in. */
bool apps_has_ink(const world_t *w, int y, int x0, int x1);
void apps_add_ink(const world_t *w, uint16_t *row, int y, int x0, int x1);
void apps_paint(const render_t *r, uint16_t *fb, const render_op_t *op, rect_t clip);

/* from draw_fun.c: what playing with the Brick has set off */
void fun_build(render_t *r, const world_t *w, bool front);
void fun_paint_sticker(uint16_t *fb, const render_op_t *op, rect_t c);
void fun_paint_ripple(uint16_t *fb, const render_op_t *op, rect_t c);
