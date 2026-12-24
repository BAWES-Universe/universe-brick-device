/*
 * The stickers and rings of the reactions. A sticker is one item in the list: a small grid of
 * pixels stamped at a size and an angle, in whole steps, with no smoothing.
 */
#include <math.h>

#include "render_int.h"
#include "stickers.h"

#define TURNS STICK_TURNS

static float ease_out(float u) { return 1 - (1 - u) * (1 - u) * (1 - u); }

static void sticker(render_t *r, int kind, int ink, float x, float y, float cell, float rot)
{
    const sticker_t *k = &STICKER[kind];
    const int c = (int)(cell * 8 + .5f);        /* the size of a pixel in eighths */
    if (c < 4) return;
    const int turn = (ifloor(rot * (TURNS / TAU_F) + .5f) % TURNS + TURNS) % TURNS;
    render_op_t op = render_op_new(OP_STICKER, 0, 1);
    op.a = (int16_t)floorf(x + .5f);
    op.b = (int16_t)floorf(y + .5f);
    op.c = (int16_t)c;
    op.d = (int16_t)turn;
    op.e = (int16_t)kind;
    op.face = (uint8_t)ink;
    const float w = k->w * c / 8.0f / 2, h = k->h * c / 8.0f / 2;
    float hw = w, hh = h;
    if (turn) {
        const float a = turn * (TAU_F / TURNS), co = fabsf(cosf(a)), si = fabsf(sinf(a));
        hw = w * co + h * si;
        hh = w * si + h * co;
    }
    render_add(r, op, op.a - hw, op.b - hh, op.a + hw, op.b + hh);
}

/* five big stars going round its head while it is dizzy: the far ones behind it */
static void dizzy_stars(render_t *r, const world_t *w, bool front)
{
    if (w->dizzy <= 0 || w->view != VIEW_HOME) return;
    const float k = fminf(1, w->dizzy * 3), now = (float)fmod(w->now, 3600.0);
    for (int i = 0; i < 5; i++) {
        const float a = now * 4.6f + i * TAU_F / 5, d = sinf(a);
        if ((d > 0) != front) continue;
        sticker(r, STICK_STAR, i % 2 ? INK_GOLD : i ? INK_MINT : INK_PINK, w->b.x + cosf(a) * 108, w->b.y - 140 + d * 30,
                (3.5f + d * 1.1f) * k, .25f * sinf(now * 7 + i));
    }
}

void fun_build(render_t *r, const world_t *w, bool front)
{
    if (!front) dizzy_stars(r, w, false);
    const fun_t *n = &w->fun;
    if (front)
        for (int i = 0; i < n->nripple; i++) {
            const ripple_t *p = &n->ripple[i];
            if (p->t < 0) continue;
            const float u = p->t / p->life;
            const float radius = 20 + p->reach * ease_out(u), width = fmaxf(1, p->width * (1 - u));
            render_op_t op = render_op_new(OP_RIPPLE, p->color, 1);
            op.a = (int16_t)floorf(p->x + .5f);
            op.b = (int16_t)floorf(p->y + .5f);
            op.c = (int16_t)(radius + .5f);
            op.d = (int16_t)q4(width);
            const float out = radius + width / 2 + 1;
            render_add(r, op, op.a - out, op.b - out, op.a + out, op.b + out);
        }
    for (int i = 0; i < n->nfx; i++) {
        const sticker_fx_t *f = &n->fx[i];
        if ((f->back != 0) != !front || f->t < 0 || f->t >= f->life) continue;
        const float u = f->t, left = f->life - f->t;
        /* pops in a little too big, settles, and shrinks away */
        /* the huge heart only grows, holds still and shrinks */
        const float over = f->kind == STICK_BIGHEART ? 1 : 1.28f;
        const float s = (u < .16f ? over * ease_out(u / .16f) : 1 + (over - 1) * fmaxf(0, 1 - (u - .16f) / .1f))
                        * clamp01(left / .16f) * (f->kind == STICK_Z ? 1 + .55f * u : 1);     /* a Z swells as it rises */
        const float x = f->x + (f->sway ? sinf(u * 4 + f->x * .01f) * f->sway : 0);
        const float rot = f->aim ? atan2f(f->vy, f->vx) - TAU_F / 4 : f->rot;
        sticker(r, f->kind, f->ink, x, f->y, f->z * s, rot);
    }
    if (front) dizzy_stars(r, w, true);
}

void fun_paint_sticker(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const sticker_t *k = &STICKER[op->e];
    const uint16_t ink[3] = { rgb565(STICK_INK[op->face][0]), rgb565(STICK_INK[op->face][1]), rgb565(STICK_INK[op->face][2]) };
    const float cell = op->c / 8.0f, a = op->d * (TAU_F / TURNS), co = op->d ? cosf(a) : 1, si = op->d ? sinf(a) : 0;
    /* 16.16, counted from the item's own left edge so that a partly redrawn one rounds the same way */
    const int du = (int)(co / cell * 65536), dv = (int)(-si / cell * 65536);
    const int wide = k->w << 16, high = k->h << 16;
    const float rx = op->box.x0 + .5f - op->a;
    for (int y = c.y0; y <= c.y1; y++) {
        const float ry = y + .5f - op->b;
        int u = ifloor(((rx * co + ry * si) / cell + k->w / 2.0f) * 65536) + (c.x0 - op->box.x0) * du;
        int v = ifloor(((-rx * si + ry * co) / cell + k->h / 2.0f) * 65536) + (c.x0 - op->box.x0) * dv;
        uint16_t *row = &fb[y * SCREEN_PX];
        if (!dv && du > 0) {            /* upright: whole runs of one colour */
            if ((unsigned)v >= (unsigned)high) continue;
            const char *cells = k->rows[v >> 16];
            for (int i = 0, n; i < k->w; i = n) {
                for (n = i + 1; n < k->w && cells[n] == cells[i]; n++) {}
                if (cells[i] == '.') continue;
                int from, to;
                steps_within(u, du, i << 16, n << 16, c.x1 - c.x0 + 1, &from, &to);
                fill_run(&row[c.x0 + from], to - from, ink[cells[i] == '#' ? 0 : cells[i] == 'o' ? 1 : 2]);
            }
            continue;
        }
        /* turned: only the stretch of the row that lies on the sticker */
        int from = c.x0, to = c.x1;
        inside(u, du, (unsigned)wide, c.x0, &from, &to);
        inside(v, dv, (unsigned)high, c.x0, &from, &to);
        u += (from - c.x0) * du;
        v += (from - c.x0) * dv;
        /* the stretch above may be a pixel generous at either end */
        while (from <= to && ((unsigned)u >= (unsigned)wide || (unsigned)v >= (unsigned)high)) from++, u += du, v += dv;
        while (to >= from && ((unsigned)(u + (to - from) * du) >= (unsigned)wide
                              || (unsigned)(v + (to - from) * dv) >= (unsigned)high))
            to--;
        /* a cell at a time */
        for (int x = from; x <= to;) {
            int n = to - x + 1, s = cell_steps(u, du, n);
            if (s < n) n = s;
            s = cell_steps(v, dv, n);
            if (s < n) n = s;
            const char m = k->rows[v >> 16][u >> 16];
            if (m != '.') fill_run(&row[x], n, ink[m == '#' ? 0 : m == 'o' ? 1 : 2]);
            x += n;
            u += n * du;
            v += n * dv;
        }
    }
}

void fun_paint_ripple(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float radius = op->c, half = op->d / 8.0f, out = radius + half + .5f, in = radius - half - .5f;
    /* between these squared distances a pixel is wholly in the ring: nothing to work out */
    const float full_in = radius - half + .5f, full_out = radius + half - .5f;
    const float near2 = full_in > 0 ? full_in * full_in : 0, far2 = full_out > 0 ? full_out * full_out : -1;
    for (int y = c.y0; y <= c.y1; y++) {
        const float dy = y + .5f - op->b, o2 = out * out - dy * dy;
        if (o2 <= 0) continue;
        const float xo = sqrtf(o2), xi = in > fabsf(dy) ? sqrtf(in * in - dy * dy) : 0;
        for (int side = 0; side < (xi > 0 ? 2 : 1); side++) {
            const float from = xi > 0 ? (side ? xi : -xo) : -xo, to = xi > 0 ? (side ? xo : -xi) : xo;
            int x0 = ifloor(op->a + from), x1 = iceil(op->a + to);
            if (x0 < c.x0) x0 = c.x0;
            if (x1 > c.x1) x1 = c.x1;
            for (int x = x0; x <= x1; x++) {
                const float dx = x + .5f - op->a, d2 = dx * dx + dy * dy;
                if (d2 >= near2 && d2 <= far2) {
                    blend(&fb[y * SCREEN_PX + x], op->rgb, op->alpha);
                    continue;
                }
                const float cover = clamp01(half + .5f - fabsf(d2 * one_over_root(d2) - radius));
                if (cover > 0) blend(&fb[y * SCREEN_PX + x], op->rgb, (int)(op->alpha * cover));
            }
        }
    }
}
