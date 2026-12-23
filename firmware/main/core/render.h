/*
 * Draws the world into a 466x466 RGB565 picture and says which parts changed since last time,
 * so the board only sends those to the screen. Plain C.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "world.h"

#define MAX_OPS 320
#define MAX_RECTS 24        /* LVGL gives up and redraws everything past 32 */

typedef struct { int16_t x0, y0, x1, y1; } rect_t;   /* x1 and y1 are inside the rectangle */

/* One thing drawn on top of the scene. Compared byte for byte between frames. */
typedef struct {
    uint8_t type, alpha, face, color;
    int16_t a, b, c, d, e;  /* shape; see render.c for what each type keeps here */
    int8_t dx, dy;
    uint16_t rgb;
    rect_t box;
} render_op_t;

typedef struct {
    uint16_t *fb;                 /* the picture, SCREEN_PX * SCREEN_PX */
    uint16_t *bg;                 /* the current scene with nothing on it, same size */
    /* fills bg with a scene's still art */
    void (*load_scene)(scene_t scene, uint16_t *dst);
    int bg_key;                   /* what is in bg now, -1 before the first frame */
    render_op_t ops[2][MAX_OPS];
    int nops[2], cur;
    /* the drawing, and the part of it that has been woken up */
    const uint8_t *ink;
    int live_x, live_y, live_w, live_h;
    rect_t rects[MAX_RECTS];      /* what changed in the last frame */
    int nrects;
} render_t;

void render_init(render_t *r, uint16_t *fb, uint16_t *bg, void (*load_scene)(scene_t, uint16_t *));
/*
 * Draws this frame. Afterwards r->rects[0 .. r->nrects-1] cover every pixel that changed.
 * It takes note of what has been drawn in ink since last time and forgets it in the world.
 */
void render_frame(render_t *r, world_t *w);
/* Forget what was drawn, so the next frame draws everything. */
void render_reset(render_t *r);
