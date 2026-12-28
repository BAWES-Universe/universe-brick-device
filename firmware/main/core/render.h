/*
 * Draws the world into a 466x466 RGB565 picture and says which parts changed since last time,
 * so the board only sends those to the screen. Plain C.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "world.h"

#define MAX_OPS 320
#define MAX_RECTS 30        /* each is a window to open on the panel, which has a cost of its own */
#define STRIP_LINES 30      /* the most lines painted and sent in one piece */
#define PICTURE_ROWS 24     /* lines of a new living picture made in one frame */
#define PICTURE_SHOWN 58    /* and lines of it shown in one */

typedef struct { int16_t x0, y0, x1, y1; } rect_t;   /* x1 and y1 are inside the rectangle */

/* One thing drawn on top of the scene. Compared byte for byte between frames. */
typedef struct render_op {
    uint8_t type, alpha, face, color;
    int16_t a, b, c, d, e;  /* shape; see render.c for what each type keeps here */
    int8_t dx, dy;
    uint16_t rgb;
    rect_t box;
} render_op_t;

typedef struct render {
    uint16_t *fb;                 /* the whole picture, SCREEN_PX * SCREEN_PX, or NULL where nobody keeps one */
    uint16_t *bg;                 /* the current scene with nothing on it, same size */
    /* fills bg with a scene's still art */
    int bg_key;                   /* what is in bg now, -1 before the first frame */
    /* a second picture of the same size for home's scene, or NULL: kept while apps use bg, so that
       coming home or waking loads nothing */
    uint16_t *home;
    int home_key;                 /* the scene in it, -1 for none */
    const uint16_t *src;          /* the one this frame is painted on: bg or home */
    int ready0, ready1;           /* an app's rows that are in bg so far, none if ready0 > ready1 */
    bool write_flat;              /* for the tests: rows of one colour are written out like the rest */
    /*
     * The living picture changes a few lines a frame: the new one is made in spare, a buffer of the
     * same size (or NULL: made straight over the old), and then copied over band by band.
     */
    uint16_t *spare;
    living_t making;              /* the sky the new picture is of */
    uint16_t making_picture, have_picture;  /* world's numbers: the one being made, the one shown */
    int made, shown;              /* lines made (-1: nothing under way) and copied over */
    render_op_t ops[2][MAX_OPS];
    bool still;                   /* the list is for the still picture: when full, paint it and go on */
    rect_t still_area;
    uint32_t dropped;             /* things left out of a moving frame for want of room: should stay 0 */
    /* rows of bg that are all flat_color: filled instead of copied, much quicker than slow memory */
    uint8_t flat[SCREEN_PX];
    uint16_t flat_color;
    int nops[2], cur;
    uint8_t bar_len[2][BARS_MAX], bar_alpha[2][BARS_MAX];  /* for the ring of music bars */
    /* the drawing, and the part of it that has been woken up */
    const uint8_t *ink;
    int live_x, live_y, live_w, live_h;
    /* the setup code on the screen, kept until the name or password changes */
    uint8_t qr[NET_QR_BYTES];
    char qr_for[201];
    rect_t rects[MAX_RECTS];      /* what changed in the last frame */
    int nrects;
} render_t;

void render_init(render_t *r, uint16_t *fb, uint16_t *bg);
/*
 * Draws this frame. Afterwards r->rects[0 .. r->nrects-1] cover every pixel that changed.
 * It takes note of what has been drawn in ink since last time and forgets it in the world.
 */
void render_frame(render_t *r, world_t *w);
/*
 * Paints one piece of the picture as the last render_frame left it, from the still picture and
 * the list, needing no whole picture: strip is SCREEN_PX wide and its first line is piece.y0.
 * Only the piece's own columns of those lines are written. Its height is at most STRIP_LINES.
 */
void render_strip(const render_t *r, rect_t piece, uint16_t *strip);

#if BRICK_PAINT_STATS
/* For the timing build: what each kind of thing costs to paint. Kind RENDER_STAT_STILL is the
   still picture's copying. The host gives the clock and takes the figures. */
#define RENDER_STAT_STILL 31
uint32_t render_ticks(void);
void render_stat(int kind, uint32_t ticks, int pixels);
#endif
/*
 * Makes a painted strip ready for the panel, in place: the piece's w columns from x0 moved to the
 * front, h lines of them, with each pixel's two bytes turned round. x0 and w are even.
 */
void strip_pack(uint16_t *strip, int x0, int w, int h);
/* Forget what was drawn, so the next frame draws everything. */
void render_reset(render_t *r);
