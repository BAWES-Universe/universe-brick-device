#include "render.h"

#include <math.h>
#include <string.h>

#include "brick_text.h"

#define TAU_F 6.2831853f

enum { OP_RECT, OP_LINE, OP_ELLIPSE, OP_RING, OP_BRICK, OP_WALL, OP_CLOUD, OP_PILL, OP_TEXT, OP_WIPE };
#define KEY_SKY SCENE_COUNT   /* the game's sky, after the scenes */

static int q4(float v) { return (int)floorf(v * 4 + .5f); }

static uint16_t rgb565(uint32_t c)
{
    /* to the nearest step: cutting the low bits off turns dark greys blue */
    const uint32_t red = (((c >> 16) & 0xFF) * 31 + 127) / 255, green = (((c >> 8) & 0xFF) * 63 + 127) / 255,
                   blue = ((c & 0xFF) * 31 + 127) / 255;
    return (uint16_t)(red << 11 | green << 5 | blue);
}

static uint8_t alpha8(float a) { return (uint8_t)(a <= 0 ? 0 : a >= 1 ? 255 : a * 255 + .5f); }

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

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

/* ---------------------------------------------------------------- building the list */

static void add(render_t *r, render_op_t op, float x0, float y0, float x1, float y1)
{
    int bx0 = (int)floorf(x0) - 1, by0 = (int)floorf(y0) - 1;
    int bx1 = (int)ceilf(x1) + 1, by1 = (int)ceilf(y1) + 1;
    if (bx0 < 0) bx0 = 0;
    if (by0 < 0) by0 = 0;
    if (bx1 > SCREEN_PX - 1) bx1 = SCREEN_PX - 1;
    if (by1 > SCREEN_PX - 1) by1 = SCREEN_PX - 1;
    if (bx0 > bx1 || by0 > by1 || r->nops[r->cur] >= MAX_OPS) return;
    op.box = (rect_t){ (int16_t)bx0, (int16_t)by0, (int16_t)bx1, (int16_t)by1 };
    r->ops[r->cur][r->nops[r->cur]++] = op;
}

static render_op_t op_new(int type, uint32_t color, float alpha)
{
    render_op_t op;
    memset(&op, 0, sizeof op);     /* padding too: ops are compared byte for byte */
    op.type = (uint8_t)type;
    op.alpha = alpha8(alpha);
    op.rgb = rgb565(color);
    return op;
}

static void add_rect(render_t *r, float x, float y, float w, float h, uint32_t color, float alpha)
{
    render_op_t op = op_new(OP_RECT, color, alpha);
    op.a = (int16_t)q4(x);
    op.b = (int16_t)q4(y);
    op.c = (int16_t)q4(w);
    op.d = (int16_t)q4(h);
    add(r, op, x, y, x + w, y + h);
}

/* a 2 px wide line with round ends */
static void add_line(render_t *r, float x0, float y0, float x1, float y1, uint32_t color, float alpha)
{
    render_op_t op = op_new(OP_LINE, color, alpha);
    op.a = (int16_t)q4(x0);
    op.b = (int16_t)q4(y0);
    op.c = (int16_t)q4(x1);
    op.d = (int16_t)q4(y1);
    add(r, op, fminf(x0, x1) - 1, fminf(y0, y1) - 1, fmaxf(x0, x1) + 1, fmaxf(y0, y1) + 1);
}

static void add_ellipse(render_t *r, int type, float cx, float cy, float rx, float ry, uint32_t color, float alpha)
{
    render_op_t op = op_new(type, color, alpha);
    op.a = (int16_t)q4(cx);
    op.b = (int16_t)q4(cy);
    op.c = (int16_t)q4(rx);
    op.d = (int16_t)q4(ry);
    add(r, op, cx - rx - 1, cy - ry - 1, cx + rx + 1, cy + ry + 1);
}

/* Fades change in 16 steps, so a slowly twinkling star is not resent every single frame. */
static float steps(float a) { return floorf(a * 16 + .5f) / 16; }

static void add_scene_motion(render_t *r, const world_t *w)
{
    const double now = w->now;
    if (w->scene == SCENE_SUNSET) {
        for (int i = 0; i < 5; i++) {
            const float y = 292 + i * 5.0f, width = 20 + (float)((i * 37) % 50) + 10 * (float)sin(now * 1.3 + i);
            add_rect(r, 330 - width / 2 + (float)sin(now + i) * 4, y, width, 3, 0xFFD68C, .34f - i * .018f);
        }
    } else if (w->scene == SCENE_NIGHT) {
        for (int i = 0; i < 46; i++) {
            const int x = (i * 97) % SCREEN_PX, y = (i * 53) % 270;
            const float a = .35f + .6f * fabsf((float)sin(now * .8 + i * 1.7));
            const float z = i % 7 ? 2.0f : 4.0f;
            add_rect(r, x + w->tilt_x * 8 * (float)(i % 3), (float)y, z, z, 0xE6ECFF, steps(a));
        }
        const float u = (float)(fmod(now, 7.0) / .8);
        if (u < 1) add_line(r, 90 + u * 180, 60 + u * 70, 60 + u * 180, 48 + u * 70, 0xFFFFFF, .8f);
    } else if (w->scene == SCENE_RAIN) {
        for (int i = 0; i < 40; i++) {
            const float y = (float)fmod(i * 71 + now * 620, 440.0) - 20;
            const float x = (float)((i * 83) % SCREEN_PX) - y * .12f * (1 + w->tilt_x);
            if (y < 372) add_line(r, x, y, x - 3, y + 20, 0xBEE6F0, .5f);
        }
        for (int i = 0; i < 7; i++) {
            const float u = (float)fmod(now * 1.1 + i * .37, 1.0);
            add_ellipse(r, OP_RING, (float)((i * 131 + 60) % 400 + 30), (float)(366 + (i * 29) % 70),
                        u * 26, u * 7, 0xBEE6F0, steps((1 - u) * .6f) * .5f);
        }
    }
}

/* a, b: where it stands. c, d: width and height in half pixels. e: turn in 1/128 radian. */
static void add_brick(render_t *r, float fx, float fy, float px, float q, float lean_f, float rot,
                      brick_face_t face, int color, int dx, int dy)
{
    const float x = floorf(fx + .5f), y = floorf(fy + .5f);
    /* size and lean are kept to half a pixel so a resting Brick is not resent for nothing */
    const float size = 32.0f * px;
    const float width = floorf(size * (1 + q * .8f) * 2 + .5f) / 2;
    const float height = floorf(size * (1 - q) * 2 + .5f) / 2;
    const float lean = floorf(lean_f * 384 + .5f) / 384;

    render_op_t op = op_new(OP_BRICK, 0, 1);
    op.a = (int16_t)x;
    op.b = (int16_t)y;
    op.c = (int16_t)(width * 2);
    op.d = (int16_t)(height * 2);
    op.e = (int16_t)floorf(rot * 128 + .5f);
    op.rgb = (uint16_t)(int16_t)(lean * 384);
    op.face = (uint8_t)face;
    op.color = (uint8_t)color;
    op.dx = (int8_t)dx;
    op.dy = (int8_t)dy;

    const float spread = fabsf(lean) * height;
    float left = x - width / 2 - spread, right = x + width / 2 + spread;
    float top = y - height * 31 / 32, bottom = y + height / 32;
    if (op.e) {
        /* turned: a circle round the pivot that holds every corner */
        const float py = y - height * 11 / 32;
        const float reach = hypotf(width / 2 + spread, fmaxf(py - top, bottom - py));
        left = x - reach;
        right = x + reach;
        top = py - reach;
        bottom = py + reach;
    }
    add(r, op, left, top, right, bottom);
}

/* words or a digit, centred on x, with the middle of the line at y */
static void add_text(render_t *r, brick_text_t id, int left, int y)
{
    const brick_glyph_t *g = &BRICK_TEXT[id];
    render_op_t op = op_new(OP_TEXT, 0xFFFFFF, 1);
    op.a = (int16_t)(left + g->ox);
    op.b = (int16_t)(y + g->oy);
    op.face = (uint8_t)id;
    add(r, op, op.a, op.b, (float)(op.a + g->w - 1), (float)(op.b + g->h - 1));
}

static void add_words(render_t *r, brick_text_t id, int cx, int y)
{
    add_text(r, id, cx - BRICK_TEXT[id].adv / 2, y);
}

static void add_home(render_t *r, const world_t *w)
{
    add_scene_motion(r, w);
    add_ellipse(r, OP_ELLIPSE, w->pose.x, w->pose.y + 3, 74, 9, 0x000000, .35f);
    add_brick(r, w->pose.x, w->pose.y, BRICK_PX, w->pose.q, w->pose.lean, 0,
              w->pose.face, w->color, w->pose.dx, w->pose.dy);
    if (w->dizzy > 0) {
        for (int i = 0; i < 5; i++) {
            const float a = (float)fmod(w->now * 5, (double)TAU_F) + i * TAU_F / 5;
            add_ellipse(r, OP_ELLIPSE, w->pose.x + cosf(a) * 82, w->pose.y - 158 + sinf(a) * 16, 7, 7,
                        i % 2 ? 0xFFDA6B : 0xFFFFFF, 1);
        }
    }
}

static void add_apps(render_t *r, const world_t *w)
{
    for (int i = 0; i < APP_COUNT; i++) {
        float x, y;
        world_app_spot(i, &x, &y);
        float t = (float)((w->now - w->ring_at - i * .035) / .35);
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        const float u = 1 - (1 - t) * (1 - t) * (1 - t);
        if (u <= 0) continue;
        const float s = (w->sel == i ? 1.2f : 1.0f) * u;
        const float cx = SCREEN_C + (x - SCREEN_C) * u, cy = SCREEN_C + (y - SCREEN_C) * u;
        add_ellipse(r, OP_ELLIPSE, cx, cy, 37 * s, 37 * s, 0x5BC2EF, 1);
        add_brick(r, cx, cy + 20 * s, 1.35f * s, 0, 0, 0, FACE_OPEN, w->color, 0, 0);
    }
    add_ellipse(r, OP_ELLIPSE, SCREEN_C, SCREEN_C, 96, 96, w->sel == SEL_HOME ? 0x2A2A30 : 0x17171B, 1);
    if (w->sel >= 0) add_words(r, TEXT_FLAPPY_BRICK, SCREEN_C, SCREEN_C);
    else add_brick(r, SCREEN_C, SCREEN_C + 22, 3, 0, 0, 0, FACE_HAPPY, w->color, 0, 0);
}

static void add_flappy(render_t *r, const world_t *w)
{
    const flappy_t *f = &w->game;
    for (int i = 0; i < 3; i++) {
        double x = fmod(i * 210 - w->now * 18, 640.0);
        if (x < 0) x += 640;
        render_op_t op = op_new(OP_CLOUD, 0xFFFFFF, .75f);
        op.a = (int16_t)(floor((x - 80) / 2) * 2);     /* drifts two pixels at a time */
        op.b = (int16_t)(120 + i * 70);
        add(r, op, (float)(op.a - 27), (float)(op.b - 43), (float)(op.a + 87), (float)(op.b + 27));
    }
    for (int i = 0; i < WALLS; i++) {
        const int x = (int)floorf(f->wall[i].x + .5f), gap = (int)f->wall[i].gap;
        for (int half = 0; half < 2; half++) {
            render_op_t op = op_new(OP_WALL, 0, 1);
            op.a = (int16_t)x;
            op.b = (int16_t)(half ? gap + 86 : 0);
            op.c = (int16_t)(half ? SCREEN_PX : gap - 86);
            add(r, op, (float)(x - 37), (float)op.b, (float)(x + 32), (float)(op.c - 1));
        }
    }
    const float rot = fminf(.5f, fmaxf(-.35f, f->v / 1400));
    add_brick(r, FLAPPY_X, f->y + 24, 2.3f, 0, 0, rot,
              f->dead ? FACE_DIZZY : f->v < 0 ? FACE_HAPPY : FACE_OPEN, w->color, 2, 0);

    char digits[12];
    int n = 0, value = f->score, width = 0;
    do {
        digits[n++] = (char)(value % 10);
        value /= 10;
    } while (value && n < (int)sizeof digits);
    for (int i = 0; i < n; i++) width += BRICK_TEXT[TEXT_DIGIT_0 + digits[i]].adv;
    for (int i = n - 1, left = SCREEN_C - width / 2; i >= 0; i--) {
        add_text(r, (brick_text_t)(TEXT_DIGIT_0 + digits[i]), left, 76);
        left += BRICK_TEXT[TEXT_DIGIT_0 + digits[i]].adv;
    }

    if (!f->run || f->dead) {
        render_op_t op = op_new(OP_PILL, 0x000000, 1);
        add(r, op, SCREEN_C - 110, 392 - 29, SCREEN_C + 110, 392 + 29);
        add_words(r, f->dead ? TEXT_TRY_AGAIN : TEXT_TAP_TO_FLY, SCREEN_C, 393);
    }
}

static const uint32_t BIT_COLORS[6] = { 0xFC86AE, 0x7AEBCC, 0x80CDFF, 0xBC9AFA, 0xFFDA6B, 0xC9D2FF };

static void build(render_t *r, const world_t *w)
{
    r->nops[r->cur] = 0;
    if (w->view == VIEW_HOME) add_home(r, w);
    else if (w->view == VIEW_APPS) add_apps(r, w);
    else add_flappy(r, w);

    for (int i = 0; i < w->nbits; i++) {
        const brick_bit_t *p = &w->bits[i];
        add_rect(r, p->x, p->y, p->size, p->size, BIT_COLORS[p->color], fminf(1, p->life * 3));
    }

    /* a new screen opens as a growing circle: a, b centre, c radius */
    const float u = (float)((w->now - w->wipe_at) / .3);
    if (u < 1) {
        const float e = u < 0 ? 0 : 1 - (1 - u) * (1 - u) * (1 - u);
        render_op_t op = op_new(OP_WIPE, 0, 1);
        op.a = (int16_t)w->wipe_x;
        op.b = (int16_t)w->wipe_y;
        op.c = (int16_t)(20 + e * SCREEN_PX);
        add(r, op, 0, 0, SCREEN_PX - 1, SCREEN_PX - 1);
    }
}

/* ---------------------------------------------------------------- drawing */

static void draw_rect(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float x0 = op->a / 4.0f, y0 = op->b / 4.0f, x1 = x0 + op->c / 4.0f, y1 = y0 + op->d / 4.0f;
    for (int y = c.y0; y <= c.y1; y++) {
        const float cy = clamp01(fminf(y1, y + 1.0f) - fmaxf(y0, (float)y));
        if (cy <= 0) continue;
        for (int x = c.x0; x <= c.x1; x++) {
            const float cx = clamp01(fminf(x1, x + 1.0f) - fmaxf(x0, (float)x));
            if (cx > 0) blend(&fb[y * SCREEN_PX + x], op->rgb, (int)(op->alpha * cx * cy));
        }
    }
}

static void draw_line(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float x0 = op->a / 4.0f, y0 = op->b / 4.0f, dx = op->c / 4.0f - x0, dy = op->d / 4.0f - y0;
    const float len2 = dx * dx + dy * dy, inv = len2 > 0 ? 1 / len2 : 0;
    for (int y = c.y0; y <= c.y1; y++) {
        for (int x = c.x0; x <= c.x1; x++) {
            const float px = x + .5f - x0, py = y + .5f - y0;
            const float t = clamp01((px * dx + py * dy) * inv);
            const float ex = px - t * dx, ey = py - t * dy, d2 = ex * ex + ey * ey;
            if (d2 >= 2.25f) continue;          /* further than 1.5 px: untouched */
            const float cover = clamp01(1.5f - sqrtf(d2));
            blend(&fb[y * SCREEN_PX + x], op->rgb, (int)(op->alpha * cover));
        }
    }
}

/* filled ellipse, or its 2 px outline */
static void draw_ellipse(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float cx = op->a / 4.0f, cy = op->b / 4.0f, rx = op->c / 4.0f, ry = op->d / 4.0f;
    if (rx < .5f || ry < .5f) return;
    const float irx = 1 / rx, iry = 1 / ry;
    const bool ring = op->type == OP_RING;
    for (int y = c.y0; y <= c.y1; y++) {
        for (int x = c.x0; x <= c.x1; x++) {
            const float px = x + .5f - cx, py = y + .5f - cy;
            const float nx = px * irx, ny = py * iry;
            const float k = sqrtf(nx * nx + ny * ny);
            const float gx = nx * irx, gy = ny * iry, g = sqrtf(gx * gx + gy * gy);
            /* distance to the edge in pixels, negative inside */
            const float d = g > 1e-6f ? (k - 1) * k / g : -fminf(rx, ry);
            const float cover = clamp01(ring ? 1.5f - fabsf(d) : .5f - d);
            if (cover > 0) blend(&fb[y * SCREEN_PX + x], op->rgb, (int)(op->alpha * cover));
        }
    }
}

/* The Brick's 32x32 pixels with its eyes, as numbers into a short list of colours. */
enum { CLEAR, SHADE_A, SHADE_B, SHADE_C, SHADE_D, SHADE_E, EYE_SHINE, SHADES };

static void compose(uint8_t cell[32][32], uint16_t shade[SHADES], const render_op_t *op)
{
    const uint32_t *pal = BRICK_PAL[op->color];
    shade[CLEAR] = 0;
    for (int i = 0; i < 5; i++) shade[SHADE_A + i] = rgb565(pal[i]);
    shade[EYE_SHINE] = 0xFFFF;
    for (int j = 0; j < 32; j++)
        for (int i = 0; i < 32; i++) {
            const char m = BRICK_MAP[j][i];
            cell[j][i] = m == '.' ? CLEAR : (uint8_t)(SHADE_A + (m - 'a'));
        }

    const brick_eye_t *e = &BRICK_EYE[op->face];
    for (int s = 0; s < 2; s++) {
        const int ex = (s ? 20 : 11) - e->w / 2 + op->dx;
        int ey = 24 - (e->h + 1) / 2 + op->dy;
        if (ey < 19) ey = 19;
        if (ey > 27 - e->h) ey = 27 - e->h;
        const bool flip = s && (op->face == FACE_SQUEEZE || op->face == FACE_FOCUS);
        for (int j = 0; j < e->h; j++)
            for (int i = 0; i < e->w; i++) {
                const char m = e->rows[j][flip ? e->w - 1 - i : i];
                if (m == '.' || ex + i < 0 || ex + i > 31) continue;
                cell[ey + j][ex + i] = m == 'o' ? EYE_SHINE : SHADE_A;
            }
    }
}

static void draw_brick(uint16_t *fb, const render_op_t *op, rect_t c)
{
    uint8_t cell[32][32];
    uint16_t shade[SHADES];
    compose(cell, shade, op);

    const float x = op->a, y = op->b, width = op->c / 2.0f, height = op->d / 2.0f;
    const float lean = (int16_t)op->rgb / 384.0f;
    const float iu = 32 / width, iv = 32 / height;

    if (op->e) {
        /* turned about a point 11 Brick pixels above where it stands */
        const float a = op->e / 128.0f, co = cosf(a), si = sinf(a), py = y - height * 11 / 32;
        for (int sy = c.y0; sy <= c.y1; sy++) {
            const float ry = sy + .5f - py;
            for (int sx = c.x0; sx <= c.x1; sx++) {
                const float rx = sx + .5f - x;
                const float ly = -rx * si + ry * co + (py - y);
                const float u = (rx * co + ry * si + width / 2) * iu, v = (ly + height * 31 / 32) * iv;
                if (u < 0 || u >= 32 || v < 0 || v >= 32) continue;
                const uint8_t col = cell[(int)v][(int)u];
                if (col != CLEAR) fb[sy * SCREEN_PX + sx] = shade[col];
            }
        }
        return;
    }

    for (int sy = c.y0; sy <= c.y1; sy++) {
        const float ly = sy + .5f - y;
        const int v = (int)floorf((ly + height * 31 / 32) * iv);
        if (v < 0 || v > 31) continue;
        const float u0 = (c.x0 + .5f - x + lean * ly + width / 2) * iu;
        uint16_t *row = &fb[sy * SCREEN_PX];
        for (int sx = c.x0; sx <= c.x1; sx++) {
            const float u = u0 + (sx - c.x0) * iu;
            if (u < 0 || u >= 32) continue;
            const uint8_t col = cell[v][(int)u];
            if (col != CLEAR) row[sx] = shade[col];
        }
    }
}

static bool meet(rect_t a, rect_t b, rect_t *out)
{
    out->x0 = a.x0 > b.x0 ? a.x0 : b.x0;
    out->y0 = a.y0 > b.y0 ? a.y0 : b.y0;
    out->x1 = a.x1 < b.x1 ? a.x1 : b.x1;
    out->y1 = a.y1 < b.y1 ? a.y1 : b.y1;
    return out->x0 <= out->x1 && out->y0 <= out->y1;
}

static void fill(uint16_t *fb, rect_t c, int x0, int y0, int x1, int y1, uint16_t color)
{
    if (x0 < c.x0) x0 = c.x0;
    if (y0 < c.y0) y0 = c.y0;
    if (x1 > c.x1 + 1) x1 = c.x1 + 1;
    if (y1 > c.y1 + 1) y1 = c.y1 + 1;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) fb[y * SCREEN_PX + x] = color;
}

/* one brick wall, a: middle, b: top, c: bottom (not included). Courses of 20 px, every other one set back. */
static void draw_wall(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const uint16_t shade[2] = { rgb565(0xC9472F), rgb565(0xDF5A3E) };
    for (int y = op->b, row = 0; y < op->c; y += 20, row++) {
        const int h = op->c - y < 18 ? op->c - y : 18, left = op->a - 32 - (row % 2 ? 5 : 0);
        fill(fb, c, left, y, left + 32, y + h, shade[row % 2]);
        fill(fb, c, left + 33, y, left + 64, y + h, shade[(row + 1) % 2]);
    }
}

/* three see-through puffs laid over each other, so they are thicker where they overlap */
static void draw_cloud(uint16_t *fb, const render_op_t *op, rect_t c)
{
    static const int8_t puff[3][3] = { { 0, 0, 26 }, { 30, -10, 32 }, { 62, 0, 24 } };
    for (int y = c.y0; y <= c.y1; y++)
        for (int x = c.x0; x <= c.x1; x++)
            for (int i = 0; i < 3; i++) {
                const float dx = x + .5f - (op->a + puff[i][0]), dy = y + .5f - (op->b + puff[i][1]);
                const float out = puff[i][2] + .5f, d2 = dx * dx + dy * dy;
                if (d2 >= out * out) continue;
                const float cover = d2 <= (out - 1) * (out - 1) ? 1 : out - sqrtf(d2);
                blend(&fb[y * SCREEN_PX + x], op->rgb, (int)(op->alpha * cover));
            }
}

/* the black "Tap to fly" pill: 220 by 58, centred at 233, 392 */
static void draw_pill(uint16_t *fb, const render_op_t *op, rect_t c)
{
    for (int y = c.y0; y <= c.y1; y++)
        for (int x = c.x0; x <= c.x1; x++) {
            const float px = x + .5f - SCREEN_C, ex = fmaxf(0, fabsf(px) - (110 - 29)), ey = y + .5f - 392;
            const float cover = clamp01(29.5f - sqrtf(ex * ex + ey * ey));
            if (cover > 0) blend(&fb[y * SCREEN_PX + x], op->rgb, (int)(op->alpha * cover));
        }
}

static void draw_text(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const brick_glyph_t *g = &BRICK_TEXT[op->face];
    for (int y = c.y0; y <= c.y1; y++)
        for (int x = c.x0; x <= c.x1; x++) {
            const int i = x - op->a, j = y - op->b;
            if (i >= 0 && j >= 0 && i < g->w && j < g->h) blend(&fb[y * SCREEN_PX + x], op->rgb, g->a[j * g->w + i]);
        }
}

/* everything outside the circle is black */
static void draw_wipe(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float rad = op->c;
    for (int y = c.y0; y <= c.y1; y++) {
        const float dy = y + .5f - op->b, d2 = rad * rad - dy * dy;
        const float half = d2 > 0 ? sqrtf(d2) : 0;
        const int from = (int)floorf(op->a - half + .5f), to = (int)floorf(op->a + half + .5f);
        fill(fb, c, c.x0, y, from, y + 1, 0);
        fill(fb, c, to, y, c.x1 + 1, y + 1, 0);
    }
}

/* Puts the bare scene back in one rectangle and draws everything that reaches into it. */
static void repaint(render_t *r, rect_t area)
{
    for (int y = area.y0; y <= area.y1; y++)
        memcpy(&r->fb[y * SCREEN_PX + area.x0], &r->bg[y * SCREEN_PX + area.x0],
               (size_t)(area.x1 - area.x0 + 1) * sizeof(uint16_t));

    for (int i = 0; i < r->nops[r->cur]; i++) {
        const render_op_t *op = &r->ops[r->cur][i];
        rect_t c;
        if (!meet(op->box, area, &c)) continue;
        switch (op->type) {
        case OP_RECT: draw_rect(r->fb, op, c); break;
        case OP_LINE: draw_line(r->fb, op, c); break;
        case OP_BRICK: draw_brick(r->fb, op, c); break;
        case OP_WALL: draw_wall(r->fb, op, c); break;
        case OP_CLOUD: draw_cloud(r->fb, op, c); break;
        case OP_PILL: draw_pill(r->fb, op, c); break;
        case OP_TEXT: draw_text(r->fb, op, c); break;
        case OP_WIPE: draw_wipe(r->fb, op, c); break;
        default: draw_ellipse(r->fb, op, c); break;
        }
    }
}

/* ---------------------------------------------------------------- what changed */

#define TILE 16
#define TILES ((SCREEN_PX + TILE - 1) / TILE)    /* 30 */

static void mark(uint32_t *tiles, rect_t b)
{
    for (int ty = b.y0 / TILE; ty <= b.y1 / TILE; ty++)
        for (int tx = b.x0 / TILE; tx <= b.x1 / TILE; tx++) tiles[ty] |= 1u << tx;
}

static int area_of(rect_t a) { return (a.x1 - a.x0 + 1) * (a.y1 - a.y0 + 1); }

static rect_t both(rect_t a, rect_t b)
{
    return (rect_t){ a.x0 < b.x0 ? a.x0 : b.x0, a.y0 < b.y0 ? a.y0 : b.y0,
                     a.x1 > b.x1 ? a.x1 : b.x1, a.y1 > b.y1 ? a.y1 : b.y1 };
}

/* Keeps the list at MAX_RECTS: past that, a new rectangle joins whichever one it swells least. */
static void take(render_t *r, rect_t add_rc)
{
    if (r->nrects < MAX_RECTS) {
        r->rects[r->nrects++] = add_rc;
        return;
    }
    int best = 0, least = 1 << 30;
    for (int i = 0; i < r->nrects; i++) {
        const int grow = area_of(both(r->rects[i], add_rc)) - area_of(r->rects[i]);
        if (grow < least) {
            least = grow;
            best = i;
        }
    }
    r->rects[best] = both(r->rects[best], add_rc);
}

/* Turns marked tiles into rectangles: runs along each row of tiles, stacked where they match. */
static void rects_from(const uint32_t *tiles, render_t *r)
{
    rect_t open[TILES];     /* runs that may still grow downwards */
    int nopen = 0;
    r->nrects = 0;
    for (int ty = 0; ty <= TILES; ty++) {
        const uint32_t bits = ty < TILES ? tiles[ty] : 0;
        rect_t next[TILES];
        int nnext = 0;
        for (int tx = 0; tx < TILES;) {
            if (!(bits >> tx & 1)) {
                tx++;
                continue;
            }
            int end = tx;
            while (end + 1 < TILES && (bits >> (end + 1) & 1)) end++;
            const int x1 = (end + 1) * TILE - 1, y1 = (ty + 1) * TILE - 1;
            rect_t run = { (int16_t)(tx * TILE), (int16_t)(ty * TILE),
                           (int16_t)(x1 < SCREEN_PX ? x1 : SCREEN_PX - 1),
                           (int16_t)(y1 < SCREEN_PX ? y1 : SCREEN_PX - 1) };
            for (int i = 0; i < nopen; i++)
                if (open[i].x0 == run.x0 && open[i].x1 == run.x1) {
                    run.y0 = open[i].y0;
                    open[i] = open[--nopen];
                    break;
                }
            next[nnext++] = run;
            tx = end + 1;
        }
        for (int i = 0; i < nopen; i++) take(r, open[i]);      /* these ended on the row above */
        memcpy(open, next, (size_t)nnext * sizeof(rect_t));
        nopen = nnext;
    }
}

void render_init(render_t *r, uint16_t *fb, uint16_t *bg, void (*load_scene)(scene_t, uint16_t *))
{
    memset(r, 0, sizeof *r);
    r->fb = fb;
    r->bg = bg;
    r->load_scene = load_scene;
    r->bg_key = -1;
}

void render_reset(render_t *r) { r->bg_key = -1; }

/* The game's sky, dithered so the gradient does not band. */
static void load_sky(uint16_t *dst)
{
    static const uint8_t bayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
    for (int y = 0; y < SCREEN_PX; y++) {
        const float u = (y + .5f) / SCREEN_PX;
        const float red = 0x58 + (0xD3 - 0x58) * u, green = 0xBF + (0xF2 - 0xBF) * u, blue = 0xF0 + (0xFF - 0xF0) * u;
        uint16_t four[4];
        for (int x = 0; x < 4; x++) {
            const float t = (bayer[y & 3][x] + .5f) / 16;
            const int cr = (int)(red * 31 / 255 + t), cg = (int)(green * 63 / 255 + t), cb = (int)(blue * 31 / 255 + t);
            four[x] = (uint16_t)((cr > 31 ? 31 : cr) << 11 | (cg > 63 ? 63 : cg) << 5 | (cb > 31 ? 31 : cb));
        }
        for (int x = 0; x < SCREEN_PX; x++) dst[y * SCREEN_PX + x] = four[x & 3];
    }
}

void render_frame(render_t *r, const world_t *w)
{
    const int prev = r->cur;
    r->cur = 1 - r->cur;
    build(r, w);

    const int key = w->view == VIEW_HOME ? (int)w->scene : w->view == VIEW_APPS ? (int)SCENE_BLACK : KEY_SKY;
    if (r->bg_key != key) {
        r->bg_key = key;
        if (key == KEY_SKY) load_sky(r->bg);
        else r->load_scene((scene_t)key, r->bg);
        r->rects[0] = (rect_t){ 0, 0, SCREEN_PX - 1, SCREEN_PX - 1 };
        r->nrects = 1;
        repaint(r, r->rects[0]);
        return;
    }

    /* anything that is new, gone or different dirties where it is or was */
    uint32_t tiles[TILES] = { 0 };
    bool kept[MAX_OPS] = { false };
    for (int i = 0; i < r->nops[r->cur]; i++) {
        const render_op_t *op = &r->ops[r->cur][i];
        int j = 0;
        while (j < r->nops[prev] && (kept[j] || memcmp(op, &r->ops[prev][j], sizeof *op))) j++;
        if (j < r->nops[prev]) kept[j] = true;
        else mark(tiles, op->box);
    }
    for (int j = 0; j < r->nops[prev]; j++)
        if (!kept[j]) mark(tiles, r->ops[prev][j].box);

    rects_from(tiles, r);
    for (int i = 0; i < r->nrects; i++) repaint(r, r->rects[i]);
}
