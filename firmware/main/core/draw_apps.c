/* What the apps look like, ported from the approved mock. Plain C. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "brick_ui.h"
#include "render_int.h"
#include "sound.h"

static const uint32_t INK[INK_COLORS] = {
    0xFFFFFF, 0xFF5C5C, 0xFFB035, 0xFFE45C, 0x69DD76, 0x4CC9FF, 0x8A7BFF, 0xFF7AC8, 0x69DD76,
};

/* seconds since start as a small number: floats lose their fine steps after a few hours */
static float wrap(double now, double period) { return (float)fmod(now, period); }

/* ---------------------------------------------------------------- shapes */

static void disc(render_t *r, float x, float y, float rad, uint32_t color, float alpha)
{
    render_add_ellipse(r, OP_ELLIPSE, x, y, rad, rad, color, alpha);
}

/*
 * Part of a ring, `width` wide, with round ends; angles as on a canvas, a0 to a1 going round.
 * A long one goes in as short pieces, so only the piece that changed is drawn again.
 */
static void arc_piece(render_t *r, float cx, float cy, float rad, float a0, float span, float width,
                      uint32_t color, float alpha, int caps)
{
    render_op_t op = render_op_new(OP_ARC, color, alpha);
    a0 = fmodf(a0, TAU_F);
    if (a0 < 0) a0 += TAU_F;
    op.a = (int16_t)q4(cx);
    op.b = (int16_t)q4(cy);
    op.c = (int16_t)q4(rad);
    op.d = (int16_t)(a0 * 1000 + .5f);
    op.e = (int16_t)(span * 1000 + .5f);
    op.dx = (int8_t)width;
    op.color = (uint8_t)caps;
    /* the box round the two ends and any of the four far points that lie between them */
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = -2; i < 4; i++) {
        float a = i == -2 ? a0 : i == -1 ? a0 + span : i * TAU_F / 4;
        if (i >= 0) {
            float past = fmodf(a - a0 + TAU_F, TAU_F);
            if (past > span) continue;
        }
        const float x = cx + cosf(a) * rad, y = cy + sinf(a) * rad;
        x0 = fminf(x0, x), x1 = fmaxf(x1, x), y0 = fminf(y0, y), y1 = fmaxf(y1, y);
    }
    const float h = width / 2 + 1;
    render_add(r, op, x0 - h, y0 - h, x1 + h, y1 + h);
}

static void arc(render_t *r, float cx, float cy, float rad, float a0, float a1, float width,
                uint32_t color, float alpha)
{
    float span = a1 - a0;
    if (span <= 0) return;
    if (span > TAU_F) span = TAU_F;
    const bool full = span > TAU_F - .001f;
    const float step = TAU_F / 16;
    const int n = (int)ceilf(span / step - .001f);
    for (int i = 0; i < n; i++) {
        const float len = fminf(step, span - i * step);
        /* round ends only at the two real ends; where pieces meet they just touch */
        const int caps = full ? 0 : (i == 0) | (i == n - 1) << 1;
        arc_piece(r, cx, cy, rad, a0 + i * step, len, width, color, alpha, caps);
    }
}

static void line(render_t *r, float x0, float y0, float x1, float y1, float width, uint32_t color, float alpha)
{
    render_op_t op = render_op_new(OP_LINE, color, alpha);
    op.a = (int16_t)q4(x0);
    op.b = (int16_t)q4(y0);
    op.c = (int16_t)q4(x1);
    op.d = (int16_t)q4(y1);
    op.e = (int16_t)q4(width / 2);
    const float h = width / 2 + 1;
    render_add(r, op, fminf(x0, x1) - h, fminf(y0, y1) - h, fmaxf(x0, x1) + h, fmaxf(y0, y1) + h);
}

/* a box with fully round ends */
static void pill(render_t *r, int cx, int cy, int width, int height, uint32_t color, float alpha)
{
    render_op_t op = render_op_new(OP_PILL, color, alpha);
    op.a = (int16_t)cx;
    op.b = (int16_t)cy;
    op.c = (int16_t)width;
    op.d = (int16_t)height;
    render_add(r, op, cx - width / 2.0f, cy - height / 2.0f, cx + width / 2.0f, cy + height / 2.0f);
}

static void triangle(render_t *r, int x0, int y0, int x1, int y1, int x2, int y2, uint32_t color)
{
    render_op_t op = render_op_new(OP_TRI, color, 1);
    op.a = (int16_t)x0;
    op.b = (int16_t)y0;
    op.c = (int16_t)x1;
    op.d = (int16_t)y1;
    op.dx = (int8_t)(x2 - x0);
    op.dy = (int8_t)(y2 - y0);
    const int left = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
    const int right = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
    const int top = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
    const int bottom = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
    render_add(r, op, (float)left, (float)top, (float)right, (float)bottom);
}

/* one of the small pictures made from the mock, `size` pixels across */
static void sprite(render_t *r, int id, float cx, float cy, float size)
{
    render_op_t op = render_op_new(OP_SPRITE, 0, 1);
    op.a = (int16_t)q4(cx);
    op.b = (int16_t)q4(cy);
    op.c = (int16_t)q4(size);
    op.face = (uint8_t)id;
    render_add(r, op, cx - size / 2, cy - size / 2, cx + size / 2, cy + size / 2);
}

/* words centred on cx with the middle of the line at cy */
static void text(render_t *r, int font, const char *s, float cx, float cy, uint32_t color)
{
    const ui_font_t *f = &UI_FONT[font];
    int width = 0;
    for (const char *p = s; *p; p++)
        if (f->map[*p & 127] != 255) width += f->glyph[f->map[*p & 127]].adv;
    int left = (int)floorf(cx - width / 2.0f + .5f);
    for (const char *p = s; *p; p++) {
        const int at = f->map[*p & 127];
        if (at == 255) continue;
        const ui_glyph_t *g = &f->glyph[at];
        if (g->w) {
            render_op_t op = render_op_new(OP_GLYPH, color, 1);
            op.a = (int16_t)(left + g->ox);
            op.b = (int16_t)((int)floorf(cy + .5f) + g->oy);
            op.face = (uint8_t)font;
            op.color = (uint8_t)at;
            render_add(r, op, op.a, op.b, (float)(op.a + g->w - 1), (float)(op.b + g->h - 1));
        }
        left += g->adv;
    }
}

/* words that may be too long for the screen, such as a song's title: cut short with dots */
static void text_within(render_t *r, int font, const char *s, float width, float cx, float cy, uint32_t color)
{
    const ui_font_t *f = &UI_FONT[font];
    const int dot = f->map['.'] == 255 ? 0 : f->glyph[f->map['.']].adv;
    char cut[64];
    size_t n = 0, fits = 0;
    int used = 0;
    for (; s[n] && n < sizeof cut - 4; n++) {
        const int at = f->map[s[n] & 127];
        used += at == 255 ? 0 : f->glyph[at].adv;
        if (used <= width - 3 * dot) fits = n + 1;
        if (used > width) break;
    }
    if (!s[n]) {
        text(r, font, s, cx, cy, color);
        return;
    }
    memcpy(cut, s, fits);
    memcpy(cut + fits, "...", 4);
    text(r, font, cut, cx, cy, color);
}

/* ---------------------------------------------------------------- round the rim */

void apps_build_status(render_t *r, const world_t *w)
{
    const focus_t *f = &w->app.focus;
    if (f->run || (f->left < f->total && f->left > 0))
        arc(r, SCREEN_C, SCREEN_C, 225, -TAU_F / 4, -TAU_F / 4 + TAU_F * f->left / f->total, 6, 0xFF7A5C, 1);
    if (!music_playing()) return;
    const float t = wrap(w->now, TAU_F);
    const uint32_t color = song_at(music_track()).color;
    for (int i = 0; i < 24; i++) {
        const float a = TAU_F * i / 24, len = 3 + music_level() * 10 * fabsf(sinf(i * 2.3f + t * 5));
        line(r, SCREEN_C + cosf(a) * 218, SCREEN_C + sinf(a) * 218,
             SCREEN_C + cosf(a) * (218 - len), SCREEN_C + sinf(a) * (218 - len), 3, color, 1);
    }
}

void apps_build_ring(render_t *r, const world_t *w)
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
        sprite(r, SPRITE_ICON_BALANCE + i, cx, cy, 90 / 1.2f * s);
        /* Flappy's Brick is drawn live, in the person's colour */
        if (VIEW_FIRST_APP + i == VIEW_FLAPPY)
            render_add_brick(r, cx, cy + 20 * s, 1.35f * s, 0, 0, 0, FACE_OPEN, w->color, 0, 0);
    }
    disc(r, SCREEN_C, SCREEN_C, 96, w->sel == SEL_HOME ? 0x2A2A30 : 0x17171B, 1);
    if (w->sel >= 0) text(r, FONT_MID, world_app_name(w->sel), SCREEN_C, SCREEN_C, 0xFFFFFF);
    else render_add_brick(r, SCREEN_C, SCREEN_C + 22, 3, 0, 0, 0, FACE_HAPPY, w->color, 0, 0);
    apps_build_status(r, w);
}

/* ---------------------------------------------------------------- balance */

static void build_balance(render_t *r, const world_t *w)
{
    const balance_t *b = &w->app.bal;
    const bool in = hypotf(b->x, b->y) < 46;
    disc(r, SCREEN_C, SCREEN_C, 46, 0x7AEBCC, in ? .3f : .08f);
    arc(r, SCREEN_C, SCREEN_C, 46, -TAU_F / 4, -TAU_F / 4 + TAU_F * fminf(1, b->hold / 3), 6, 0x7AEBCC, 1);
    for (int i = 0; i < b->ntrail; i++) {
        const float a = (BAL_TRAIL - b->ntrail + i) / 60.0f;
        if (a > 0) disc(r, SCREEN_C + b->trail[i].x, SCREEN_C + b->trail[i].y, 10 + (float)i, 0xFFDA6B, a);
    }
    sprite(r, SPRITE_BALL, SCREEN_C + b->x, SCREEN_C + b->y, 58);

    char s[16];
    snprintf(s, sizeof s, "%d\x04", (int)(b->deg + .5f));
    text(r, FONT_BIG, s, SCREEN_C, 66, 0xFFFFFF);
    const int look = (int)floorf(fminf(3, fmaxf(-3, b->x / 40)) + .5f);
    render_add_brick(r, SCREEN_C, 430, 2, in ? .05f * sinf(wrap(w->now, TAU_F) * 14) : 0, 0, 0,
                     in ? FACE_HAPPY : FACE_OPEN, w->color, look, -2);
    if (b->best > .5f) {
        text(r, FONT_SMALL, "Best", SCREEN_C - 108, 372, 0x9FD8CB);
        snprintf(s, sizeof s, "%.1f s", (double)fminf(b->best, 9999));
        text(r, FONT_SMALL, s, SCREEN_C + 108, 372, 0xFFFFFF);
    }
}

/* ---------------------------------------------------------------- calculator */

static const char *const KEY_LABEL[16] = {
    "7", "8", "9", "\x01", "4", "5", "6", "\x02", "1", "2", "3", "\x03", "C", "0", "=", "+",
};

static void calc_key(render_t *r, const world_t *w, int i, float rad)
{
    const float x = SCREEN_C - 114 + (i % 4) * 76, y = 162 + (i / 4) * 68.0f;
    const bool op = i % 4 == 3 || i == 14;
    const uint32_t face = i == 14 ? 0xFFFFFF : op ? BRICK_PAL[w->color][3] : i == 12 ? 0x54555F : 0x25262C;
    disc(r, x, y, rad, face, 1);
    text(r, FONT_KEY, KEY_LABEL[i], x, y + 2, i == 14 ? 0x000000 : 0xFFFFFF);
}

static void build_calc(render_t *r, const world_t *w)
{
    const calc_t *c = &w->app.calc;
    if (c->hot >= 0) calc_key(r, w, c->hot, 34);
    text(r, FONT_CALC, c->s, SCREEN_C, 82, 0xFFFFFF);
    static const char *const sign[] = { "", "\x01", "\x02", "\x03", "+" };
    if (c->op != CALC_NONE) text(r, FONT_MID, sign[c->op], SCREEN_C, 36, 0xFFB35C);
}

/* ---------------------------------------------------------------- focus */

static void build_focus(render_t *r, const world_t *w)
{
    const focus_t *f = &w->app.focus;
    const float u = f->left / 3600, a = -TAU_F / 4 + TAU_F * u;
    arc(r, SCREEN_C, SCREEN_C, 204, -TAU_F / 4, -TAU_F / 4 + TAU_F * fmaxf(.001f, u), 26, 0xFF6648, 1);
    disc(r, SCREEN_C + cosf(a) * 204, SCREEN_C + sinf(a) * 204, 19, 0xFFFFFF, 1);
    render_add_brick(r, SCREEN_C, 208, 3.6f, 0, 0, 0,
                     wrap(w->now, 4) > 3.88f ? FACE_BLINK : f->run ? FACE_FOCUS : FACE_REST, w->color,
                     f->run ? (int)floorf(2 * sinf(wrap(w->now, TAU_F / 2) * 2) + .5f) : 0, f->run ? 1 : 0);
    const int s = (int)ceilf(f->left);
    char t[16];
    snprintf(t, sizeof t, "%d:%02d", s / 60, s % 60);
    text(r, FONT_TIME, t, SCREEN_C, 262, 0xFFFFFF);
    text(r, FONT_SMALL, f->run ? "Tap to pause" : "Tap to start", SCREEN_C, 322, 0xFFB9A8);
}

/* ---------------------------------------------------------------- draw */

static void static_draw(render_t *r, const world_t *w)
{
    const draw_t *d = &w->app.draw;
    if (d->live) {
        render_add_ellipse(r, OP_ELLIPSE, SCREEN_C, 470, 330, 150, 0x1F4A33, 1);
        for (int i = 0; i < 14; i++) disc(r, (float)((i * 97) % SCREEN_PX), (float)((i * 61) % 240), 2, 0xFFFFFF, 1);
        return;
    }
    for (int i = 0; i < 8; i++) {
        const float a = TAU_F / 2 + .42f + i * (TAU_F / 2 - .84f) / 7;
        const float x = SCREEN_C + cosf(a) * 204, y = SCREEN_C + sinf(a) * 204;
        const bool on = d->color == i + 1;
        disc(r, x, y, on ? 22 : 15, INK[i], 1);
        if (on) arc(r, x, y, 27, 0, TAU_F, 3, 0xFFFFFF, 1);
    }
    pill(r, SCREEN_C, 404, 186, 54, BRICK_PAL[w->color][3], 1);
    text(r, FONT_MID, "Wake it up", SCREEN_C, 405, 0xFFFFFF);
    text(r, FONT_SMALL, "Clear", SCREEN_C - 140, 352, 0x9A9AA4);
}

static void build_draw(render_t *r, const world_t *w)
{
    const draw_t *d = &w->app.draw;
    if (!d->live) {
        if (d->empty_msg > 0) {
            pill(r, SCREEN_C, 233, 300, 56, 0x000000, .78f);
            text(r, FONT_SMALL, "Draw something first", SCREEN_C, 233, 0xFFFFFF);
        }
        return;
    }
    const float t = (float)(w->now - d->woke);
    const float u = wrap(t * 1.5, 1), hop = 46 * 4 * u * (1 - u), q = u < .12f ? .16f * (1 - u / .12f) : -.04f;
    const float size = fminf(1, 200.0f / (float)(d->bw > d->bh ? d->bw : d->bh));
    const float x = SCREEN_C + 70 * sinf(t * .8f) + (d->bx + d->bw / 2.0f - SCREEN_C) * fmaxf(0, 1 - t);
    const float feet = 352 - hop, sx = size * (1 + q), sy = size * (1 - q), lean = .06f * sinf(t * 6);
    render_add_ellipse(r, OP_ELLIPSE, x, 352, d->bw * size * .4f, 9, 0x000000, .35f);

    render_op_t op = render_op_new(OP_LIVE, 0, 1);
    op.a = (int16_t)q4(x);
    op.b = (int16_t)q4(feet);
    op.c = (int16_t)(sx * 1000);
    op.d = (int16_t)(sy * 1000);
    op.e = (int16_t)(lean * 1000);
    const float half = d->bw * sx / 2 + fabsf(lean) * d->bh * sy;
    render_add(r, op, x - half, feet - d->bh * sy, x + half, feet);

    const float ey = feet - d->bh * sy * .56f, ex = d->bw * sx * .15f;
    const float rad = fminf(20, fmaxf(9, d->bw * .085f)) * size;
    const bool blink = wrap(t, 3) > 2.88f;
    const float look = cosf(t * .8f) >= 0 ? 1 : -1;
    for (int s = -1; s <= 1; s += 2) {
        const float cx = x + s * ex + lean * d->bh * sy * .56f;
        render_add_ellipse(r, OP_ELLIPSE, cx, ey, rad, blink ? 2 : rad * 1.15f, 0xFFFFFF, 1);
        if (!blink) disc(r, cx + look * rad * .3f, ey + 1, rad * .55f, 0x14101C, 1);
    }
    pill(r, SCREEN_C, 410, 170, 50, 0xFFFFFF, 1);
    text(r, FONT_MID, "Draw more", SCREEN_C, 411, 0x10243A);
}

/* ---------------------------------------------------------------- pet */

static const char PET_ROWS[11][13] = {
    ".....gg.....", "......g.....", "...pppppp...", "..pppppppp..", ".pppppppppp.", ".pp.pppp.pp.",
    ".pp.pppp.pp.", ".pppppppppp.", ".ppplllppp..", "..plllllpp..", "...pp..pp...",
};

static const uint32_t NEED_COLOR[3] = { 0xFF9A5C, 0xFFDA6B, 0x80CDFF };

static void static_pet(render_t *r)
{
    render_add_ellipse(r, OP_ELLIPSE, SCREEN_C, 404, 300, 112, 0x48A06D, 1);
    for (int i = 0; i < 3; i++) {
        const float a = -TAU_F / 4 - .95f + i * .68f;
        arc(r, SCREEN_C, SCREEN_C, 218, a, a + .54f, 10, 0x000000, .35f);
    }
    static const char *const name[3] = { "Feed", "Play", "Wash" };
    for (int i = 0; i < 3; i++) {
        const int x = SCREEN_C - 106 + i * 106, y = i == 1 ? 404 : 380;
        pill(r, x, y, 98, 48, NEED_COLOR[i], 1);
        text(r, FONT_MID, name[i], (float)x, (float)y + 1, 0x1C1430);
    }
}

static void build_pet(render_t *r, const world_t *w)
{
    const pet_t *p = &w->app.pet;
    for (int i = 0; i < 3; i++) {
        const float a = -TAU_F / 4 - .95f + i * .68f;
        arc(r, SCREEN_C, SCREEN_C, 218, a, a + .54f * p->need[i], 10, NEED_COLOR[i], 1);
    }
    const float h = 11 * 13 * (1 - p->q), width = 12 * 13 * (1 + p->q);
    const float hop = fmaxf(0, sinf(wrap(w->now, TAU_F / 2.4) * 2.4f)) * 8;
    const float x0 = SCREEN_C - width / 2 + 8 * sinf(wrap(w->now, TAU_F / .7) * .7f), y0 = 316 - h - hop;
    render_op_t op = render_op_new(OP_PET, 0, 1);
    op.a = (int16_t)q4(x0);
    op.b = (int16_t)q4(y0);
    op.c = (int16_t)q4(width);
    op.d = (int16_t)q4(h);
    op.face = wrap(w->now, 3.4) > 3.26f;
    render_add(r, op, x0, y0, x0 + width, y0 + h);

    if (p->food) disc(r, SCREEN_C, p->fy, 13, p->food_kind == 0 ? 0xFF6648 : p->food_kind == 1 ? 0xFFDA6B : 0xBFE7FF, 1);
    static const char *const say[5] = { "Hungry!", "Yum!", "Again!", "So fresh", "Hehe" };
    text(r, FONT_MID, say[p->say], SCREEN_C, 104, 0xFFFFFF);
}

/* ---------------------------------------------------------------- bubble wrap */

static void build_bubbles(render_t *r, const world_t *w)
{
    const bubbles_t *bb = &w->app.bubbles;
    for (int i = 0; i < bb->n; i++) {
        const float x = bb->b[i].x, y = bb->b[i].y;
        if (!bb->b[i].gone) {
            sprite(r, SPRITE_BUBBLE, x, y, 56);
            continue;
        }
        /* one op each: as arcs of 16 pieces, a popped sheet would overrun MAX_OPS and lose bubbles */
        render_add_ellipse(r, OP_RING, x, y, 23, 23, 0x1B4259, 1);
        const float out = 24 + bb->b[i].popped * 90;
        if (bb->b[i].popped < .2f) render_add_ellipse(r, OP_RING, x, y, out, out, 0xBDEAFF, 1);
    }
}

/* ---------------------------------------------------------------- music */

static void build_music(render_t *r, const world_t *w)
{
    const int track = music_track();
    const bool on = music_playing();
    const float level = on ? music_level() : 0, t = wrap(w->now, TAU_F * 5);
    const song_t song = song_at(track);
    const uint32_t color = song.color;
    for (int i = 0; i < 64; i++) {
        const float a = TAU_F * i / 64 - TAU_F / 4;
        const float v = on ? fabsf(sinf(i * .9f + t * 4) * cosf(i * .37f - t * 2.6f)) * (.35f + level) : .04f;
        const float len = 6 + fminf(1, v) * 46;
        line(r, SCREEN_C + cosf(a) * 222, SCREEN_C + sinf(a) * 222,
             SCREEN_C + cosf(a) * (222 - len), SCREEN_C + sinf(a) * (222 - len), 8, color,
             floorf((.45f + fminf(1, v) * .55f) * 16) / 16);
    }
    const float sway = on ? sinf(wrap(w->now, TAU_F / 3.2) * 3.2f) : 0, beat = level;
    render_add_brick(r, SCREEN_C + 16 * sway, 232 - beat * 16, 5, beat * .12f, .1f * sway, 0,
                     on ? FACE_HAPPY : FACE_BLINK, w->color, 0, 0);
    text_within(r, FONT_TITLE, song.name, 310, SCREEN_C, 272, 0xFFFFFF);
    text_within(r, FONT_SMALL, song.about, 290, SCREEN_C, 306, 0xB8B4C8);

    const int y = 358;
    disc(r, SCREEN_C, (float)y, 34, 0xFFFFFF, 1);
    if (on) {
        render_add_rect(r, SCREEN_C - 11, y - 13, 8, 26, 0x07060D, 1);
        render_add_rect(r, SCREEN_C + 4, y - 13, 8, 26, 0x07060D, 1);
    } else {
        triangle(r, SCREEN_C - 9, y - 15, SCREEN_C + 16, y, SCREEN_C - 9, y + 15, 0x07060D);
    }
    for (int s = -1; s <= 1; s += 2) {
        triangle(r, SCREEN_C + s * 80, y - 14, SCREEN_C + s * 102, y, SCREEN_C + s * 80, y + 14, 0xFFFFFF);
        render_add_rect(r, SCREEN_C + s * 104 - (s > 0 ? 2 : 3), y - 14, 5, 28, 0xFFFFFF, 1);
    }
}

/* ---------------------------------------------------------------- controls */

static void build_controls(render_t *r, const world_t *w)
{
    const controls_t *c = &w->app.ctl;
    const float a0 = TAU_F * .36f, a1 = TAU_F * .64f, span = a1 - a0, b = TAU_F * .14f;
    arc(r, SCREEN_C, SCREEN_C, 202, a0, a1, 34, 0x26272D, 1);
    arc(r, SCREEN_C, SCREEN_C, 202, a0, a0 + span * c->bright / 100, 34, 0xFFDA6B, 1);
    arc(r, SCREEN_C, SCREEN_C, 202, -b, b, 34, 0x26272D, 1);
    if (c->volume > 0) arc(r, SCREEN_C, SCREEN_C, 202, b - 2 * b * c->volume / 100, b, 34, 0x80CDFF, 1);
    disc(r, 94, SCREEN_C, 9, 0xFFDA6B, 1);
    for (int i = 0; i < 8; i++) {
        const float a = i * TAU_F / 8;
        disc(r, 94 + cosf(a) * 18, SCREEN_C + sinf(a) * 18, 3, 0xFFDA6B, 1);
    }
    render_add_rect(r, 358, SCREEN_C - 6, 9, 12, 0x80CDFF, 1);
    triangle(r, 364, SCREEN_C, 379, SCREEN_C - 14, 379, SCREEN_C + 14, 0x80CDFF);
    if (c->battery >= 0) {
        char s[16];
        snprintf(s, sizeof s, "%d%%", c->battery);
        text(r, FONT_BIG, s, SCREEN_C, 92, 0xFFFFFF);
        text(r, FONT_SMALL, "Battery", SCREEN_C, 128, 0x9A9AA4);
    }
    pill(r, SCREEN_C, 244, 180, 62, c->quiet ? 0xBC9AFA : 0x2B2C33, 1);
    text(r, FONT_MID, c->quiet ? "Quiet on" : "Quiet off", SCREEN_C, 245, c->quiet ? 0x0C0C10 : 0xFFFFFF);
    text(r, FONT_SMALL, "Swipe up to close", SCREEN_C, 372, 0x9A9AA4);
}

/* ---------------------------------------------------------------- which of them */

void apps_build_static(render_t *r, const world_t *w)
{
    switch (w->view) {
    case VIEW_BALANCE:
        for (int i = 1; i < 5; i++) arc(r, SCREEN_C, SCREEN_C, i * 50.0f, 0, TAU_F, 2, 0x7AEBCC, .42f - i * .07f);
        break;
    case VIEW_CALC:
        for (int i = 0; i < 16; i++) calc_key(r, w, i, 31);
        break;
    case VIEW_FOCUS: arc(r, SCREEN_C, SCREEN_C, 204, 0, TAU_F, 26, 0x3B1510, 1); break;
    case VIEW_DRAW: static_draw(r, w); break;
    case VIEW_PET: static_pet(r); break;
    default: break;
    }
}

void apps_build(render_t *r, const world_t *w)
{
    switch (w->view) {
    case VIEW_BALANCE: build_balance(r, w); break;
    case VIEW_DRAW: build_draw(r, w); break;
    case VIEW_MUSIC: build_music(r, w); break;
    case VIEW_CALC: build_calc(r, w); break;
    case VIEW_FOCUS: build_focus(r, w); break;
    case VIEW_PET: build_pet(r, w); break;
    case VIEW_BUBBLES: build_bubbles(r, w); break;
    case VIEW_CONTROLS: build_controls(r, w); break;
    default: break;
    }
}

/* ---------------------------------------------------------------- backgrounds */

/* Changes when the still picture of a screen has to be made again. */
int apps_bg_key(const world_t *w)
{
    int variant = 0;
    if (w->view == VIEW_CALC) variant = w->color;
    if (w->view == VIEW_DRAW) variant = (w->app.draw.live * 16 + w->app.draw.color) * 32 + w->color;
    return (int)w->view * 1024 + variant;
}

void apps_load_bg(const world_t *w, uint16_t *bg, rect_t clip)
{
    if (w->view == VIEW_PET) {
        /* dithered so the gradient does not band */
        static const uint8_t bayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
        for (int y = clip.y0; y <= clip.y1; y++) {
            const float u = (y + .5f) / SCREEN_PX;
            const float red = 0x26 + (0x7F - 0x26) * u, green = 0x35 + (0x6A - 0x35) * u, blue = 0x6B + (0xB8 - 0x6B) * u;
            for (int x = clip.x0; x <= clip.x1; x++) {
                const float t = (bayer[y & 3][x & 3] + .5f) / 16;
                const int cr = (int)(red * 31 / 255 + t), cg = (int)(green * 63 / 255 + t), cb = (int)(blue * 31 / 255 + t);
                bg[y * SCREEN_PX + x] = (uint16_t)(cr << 11 | cg << 5 | cb);
            }
        }
        return;
    }
    uint32_t color = 0;
    if (w->view == VIEW_BALANCE) color = 0x04110F;
    if (w->view == VIEW_MUSIC) color = 0x07070B;     /* stays grey after rounding */
    if (w->view == VIEW_FOCUS) color = 0x140504;
    if (w->view == VIEW_BUBBLES) color = 0x071A26;
    if (w->view == VIEW_DRAW && w->app.draw.live) color = 0x10243A;
    const uint16_t c = rgb565(color);
    for (int y = clip.y0; y <= clip.y1; y++)
        for (int x = clip.x0; x <= clip.x1; x++) bg[y * SCREEN_PX + x] = c;

    if (w->view != VIEW_DRAW || w->app.draw.live || !w->app.ink.px) return;
    uint16_t ink[INK_COLORS + 1];
    for (int i = 0; i < INK_COLORS; i++) ink[i + 1] = rgb565(INK[i]);
    ink[INK_COLORS] = rgb565(0x397942);     /* the soft green: 55 parts in 100 over black */
    for (int y = clip.y0; y <= clip.y1; y++)
        for (int x = clip.x0; x <= clip.x1; x++) {
            const int v = w->app.ink.px[y * INK_PX + x];
            if (v) bg[y * SCREEN_PX + x] = ink[v];
        }
}

/* ---------------------------------------------------------------- painting */

static void paint_arc(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float cx = op->a / 4.0f, cy = op->b / 4.0f, rad = op->c / 4.0f, half = op->dx / 2.0f;
    const float a0 = op->d / 1000.0f, span = op->e / 1000.0f;
    const bool full = span > TAU_F - .002f;
    /* which side of each end a point is on, without working out its angle */
    const float ux = cosf(a0), uy = sinf(a0), vx = cosf(a0 + span), vy = sinf(a0 + span);
    const float outer = rad + half + .5f, inner = fmaxf(0, rad - half - .5f);
    for (int y = c.y0; y <= c.y1; y++) {
        const float py = y + .5f - cy;
        for (int x = c.x0; x <= c.x1; x++) {
            const float px = x + .5f - cx, d2 = px * px + py * py;
            float cover = 0;
            const bool between = full || (span <= TAU_F / 2
                                          ? ux * py - uy * px >= 0 && vx * py - vy * px < 0
                                          : ux * py - uy * px >= 0 || vx * py - vy * px < 0);
            if (between) {
                if (d2 >= outer * outer || d2 <= inner * inner) continue;
                cover = clamp01(half + .5f - fabsf(sqrtf(d2) - rad));
            } else {
                for (int end = 0; end < 2; end++) {
                    if (!(op->color >> end & 1)) continue;
                    const float ex = px - (end ? vx : ux) * rad, ey = py - (end ? vy : uy) * rad;
                    const float e2 = ex * ex + ey * ey;
                    if (e2 < (half + .5f) * (half + .5f)) cover = fmaxf(cover, clamp01(half + .5f - sqrtf(e2)));
                }
            }
            if (cover > 0) blend(&fb[y * SCREEN_PX + x], op->rgb, (int)(op->alpha * cover));
        }
    }
}

static void paint_pill(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float rad = op->d / 2.0f, straight = fmaxf(0, op->c / 2.0f - rad);
    for (int y = c.y0; y <= c.y1; y++)
        for (int x = c.x0; x <= c.x1; x++) {
            const float ex = fmaxf(0, fabsf(x + .5f - op->a) - straight), ey = y + .5f - op->b;
            const float cover = clamp01(rad + .5f - sqrtf(ex * ex + ey * ey));
            if (cover > 0) blend(&fb[y * SCREEN_PX + x], op->rgb, (int)(op->alpha * cover));
        }
}

static void paint_glyph(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const ui_font_t *f = &UI_FONT[op->face];
    const ui_glyph_t *g = &f->glyph[op->color];
    const uint8_t *a = f->alpha + g->at;
    for (int y = c.y0; y <= c.y1; y++)
        for (int x = c.x0; x <= c.x1; x++) {
            const int i = x - op->a, j = y - op->b;
            if (i >= 0 && j >= 0 && i < g->w && j < g->h) blend(&fb[y * SCREEN_PX + x], op->rgb, a[j * g->w + i]);
        }
}

/* smoothed between the four nearest pixels, each counting only as much as it is solid */
static void paint_sprite(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const ui_sprite_t *s = &UI_SPRITE[op->face];
    const float size = op->c / 4.0f, left = op->a / 4.0f - size / 2, top = op->b / 4.0f - size / 2;
    if (size < 1) return;
    const float step = s->size / size;
    for (int y = c.y0; y <= c.y1; y++) {
        const float v = (y + .5f - top) * step - .5f;
        const int j = (int)floorf(v);
        const float fv = v - j;
        for (int x = c.x0; x <= c.x1; x++) {
            const float u = (x + .5f - left) * step - .5f;
            const int i = (int)floorf(u);
            const float fu = u - i;
            float solid = 0, red = 0, green = 0, blue = 0;
            for (int k = 0; k < 4; k++) {
                const int si = i + (k & 1), sj = j + (k >> 1);
                if (si < 0 || sj < 0 || si >= s->size || sj >= s->size) continue;
                const float weight = (k & 1 ? fu : 1 - fu) * (k >> 1 ? fv : 1 - fv) * s->alpha[sj * s->size + si];
                const uint16_t p = s->rgb[sj * s->size + si];
                solid += weight;
                red += weight * (p >> 11);
                green += weight * ((p >> 5) & 63);
                blue += weight * (p & 31);
            }
            if (solid < 4) continue;
            const uint16_t mixed = (uint16_t)((int)(red / solid + .5f) << 11 | (int)(green / solid + .5f) << 5
                                              | (int)(blue / solid + .5f));
            blend(&fb[y * SCREEN_PX + x], mixed, (int)(fminf(255, solid) * op->alpha / 255));
        }
    }
}

static void paint_triangle(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float px[3] = { op->a, op->c, (float)(op->a + op->dx) }, py[3] = { op->b, op->d, (float)(op->b + op->dy) };
    const float turn = (px[1] - px[0]) * (py[2] - py[0]) - (py[1] - py[0]) * (px[2] - px[0]) >= 0 ? 1 : -1;
    float nx[3], ny[3];
    for (int i = 0; i < 3; i++) {
        const float ex = px[(i + 1) % 3] - px[i], ey = py[(i + 1) % 3] - py[i], len = hypotf(ex, ey);
        nx[i] = len > 0 ? -ey / len * turn : 0;
        ny[i] = len > 0 ? ex / len * turn : 0;
    }
    for (int y = c.y0; y <= c.y1; y++)
        for (int x = c.x0; x <= c.x1; x++) {
            float in = 1e9f;    /* how far inside the nearest edge */
            for (int i = 0; i < 3; i++) in = fminf(in, (x + .5f - px[i]) * nx[i] + (y + .5f - py[i]) * ny[i]);
            const float cover = clamp01(in + .5f);
            if (cover > 0) blend(&fb[y * SCREEN_PX + x], op->rgb, (int)(op->alpha * cover));
        }
}

static void paint_pet(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float x0 = op->a / 4.0f, y0 = op->b / 4.0f, cw = op->c / 4.0f / 12, ch = op->d / 4.0f / 11;
    const uint16_t body = rgb565(0xFFD9EC), belly = rgb565(0xFFF6FB), leaf = rgb565(0x7BE08D), eye = rgb565(0x3B2147);
    for (int y = c.y0; y <= c.y1; y++) {
        const int j = (int)floorf((y + .5f - y0) / ch);
        if (j < 0 || j > 10) continue;
        for (int x = c.x0; x <= c.x1; x++) {
            const int i = (int)floorf((x + .5f - x0) / cw);
            if (i < 0 || i > 11) continue;
            const char m = PET_ROWS[j][i];
            int color = m == 'p' ? body : m == 'l' ? belly : m == 'g' ? leaf : -1;
            if ((j == 5 || j == 6) && (i == 3 || i == 8)) color = op->face && j == 5 ? body : eye;
            if (color >= 0) fb[y * SCREEN_PX + x] = (uint16_t)color;
        }
    }
}

/* the drawing itself, scaled, squashed and leaning */
static void paint_live(const render_t *r, uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float x = op->a / 4.0f, feet = op->b / 4.0f, sx = op->c / 1000.0f, sy = op->d / 1000.0f;
    const float lean = op->e / 1000.0f;
    if (!r->ink || sx <= 0 || sy <= 0) return;
    uint16_t ink[INK_COLORS + 1];
    for (int i = 0; i < INK_COLORS; i++) ink[i + 1] = rgb565(INK[i]);
    ink[INK_COLORS] = rgb565(0x41895B);     /* the soft green over the night behind */
    for (int y = c.y0; y <= c.y1; y++) {
        const float ly = y + .5f - feet, v = ly / sy + r->live_h;
        if (v < 0 || v >= r->live_h) continue;
        const uint8_t *row = r->ink + (r->live_y + (int)v) * INK_PX + r->live_x;
        for (int dx = c.x0; dx <= c.x1; dx++) {
            const float u = (dx + .5f - x + lean * ly) / sx + r->live_w / 2.0f;
            if (u < 0 || u >= r->live_w) continue;
            const int p = row[(int)u];
            if (p) fb[y * SCREEN_PX + dx] = ink[p];
        }
    }
}

void apps_paint(const render_t *r, uint16_t *fb, const render_op_t *op, rect_t clip)
{
    switch (op->type) {
    case OP_ARC: paint_arc(fb, op, clip); break;
    case OP_PILL: paint_pill(fb, op, clip); break;
    case OP_GLYPH: paint_glyph(fb, op, clip); break;
    case OP_SPRITE: paint_sprite(fb, op, clip); break;
    case OP_TRI: paint_triangle(fb, op, clip); break;
    case OP_PET: paint_pet(fb, op, clip); break;
    case OP_LIVE: paint_live(r, fb, op, clip); break;
    default: break;
    }
}
