/*
 * The music marks round the rim. The whole ring is one item in the drawing list: the lengths sit
 * beside the list, only bars that changed dirty the screen, and a bar is painted row by row with
 * a square root only in its two round ends.
 */
#include <math.h>
#include <string.h>

#include "render_int.h"

/* which way each bar points, out from the middle: worked out once for each number of bars */
typedef struct { float c[BARS_MAX], s[BARS_MAX], over_c[BARS_MAX], over_s[BARS_MAX]; int n; } dirs_t;

static const dirs_t *dirs_for(int n)
{
    static dirs_t big, small;
    dirs_t *d = n == BARS_MAX ? &big : &small;
    if (d->n != n) {
        /* the Music screen's bars start at twelve o'clock, the small ones at three */
        const float turn = n == BARS_MAX ? -TAU_F / 4 : 0;
        for (int i = 0; i < n; i++) {
            d->c[i] = cosf(TAU_F * i / n + turn);
            d->s[i] = sinf(TAU_F * i / n + turn);
            /* one over each, to find where a row enters and leaves a bar; 0 where the row runs along it */
            d->over_c[i] = fabsf(d->c[i]) < 1e-4f ? 0 : 1 / d->c[i];
            d->over_s[i] = fabsf(d->s[i]) < 1e-4f ? 0 : 1 / d->s[i];
        }
        d->n = n;
    }
    return d;
}

void render_add_bars(render_t *r, int count, int radius, float width, float unit, uint32_t color,
                     const uint8_t *len, const uint8_t *alpha)
{
    render_op_t op = render_op_new(OP_BARS, color, 1);
    op.a = (int16_t)count;
    op.b = (int16_t)radius;
    op.c = (int16_t)q4(unit);
    op.e = (int16_t)q4(width / 2);
    memcpy(r->bar_len[r->cur], len, (size_t)count);
    if (alpha) memcpy(r->bar_alpha[r->cur], alpha, (size_t)count);
    else memset(r->bar_alpha[r->cur], 255, (size_t)count);
    const float out = radius + width / 2 + 1;
    render_add(r, op, SCREEN_C - out, SCREEN_C - out, SCREEN_C + out, SCREEN_C + out);
}

/* keeps the px in [*from, *to] for which lo < k * px + b < hi; over is 1 / k, or 0 for no k */
static void narrow(float *from, float *to, float over, float b, float lo, float hi)
{
    if (over == 0) {
        if (b <= lo || b >= hi) *to = *from - 1;
        return;
    }
    float a = (lo - b) * over, z = (hi - b) * over;
    if (a > z) { const float t = a; a = z; z = t; }
    if (a > *from) *from = a;
    if (z < *to) *to = z;
}

#define ONE 65536       /* one px, in the fixed point the inner loop steps in */

void bars_paint(const render_t *r, uint16_t *fb, const render_op_t *op, rect_t c)
{
    const int n = op->a;
    const dirs_t *d = dirs_for(n);
    const float radius = op->b, unit = op->c / 4.0f, half = op->e / 4.0f, far = half + .5f;
    const int far_i = (int)(far * ONE);
    for (int i = 0; i < n; i++) {
        const float len = r->bar_len[r->cur][i] * unit;
        const int alpha = r->bar_alpha[r->cur][i];
        /* from its outer end, pointing in */
        const float x0 = SCREEN_C + d->c[i] * radius, y0 = SCREEN_C + d->s[i] * radius, ux = -d->c[i], uy = -d->s[i];
        const float x1 = x0 + ux * len, y1 = y0 + uy * len;
        int left = (int)((x0 < x1 ? x0 : x1) - far) - 1, right = (int)((x0 > x1 ? x0 : x1) + far) + 1;
        if (left > c.x1 || right < c.x0) continue;
        const int own = left;       /* the fixed point counts from here, whatever part is asked for */
        int top = (int)((y0 < y1 ? y0 : y1) - far) - 1, bottom = (int)((y0 > y1 ? y0 : y1) + far) + 1;
        if (top < c.y0) top = c.y0;
        if (bottom > c.y1) bottom = c.y1;
        if (top > bottom) continue;
        if (left < c.x0) left = c.x0;
        if (right > c.x1) right = c.x1;
        const int len_i = (int)(len * ONE), step_s = (int)(ux * ONE), step_e = (int)(uy * ONE);
        for (int y = top; y <= bottom; y++) {
            const float py = y + .5f - y0;
            /* along the bar s = px * ux + py * uy, across it e = px * uy - py * ux */
            float from = left + .5f - x0, to = right + .5f - x0;
            narrow(&from, &to, -d->over_s[i], -py * ux, -far, far);
            narrow(&from, &to, -d->over_c[i], py * uy, -far, len + far);
            if (from > to) continue;
            /* up to the next whole px; neither is below -1 */
            const int xa = (int)(from + x0 - .5f + 1.999f) - 1, xb = (int)(to + x0 - .5f);
            const float px = own + .5f - x0;
            int s = (int)((px * ux + py * uy) * ONE) + (xa - own) * step_s;
            int e = (int)((px * uy - py * ux) * ONE) + (xa - own) * step_e;
            uint16_t *row = &fb[y * SCREEN_PX];
            for (int x = xa; x <= xb; x++, s += step_s, e += step_e) {
                int cover;
                if ((unsigned)s <= (unsigned)len_i) {
                    cover = far_i - (e < 0 ? -e : e);
                } else {        /* a round end */
                    const float over = (s < 0 ? s : s - len_i) * (1.0f / ONE), across = e * (1.0f / ONE);
                    const float d2 = over * over + across * across;
                    if (d2 >= far * far) continue;
                    cover = far_i - (int)(sqrtf(d2) * ONE);
                }
                if (cover <= 0) continue;
                blend(&row[x], op->rgb, cover >= ONE ? alpha : (alpha * (cover >> 8)) >> 8);
            }
        }
    }
}

/* marks the tiles under bar i between s0 and s1 px in from its outer end */
static void mark_stretch(uint32_t *tiles, int tile, const dirs_t *d, int i, float radius, float half,
                         float s0, float s1)
{
    const float pad = half + 2;    /* wide enough that boxes 4 px apart leave no corner of a slant bar out */
    for (float s = s0;; s += 4) {
        if (s > s1) s = s1;
        const float x = SCREEN_C + d->c[i] * (radius - s), y = SCREEN_C + d->s[i] * (radius - s);
        int tx0 = ifloor(x - pad), tx1 = iceil(x + pad);
        int ty0 = ifloor(y - pad), ty1 = iceil(y + pad);
        if (tx0 < 0) tx0 = 0;
        if (ty0 < 0) ty0 = 0;
        if (tx1 > SCREEN_PX - 1) tx1 = SCREEN_PX - 1;
        if (ty1 > SCREEN_PX - 1) ty1 = SCREEN_PX - 1;
        for (int ty = ty0 / tile; ty <= ty1 / tile; ty++)
            for (int tx = tx0 / tile; tx <= tx1 / tile; tx++) tiles[ty] |= (uint32_t)1 << tx;
        if (s >= s1) break;
    }
}

void bars_mark(const render_op_t *op, const uint8_t *len, const uint8_t *alpha,
               const uint8_t *was_len, const uint8_t *was_alpha, int tile, uint32_t *tiles)
{
    const int n = op->a;
    const dirs_t *d = dirs_for(n);
    const float radius = op->b, unit = op->c / 4.0f, half = op->e / 4.0f, pad = half + 1;
    for (int i = 0; i < n; i++) {
        float now = len[i] * unit, from = -pad;
        if (was_len) {
            const float was = was_len[i] * unit;
            if (alpha[i] == was_alpha[i]) {
                if (now == was) continue;
                from = fminf(now, was) - pad;       /* only the end moved */
            }
            now = fmaxf(now, was);
        }
        mark_stretch(tiles, tile, d, i, radius, half, from, now + pad);
    }
}
