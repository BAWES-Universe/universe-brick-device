/* Shared between render.c and draw_apps.c: the display list and how to add to it. */
#pragma once

#include <math.h>

#include "render.h"

enum {
    OP_RECT, OP_LINE, OP_ELLIPSE, OP_RING, OP_BRICK, OP_WALL, OP_CLOUD, OP_PILL, OP_TEXT, OP_WIPE,
    OP_ARC, OP_GLYPH, OP_SPRITE, OP_TRI, OP_PET, OP_LIVE
};

#define TAU_F 6.2831853f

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

render_op_t render_op_new(int type, uint32_t color, float alpha);
void render_add(render_t *r, render_op_t op, float x0, float y0, float x1, float y1);
void render_add_rect(render_t *r, float x, float y, float w, float h, uint32_t color, float alpha);
void render_add_ellipse(render_t *r, int type, float cx, float cy, float rx, float ry, uint32_t color, float alpha);
void render_add_brick(render_t *r, float x, float y, float px, float q, float lean, float rot,
                      brick_face_t face, int color, int dx, int dy);

/* from draw_apps.c */
void apps_build_static(render_t *r, const world_t *w);  /* what never moves on an app's screen */
void apps_build(render_t *r, const world_t *w);         /* what does */
void apps_build_ring(render_t *r, const world_t *w);
void apps_build_status(render_t *r, const world_t *w);  /* the focus and music marks round the rim */
int apps_bg_key(const world_t *w);
void apps_load_bg(const world_t *w, uint16_t *bg, rect_t clip);
void apps_paint(const render_t *r, uint16_t *fb, const render_op_t *op, rect_t clip);
