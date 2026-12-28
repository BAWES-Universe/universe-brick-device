/* What the apps look like, ported from the approved mock. Plain C. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "blur_rows.h"
#include "brick_ui.h"
#include "brick_caption.h"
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
    const int n = iceil(span / step - .001f);
    for (int i = 0; i < n; i++) {
        const float len = fminf(step, span - i * step);
        /* round ends only at the two real ends; where pieces meet they just touch */
        const int caps = full ? 0 : (i == 0) | (i == n - 1) << 1;
        arc_piece(r, cx, cy, rad, a0 + i * step, len, width, color, alpha, caps);
    }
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
static void sprite(render_t *r, int id, float cx, float cy, float size, bool moving)
{
    render_op_t op = render_op_new(OP_SPRITE, 0, 1);
    op.a = (int16_t)q4(cx);
    op.b = (int16_t)q4(cy);
    op.c = (int16_t)q4(size);
    op.face = (uint8_t)id;
    op.color = moving;
    if (moving) {       /* whole pixels */
        op.a = (int16_t)(op.a & ~3);
        op.b = (int16_t)(op.b & ~3);
        op.c = (int16_t)(op.c & ~3);
        cx = op.a / 4.0f, cy = op.b / 4.0f, size = op.c / 4.0f;
    }
    render_add(r, op, cx - size / 2, cy - size / 2, cx + size / 2, cy + size / 2);
}

static int text_width(int font, const char *s)
{
    const ui_font_t *f = &UI_FONT[font];
    int width = 0;
    for (const char *p = s; *p; p++)
        if (f->map[*p & 127] != 255) width += f->glyph[f->map[*p & 127]].adv;
    return width;
}

/* words centred on cx with the middle of the line at cy */
static void text(render_t *r, int font, const char *s, float cx, float cy, uint32_t color)
{
    const ui_font_t *f = &UI_FONT[font];
    const int width = text_width(font, s);
    int left = ifloor(cx - width / 2.0f + .5f);
    for (const char *p = s; *p; p++) {
        const int at = f->map[*p & 127];
        if (at == 255) continue;
        const ui_glyph_t *g = &f->glyph[at];
        if (g->w) {
            render_op_t op = render_op_new(OP_GLYPH, color, 1);
            op.a = (int16_t)(left + g->ox);
            op.b = (int16_t)(ifloor(cy + .5f) + g->oy);
            op.face = (uint8_t)font;
            op.color = (uint8_t)at;
            render_add(r, op, op.a, op.b, (float)(op.a + g->w - 1), (float)(op.b + g->h - 1));
        }
        left += g->adv;
    }
}

/* a number whose digits each take the same room, so that it does not jump about as it changes */
static void number(render_t *r, int font, const char *s, float cx, float cy, uint32_t color)
{
    const ui_font_t *f = &UI_FONT[font];
    int cell = 0, width = 0;
    for (char d = '0'; d <= '9'; d++)
        if (f->glyph[f->map[(int)d]].adv > cell) cell = f->glyph[f->map[(int)d]].adv;
    for (const char *p = s; *p; p++)
        width += *p >= '0' && *p <= '9' ? cell : f->glyph[f->map[*p & 127]].adv;
    float left = cx - width / 2.0f;
    for (const char *p = s; *p; p++) {
        const char one[2] = { *p, 0 };
        const int w = *p >= '0' && *p <= '9' ? cell : f->glyph[f->map[*p & 127]].adv;
        text(r, font, one, left + w / 2.0f, cy, color);
        left += w;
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

/* ---------------------------------------------------------------- captions, which may have any Latin letter */

#define FACE_CAPTION FONT_COUNT     /* in OP_GLYPH: a letter of brick_caption.h, not of a font above */

/* The next letter of UTF-8 text: its glyph number, in FONT_MID or (*more) in the extra letters,
   or -1 if there is none for it; and how far it moves on. */
static int letter(const char **p, bool *more, int *adv)
{
    const uint8_t *s = (const uint8_t *)*p;
    uint32_t c = s[0];
    int len = 1;
    if ((c & 0xe0) == 0xc0 && (s[1] & 0xc0) == 0x80) c = (c & 0x1f) << 6 | (s[1] & 0x3f), len = 2;
    else if ((c & 0xf0) == 0xe0 && (s[1] & 0xc0) == 0x80 && (s[2] & 0xc0) == 0x80)
        c = (c & 0x0f) << 12 | (uint32_t)(s[1] & 0x3f) << 6 | (s[2] & 0x3f), len = 3;
    *p += len;
    *more = c >= 128;
    *adv = 0;
    int at = -1;
    if (c < 128) {
        const int g = UI_FONT[FONT_MID].map[c];
        if (g != 255) at = g, *adv = UI_FONT[FONT_MID].glyph[g].adv;
        return at;
    }
    if (c >= 0xa0 && c - 0xa0 < sizeof CAP_MAP && CAP_MAP[c - 0xa0] != CAP_NONE) at = CAP_MAP[c - 0xa0];
    else if (c == 0x20ac) at = CAP_EURO;
    if (at >= 0) *adv = CAP_GLYPH[at].adv;
    return at;
}

int apps_caption_width(const char *s, int bytes)
{
    const char *const end = s + bytes;
    int width = 0;
    while (s < end && *s) {
        bool more;
        int adv;
        letter(&s, &more, &adv);
        width += adv;
    }
    return width;
}

void apps_caption(render_t *r, const char *s, int bytes, float cx, float cy, uint32_t color)
{
    const char *const end = s + bytes;
    int left = ifloor(cx - apps_caption_width(s, bytes) / 2.0f + .5f);
    while (s < end && *s) {
        bool more;
        int adv;
        const int at = letter(&s, &more, &adv);
        if (at < 0) continue;
        int ox, oy, w, h;
        if (more) {
            const cap_glyph_t *g = &CAP_GLYPH[at];
            ox = g->ox, oy = g->oy, w = g->w, h = g->h;
        } else {
            const ui_glyph_t *g = &UI_FONT[FONT_MID].glyph[at];
            ox = g->ox, oy = g->oy, w = g->w, h = g->h;
        }
        if (w) {
            render_op_t op = render_op_new(OP_GLYPH, color, 1);
            op.a = (int16_t)(left + ox);
            op.b = (int16_t)(ifloor(cy + .5f) + oy);
            op.face = (uint8_t)(more ? FACE_CAPTION : FONT_MID);
            op.color = (uint8_t)at;
            render_add(r, op, op.a, op.b, (float)(op.a + w - 1), (float)(op.b + h - 1));
        }
        left += adv;
    }
}

_Static_assert(FONT_SMALL == 0 && FONT_MID == 1 && FONT_TITLE == 3, "draw_net.c asks for fonts by number");
_Static_assert(CAP_GLYPHS < 255, "a glyph's number is one byte");

void apps_words(render_t *r, int font, const char *s, float cx, float cy, uint32_t color)
{
    text(r, font, s, cx, cy, color);
}

void apps_pill(render_t *r, int cx, int cy, int width, int height, uint32_t color)
{
    pill(r, cx, cy, width, height, color, 1);
}

void apps_pill_faded(render_t *r, int cx, int cy, int width, int height, uint32_t color, float alpha)
{
    pill(r, cx, cy, width, height, color, alpha);
}

void apps_words_within(render_t *r, int font, const char *s, float width, float cx, float cy, uint32_t color)
{
    text_within(r, font, s, width, cx, cy, color);
}

int apps_words_width(int font, const char *s) { return text_width(font, s); }

/* ---------------------------------------------------------------- round the rim */

#define MINT 0x7AEBCC
#define BOLT_PX 3
#define SWEEP_S .4f             /* the arc runs in when the cable goes in */
#define FULL_SHOWN_S 5          /* a full battery is shown this long */

/* a small pixel bolt, 5 by 7 dots of px each, its middle at cx, cy */
static void bolt(render_t *r, float cx, float cy, int px, float alpha)
{
    static const uint8_t row[7][2] = { { 3, 2 }, { 2, 2 }, { 1, 2 }, { 0, 5 }, { 2, 2 }, { 1, 2 }, { 0, 2 } };
    for (int i = 0; i < 7; i++)
        render_add_rect(r, cx - 2.5f * px + row[i][0] * px, cy - 3.5f * px + i * px, row[i][1] * px, px, MINT, alpha);
}

/* an empty battery, blinking once a second, for home */
static void low_battery_sign(render_t *r, const world_t *w)
{
    if (fmod(w->now, 1.0) >= .5) return;
    const float x = SCREEN_C - 15, y = 18;
    render_add_rect(r, x, y, 27, 3, 0xFF6B6B, 1);
    render_add_rect(r, x, y + 11, 27, 3, 0xFF6B6B, 1);
    render_add_rect(r, x, y + 3, 3, 8, 0xFF6B6B, 1);
    render_add_rect(r, x + 24, y + 3, 3, 8, 0xFF6B6B, 1);
    render_add_rect(r, x + 27, y + 4, 4, 6, 0xFF6B6B, 1);
    render_add_rect(r, x + 5, y + 5, 5, 4, 0xFF6B6B, 1);
}

/*
 * The cable's sign, on every screen: an arc along the bottom from about 7 to 5 o'clock, filled to
 * the battery's level. Big and breathing on home, thin and still elsewhere, and only a small bolt
 * where the screen already uses that rim. It takes no touches, and it changes only when what it
 * shows does.
 */
void apps_build_power(render_t *r, const world_t *w)
{
    const bool home = w->view == VIEW_HOME;
    if (home && world_low_battery(w)) low_battery_sign(r, w);
    if (!(w->power.flags & CHARGE_CABLE) || w->app.ctl.battery < 0) return;
    const bool full = w->power.flags & CHARGE_FULL;
    float alpha = 1;
    if (full) {     /* the arc closes, stays five seconds and goes */
        const float gone = (float)(w->now - w->power.full_at - FULL_SHOWN_S) / .5f;
        if (gone >= 1) return;
        if (gone > 0) alpha = floorf((1 - gone) * 8) / 8;
    }
    const focus_t *f = &w->app.focus;
    const bool taken = w->view == VIEW_MUSIC || w->view == VIEW_FOCUS || (home && (f->run || music_playing()));
    if (taken) {
        /* above the focus ring, below the music buttons and inside the longest bar */
        bolt(r, SCREEN_C, 405, 2, alpha);
        return;
    }
    const float since = (float)(w->now - w->power.in_at);
    const float sweep = since >= SWEEP_S ? 1 : floorf(clamp01(since / SWEEP_S) * 12) / 12;
    const float level = full ? 1 : w->app.ctl.battery / 100.0f;
    const float radius = home ? 221 : 229, width = home ? 6 : 4;
    const float left = TAU_F / 3, span = TAU_F / 6;       /* angles run clockwise from 3 o'clock */
    if (home && !full) {    /* breathing, five looks a second at most */
        const float t = (float)(floor(w->now * 5) / 5);
        alpha *= floorf((.8f + .2f * sinf(t * TAU_F / 3.2f)) * 16) / 16;
    }
    arc(r, SCREEN_C, SCREEN_C, radius, left - span * sweep, left, width, MINT, .18f * alpha);
    const float filled = span * level * sweep;
    if (filled > .001f) arc(r, SCREEN_C, SCREEN_C, radius, left - filled, left, width, MINT, alpha);
    if (home) bolt(r, SCREEN_C, 408, BOLT_PX, alpha);
    else if (since < 2) bolt(r, SCREEN_C + 112, 428, BOLT_PX, alpha);        /* beside the arc, for a moment */
}

void apps_build_status(render_t *r, const world_t *w)
{
    const focus_t *f = &w->app.focus;
    if (f->run)     /* a paused timer is on its own screen only */
        arc(r, SCREEN_C, SCREEN_C, 225, -TAU_F / 4, -TAU_F / 4 + TAU_F * f->left / f->total, 6, 0xFF7A5C, 1);
    if (music_playing()) {
        const int at = r->nops[r->cur];
        render_add_bars(r, BARS_SMALL, 218, 3, .25f, song_at(music_track()).color, w->bars.small, NULL);
        /* over the menu's icons, but under them on home: not the same item, so it is painted again
           where they cross as the menu closes */
        if (r->nops[r->cur] > at) r->ops[r->cur][at].face = w->view == VIEW_APPS;
    }
}

static void ring_icon(render_t *r, const world_t *w, int i, float u, float size, bool moving)
{
    float x, y;
    world_app_spot(i, &x, &y);
    const float cx = SCREEN_C + (x - SCREEN_C) * u, cy = SCREEN_C + (y - SCREEN_C) * u;
    if (size < .08f) return;
    sprite(r, SPRITE_ICON_BALANCE + i, cx, cy, 90 / 1.2f * size, moving);
    /* Flappy's Brick is drawn live, in the person's colour */
    if (VIEW_FIRST_APP + i == VIEW_FLAPPY)
        render_add_brick(r, cx, cy + 15 * size, 1.35f * size, 0, 0, 0, FACE_OPEN, w->color, 0, 0);
}

void apps_build_ring(render_t *r, const world_t *w)
{
    for (int i = 0; i < APP_COUNT; i++) {
        float u, size;
        world_icon(w, i, &u, &size);
        const bool moving = fabsf(u - 1) > .001f || fabsf(size - 1) > .001f;
        ring_icon(r, w, i, u, size * (w->sel == i ? 1.2f : 1.0f), moving);
    }
    disc(r, SCREEN_C, SCREEN_C, 96, w->sel == SEL_HOME ? 0x2A2A30 : 0x17171B, 1);
    if (w->sel >= 0) text(r, FONT_MID, world_app_name(w->sel), SCREEN_C, SCREEN_C, 0xFFFFFF);
    else render_add_brick(r, SCREEN_C, SCREEN_C + 22, 3, 0, 0, 0, FACE_HAPPY, w->color, 0, 0);
    apps_build_status(r, w);
}

/* the ring's icons on their way out, over whatever screen is opening */
void apps_build_leaving(render_t *r, const world_t *w)
{
    if (w->icons.mode == ICONS_HOME) {
        const float t = (float)((w->now - w->icons.at) / .12);
        if (t < 1) disc(r, SCREEN_C, SCREEN_C, 96 * (1 - t * t), 0x17171B, 1 - t);
    }
    for (int i = 0; i < APP_COUNT; i++) {
        float u, size;
        world_icon(w, i, &u, &size);
        ring_icon(r, w, i, u, size, true);
    }
}

/* ---------------------------------------------------------------- balance */

static void build_balance(render_t *r, const world_t *w)
{
    const balance_t *b = &w->app.bal;
    const bool in = hypotf(b->x, b->y) < 46;
    disc(r, SCREEN_C, SCREEN_C, 46, 0x7AEBCC, in ? .3f : .08f);
    arc(r, SCREEN_C, SCREEN_C, 46, -TAU_F / 4, -TAU_F / 4 + TAU_F * fminf(1, b->hold / 3), 6, 0x7AEBCC, 1);
    if (b->ring_age < .5f) {        /* a ring opens from the middle when the level changes */
        const float u = b->ring_age / .5f;
        arc(r, SCREEN_C, SCREEN_C, 46 + 170 * (1 - (1 - u) * (1 - u)), 0, TAU_F, 5, 0x7AEBCC, .8f * (1 - u));
    }
    /* one thing at a time: what to do, until it has been done once; then, with the ball out, what a tap is for */
    if (!b->shown_how) text(r, FONT_SMALL, "Keep the ball in the ring", SCREEN_C, 338, 0x9FD8CB);
    else if (b->take <= 0 && b->out > (w->app.level_used ? 4 : 1.5f)) text(r, FONT_SMALL, "Tap to center", SCREEN_C, 338, 0x9FD8CB);
    /* the ball left out: dots run from it to the ring, which glows */
    const float far = hypotf(b->x, b->y), from = far - 36, to = 58;
    if (b->out > .7f && from - to > 8) {
        const float seen = fminf(1, (b->out - .7f) / .3f);
        arc(r, SCREEN_C, SCREEN_C, 46, 0, TAU_F, 3, 0x7AEBCC, seen * (.45f + .25f * sinf(wrap(w->now, TAU_F) * 4)));
        for (int i = 0; i < 3; i++) {
            const float u = wrap((float)fmod(w->now * .8, 1) + i / 3.0f, 1), at = (from + (to - from) * u) / far;
            disc(r, SCREEN_C + b->x * at, SCREEN_C + b->y * at, 6, 0x7AEBCC, seen * .9f * sinf(u * TAU_F / 2));
        }
    }
    /* whole pixels at its own size: sharp */
    sprite(r, SPRITE_BALL, SCREEN_C + floorf(b->x + .5f), SCREEN_C + floorf(b->y + .5f), 58, false);

    char s[16];
    if (b->take > 0) {      /* on opening too, while the ball waits in the middle */
        text(r, FONT_MID, "Hold steady", SCREEN_C, 66, 0xFFFFFF);
    } else if (b->say_left > 0) {
        const char *words = b->say == LEVEL_SET ? "Level set here" : b->say == LEVEL_RETRY ? "Try again" : "Level reset";
        text(r, FONT_MID, words, SCREEN_C, 66, 0xFFFFFF);
    } else {
        if (b->shown_tenths <= 5) text(r, FONT_SMALL, "Level", SCREEN_C, 30, 0x7AEBCC);
        snprintf(s, sizeof s, "%d.%d\x04", b->shown_tenths / 10, b->shown_tenths % 10);
        number(r, FONT_BIG, s, SCREEN_C, 66, 0xFFFFFF);
    }
    const int look = ifloor(fminf(3, fmaxf(-3, b->x / 40)) + .5f);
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
    const bool paused = !f->run && f->left > 0 && f->left < f->total;    /* soft while it waits */
    arc(r, SCREEN_C, SCREEN_C, 204, -TAU_F / 4, -TAU_F / 4 + TAU_F * fmaxf(.001f, u), 26, paused ? 0xFFB9A8 : 0xFF6648,
        paused ? .45f : 1);
    disc(r, SCREEN_C + cosf(a) * 204, SCREEN_C + sinf(a) * 204, 19, 0xFFFFFF, 1);
    render_add_brick(r, SCREEN_C, 208, 3.6f, 0, 0, 0,
                     wrap(w->now, 4) > 3.88f ? FACE_BLINK : f->run ? FACE_FOCUS : FACE_REST, w->color,
                     f->run ? ifloor(2 * sinf(wrap(w->now, TAU_F / 2) * 2) + .5f) : 0, f->run ? 1 : 0);
    const int s = iceil(f->left);
    char t[16];
    snprintf(t, sizeof t, "%d:%02d", s / 60, s % 60);
    text(r, FONT_TIME, t, SCREEN_C, 262, 0xFFFFFF);
    text(r, FONT_MID, f->rim && w->p.on ? "Minutes" : f->run ? "Tap to pause" : "Tap to start", SCREEN_C, 326, 0xFFB9A8);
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

/* ---------------------------------------------------------------- spinner */

#define SPIN_STEPS    2048      /* in a third of a turn: the three arms look alike, so this is all of it */
#define SPIN_OUT       140      /* the weights, from the middle */
#define SPIN_WEIGHT     56
#define SPIN_HOLE       30
#define SPIN_ARM        56      /* thick */
#define SPIN_HUB        44
#define SPIN_EDGE        5
#define SPIN_BLUR_FROM 300      /* turns a minute: from here the blurred rings fade in... */
#define SPIN_BLUR_FULL 500      /* ...and here they are all there is */

static float spin_blur(const spinner_t *s)
{
    const float u = (spin_rpm(s) - SPIN_BLUR_FROM) / (SPIN_BLUR_FULL - SPIN_BLUR_FROM);
    return floorf(clamp01(u) * 12 + .5f) / 12;
}

static void build_spinner(render_t *r, const world_t *w)
{
    const spinner_t *s = &w->app.spin;
    const float blur = spin_blur(s);
    const int reach = SPIN_OUT + SPIN_WEIGHT;
    int blurred = 0;    /* how strongly the blur is laid */
    if (blur > 0) {
        render_op_t op = render_op_new(OP_BLUR, 0, blur);
        op.color = (uint8_t)w->color;
        blurred = op.alpha;
        render_add(r, op, SCREEN_C - reach, SCREEN_C - reach, SCREEN_C + reach, SCREEN_C + reach);
    }
    if (blur < 1) {
        render_op_t op = render_op_new(OP_SPIN, 0, 1 - blur);
        op.color = (uint8_t)w->color;
        op.a = (int16_t)((int)lroundf(s->a / (TAU_F / 3) * SPIN_STEPS) % SPIN_STEPS);
        op.b = (int16_t)blurred;
        render_add(r, op, SCREEN_C - reach, SCREEN_C - reach, SCREEN_C + reach, SCREEN_C + reach);
    }
    if (blur > 0) {     /* faint streaks, so that the blur is seen to be moving */
        for (int i = 0; i < 3; i++) {
            const float a = s->streak + i * TAU_F / 3;
            arc(r, SCREEN_C, SCREEN_C, 112 + i * 34.0f, a, a + .5f, 4, 0xFFFFFF, .3f * blur);
        }
    }
    render_op_t hub = render_op_new(OP_HUB, BRICK_PAL[w->color][0], 1);
    render_add(r, hub, SCREEN_C - SPIN_HUB, SCREEN_C - SPIN_HUB, SCREEN_C + SPIN_HUB, SCREEN_C + SPIN_HUB);
    /* the Brick on the hub stays upright; its eyes go round with the spin */
    const float round = s->a - TAU_F / 4;
    const brick_face_t face = s->dizzy > 0 ? FACE_DIZZY : spin_rpm(s) > SPIN_BLUR_FROM ? FACE_HAPPY : FACE_OPEN;
    const bool still = s->v == 0 && !s->grab;
    render_add_brick(r, SCREEN_C, SCREEN_C + 27, 1.75f, 0, 0, 0, face, w->color,
                     still ? 0 : ifloor(cosf(round) * 3 + .5f), still ? 0 : ifloor(sinf(round) * 2 + .5f));

    char t[16];
    snprintf(t, sizeof t, "%d rpm", (int)(spin_rpm(s) + .5f));
    text(r, FONT_SMALL, t, SCREEN_C, 445, 0x9A9AA4);
}

/* ---------------------------------------------------------------- bubble wrap */

/* The sheet is part of the still picture: a popped bubble is painted again, just it, once. */
static void static_bubbles(render_t *r, const world_t *w)
{
    const bubbles_t *bb = &w->app.bubbles;
    for (int i = 0; i < bb->n; i++) {
        const float x = bb->b[i].x, y = bb->b[i].y;
        if (!bb->b[i].gone) sprite(r, SPRITE_BUBBLE, x, y, 56, false);
        /* one op each: an arc would be 16 */
        else render_add_ellipse(r, OP_RING, x, y, 23, 23, 0x1B4259, 1);
    }
}

/* what moves: the short ring of a pop */
static void build_bubbles(render_t *r, const world_t *w)
{
    const bubbles_t *bb = &w->app.bubbles;
    for (int i = 0; i < bb->n; i++)
        if (bb->b[i].gone && bb->b[i].popped < .12f)
            render_add_ellipse(r, OP_RING, bb->b[i].x, bb->b[i].y, 24 + bb->b[i].popped * 150,
                               24 + bb->b[i].popped * 150, 0xBDEAFF, 1);
}

/* ---------------------------------------------------------------- music */

static void build_music(render_t *r, const world_t *w)
{
    const int track = music_track();
    const bool on = music_playing();
    const float level = on ? music_level() : 0;
    const song_t song = song_at(track);
    const uint32_t color = song.color;
    render_add_bars(r, BARS_MAX, 222, 8, 1, color, w->bars.len, w->bars.alpha);
    const float sway = on ? sinf(wrap(w->now, TAU_F / 3.2) * 3.2f) : 0, beat = level;
    render_add_brick(r, SCREEN_C + 16 * sway, 232 - beat * 16, 5, beat * .12f, .1f * sway, 0,
                     on ? FACE_HAPPY : FACE_BLINK, w->color, 0, 0);
    /* a loaded song's long title takes the next size down rather than being cut */
    const int title_font = text_width(FONT_TITLE, song.name) > 310 ? FONT_MID : FONT_TITLE;
    text_within(r, title_font, song.name, 310, SCREEN_C, 272, 0xFFFFFF);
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
    arc(r, SCREEN_C, SCREEN_C, 202, a0, a0 + span * c->bright / 100, 34, 0xFFDA6B, 1);
    if (c->volume > 0) arc(r, SCREEN_C, SCREEN_C, 202, b - 2 * b * c->volume / 100, b, 34, 0x80CDFF, 1);
    if (c->battery >= 0) {
        char s[16];
        snprintf(s, sizeof s, "%d%%", c->battery);
        text(r, FONT_BIG, s, SCREEN_C, 92, 0xFFFFFF);
        const unsigned flags = w->power.flags;
        const char *says = flags & CHARGE_FULL ? "Full" : flags & CHARGE_CHARGING ? "Charging" : "Battery";
        text(r, FONT_SMALL, says, SCREEN_C, 128, flags & (CHARGE_FULL | CHARGE_CHARGING) ? MINT : 0x9A9AA4);
    }
    bool lit;
    const char *wifi = netview_pill(&w->net.v, &lit);
    pill(r, SCREEN_C, CONTROLS_WIFI_Y, 180, 54, lit ? 0x7AEBCC : 0x2B2C33, 1);
    text(r, FONT_MID, wifi, SCREEN_C, CONTROLS_WIFI_Y + 1, lit ? 0x0C0C10 : 0xFFFFFF);
    pill(r, SCREEN_C, CONTROLS_QUIET_Y, 180, 54, c->quiet ? 0xBC9AFA : 0x2B2C33, 1);
    text(r, FONT_MID, c->quiet ? "Quiet on" : "Quiet off", SCREEN_C, CONTROLS_QUIET_Y + 1, c->quiet ? 0x0C0C10 : 0xFFFFFF);
    const char *universe = linkview_pill(w, &lit);
    if (universe) {
        pill(r, SCREEN_C, CONTROLS_LINK_Y, 240, 54, lit ? 0x7AEBCC : 0x2B2C33, 1);
        text(r, FONT_MID, universe, SCREEN_C, CONTROLS_LINK_Y + 1, lit ? 0x0C0C10 : 0xFFFFFF);
    }
}

/* the two empty tracks, their signs and the hint: they never move, so they are painted once */
static void static_controls(render_t *r)
{
    arc(r, SCREEN_C, SCREEN_C, 202, TAU_F * .36f, TAU_F * .64f, 34, 0x26272D, 1);
    arc(r, SCREEN_C, SCREEN_C, 202, -TAU_F * .14f, TAU_F * .14f, 34, 0x26272D, 1);
    disc(r, 94, SCREEN_C, 9, 0xFFDA6B, 1);
    for (int i = 0; i < 8; i++) {
        const float a = i * TAU_F / 8;
        disc(r, 94 + cosf(a) * 18, SCREEN_C + sinf(a) * 18, 3, 0xFFDA6B, 1);
    }
    render_add_rect(r, 358, SCREEN_C - 6, 9, 12, 0x80CDFF, 1);
    triangle(r, 364, SCREEN_C, 379, SCREEN_C - 14, 379, SCREEN_C + 14, 0x80CDFF);
    text(r, FONT_SMALL, "Swipe up to close", SCREEN_C, 406, 0x9A9AA4);
}

/* ---------------------------------------------------------------- which of them */

void apps_build_static(render_t *r, const world_t *w)
{
    switch (w->view) {
    case VIEW_BALANCE:
    {
        /* rings at 2, 5, 10 and 20 degrees, the last three numbered, and one at the rim */
        static const struct { int deg; const char *says; } mark[4] = { { 2, "2" }, { 5, "5" }, { 10, "10" }, { 20, "20" } };
        for (int i = 0; i < 4; i++) {
            const float radius = bal_reach((float)mark[i].deg);
            arc(r, SCREEN_C, SCREEN_C, radius, 0, TAU_F, 2, 0x7AEBCC, .36f - i * .05f);
            if (i)          /* the innermost ring is under the ball: its number would be too */
                text(r, FONT_SMALL, mark[i].says, SCREEN_C + radius + 14, SCREEN_C - 12, 0x5FB9A2);
        }
        arc(r, SCREEN_C, SCREEN_C, BAL_EDGE, 0, TAU_F, 2, 0x7AEBCC, .14f);
    }
        break;
    case VIEW_CALC:
        for (int i = 0; i < 16; i++) calc_key(r, w, i, 31);
        break;
    case VIEW_FOCUS:
        arc(r, SCREEN_C, SCREEN_C, 204, 0, TAU_F, 26, 0x3B1510, 1);
        for (int i = 0; i < 12; i++) {
            const float a = TAU_F * i / 12;
            if (i % 3) disc(r, SCREEN_C + cosf(a) * 168, SCREEN_C + sinf(a) * 168, 3, 0xD18D7D, 1);
        }
        disc(r, SCREEN_C, SCREEN_C - 168, 5, 0xFFB9A8, 1);
        text(r, FONT_SMALL, "15", SCREEN_C + 166, SCREEN_C, 0xFFB9A8);
        text(r, FONT_SMALL, "30", SCREEN_C, SCREEN_C + 166, 0xFFB9A8);
        text(r, FONT_SMALL, "45", SCREEN_C - 166, SCREEN_C, 0xFFB9A8);
        break;
    case VIEW_DRAW: static_draw(r, w); break;
    case VIEW_BUBBLES: static_bubbles(r, w); break;
    case VIEW_CONTROLS: static_controls(r); break;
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
    case VIEW_SPINNER: build_spinner(r, w); break;
    case VIEW_BUBBLES: build_bubbles(r, w); break;
    case VIEW_CONTROLS: build_controls(r, w); break;
    case VIEW_SETUP: net_build(r, w); break;
    case VIEW_LINK: link_build(r, w); break;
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

uint16_t apps_bg_color(const world_t *w)
{
    uint32_t color = 0;
    if (w->view == VIEW_BALANCE) color = 0x04110F;
    if (w->view == VIEW_MUSIC) color = 0x07070B;     /* stays grey after rounding */
    if (w->view == VIEW_FOCUS) color = 0x140504;
    if (w->view == VIEW_BUBBLES) color = 0x071A26;
    if (w->view == VIEW_DRAW && w->app.draw.live) color = 0x10243A;
    return rgb565(color);
}

/* four cells of the drawing read as one word: only ever at an address that is a multiple of four */
typedef uint32_t __attribute__((may_alias)) four_t;

/* The first column from x to last with ink in it, or past last. Most of a page is empty, and in the
   slow memory: once on a word's edge, four cells are looked at in one read. */
static inline int next_ink(const uint8_t *cells, int x, int last)
{
    while (x <= last && ((uintptr_t)(cells + x) & 3)) {
        if (cells[x]) return x;
        x++;
    }
    while (x + 3 <= last) {
        if (*(const four_t *)(cells + x)) break;
        x += 4;
    }
    while (x <= last && !cells[x]) x++;
    return x;
}

bool apps_has_ink(const world_t *w, int y, int x0, int x1)
{
    if (w->view != VIEW_DRAW || w->app.draw.live || !w->app.ink.px) return false;
    return next_ink(&w->app.ink.px[y * INK_PX], x0, x1) <= x1;
}

void apps_add_ink(const world_t *w, uint16_t *row, int y, int x0, int x1)
{
    uint16_t ink[INK_COLORS + 1];
    for (int i = 0; i < INK_COLORS; i++) ink[i + 1] = rgb565(INK[i]);
    ink[INK_COLORS] = rgb565(0x397942);     /* the soft green: 55 parts in 100 over black */
    const uint8_t *cells = &w->app.ink.px[y * INK_PX];
    for (int x = next_ink(cells, x0, x1); x <= x1; x = next_ink(cells, x + 1, x1)) row[x] = ink[cells[x]];
}

/* ---------------------------------------------------------------- painting */

/*
 * A piece of a ring. Each row looks only where the ring is, outside its hole, and the pixels in
 * the middle of the band are its colour without a square root.
 */
static void paint_arc(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float cx = op->a / 4.0f, cy = op->b / 4.0f, rad = op->c / 4.0f, half = op->dx / 2.0f;
    const float a0 = op->d / 1000.0f, span = op->e / 1000.0f;
    const bool full = span > TAU_F - .002f;
    /* which side of each end a point is on, without working out its angle */
    const float ux = cosf(a0), uy = sinf(a0), vx = cosf(a0 + span), vy = sinf(a0 + span);
    const float outer = rad + half + .5f, inner = maxf(0, rad - half - .5f);
    /* wholly covered from here to here, squared; a hair to spare */
    const float deep = maxf(0, rad - half + .51f), shallow = rad + half - .51f;
    const float core_lo = deep * deep, core_hi = shallow > 0 ? shallow * shallow : -1;
    for (int y = c.y0; y <= c.y1; y++) {
        const float py = y + .5f - cy, out2 = outer * outer - py * py;
        if (out2 <= 0) continue;
        const float reach = out2 * one_over_root(out2);
        int from = (int)(cx - reach) - 1, to = (int)(cx + reach) + 1;
        if (from < c.x0) from = c.x0;
        if (to > c.x1) to = c.x1;
        /* the columns of this row that lie in the hole */
        int hole_from = to + 1, hole_to = to;
        const float in2 = inner * inner - py * py;
        if (in2 > 4) {
            const float gap = in2 * one_over_root(in2);
            hole_from = (int)(cx - gap) + 2;
            hole_to = (int)(cx + gap) - 2;
        }
        uint16_t *row = &fb[y * SCREEN_PX];
        for (int x = from; x <= to; x++) {
            if (x >= hole_from && x <= hole_to) {
                x = hole_to;
                continue;
            }
            const float px = x + .5f - cx, d2 = px * px + py * py;
            float cover = 0;
            const bool between = full || (span <= TAU_F / 2
                                          ? ux * py - uy * px >= 0 && vx * py - vy * px < 0
                                          : ux * py - uy * px >= 0 || vx * py - vy * px < 0);
            if (between) {
                if (d2 >= core_lo && d2 <= core_hi && d2 > inner * inner) {
                    blend(&row[x], op->rgb, op->alpha);
                    continue;
                }
                if (d2 >= outer * outer || d2 <= inner * inner) continue;
                cover = clamp01(half + .5f - fabsf(d2 * one_over_root(d2) - rad));
            } else {
                for (int end = 0; end < 2; end++) {
                    if (!(op->color >> end & 1)) continue;
                    const float ex = px - (end ? vx : ux) * rad, ey = py - (end ? vy : uy) * rad;
                    const float e2 = ex * ex + ey * ey;
                    if (e2 < (half + .5f) * (half + .5f)) cover = maxf(cover, clamp01(half + .5f - sqrtf(e2)));
                }
            }
            if (cover > 0) blend(&row[x], op->rgb, (int)(op->alpha * cover));
        }
    }
}

static void paint_pill(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float rad = op->d / 2.0f, straight = maxf(0, op->c / 2.0f - rad);
    for (int y = c.y0; y <= c.y1; y++) {
        const float ey = y + .5f - op->b, deep = rad - .51f, q = deep > 0 ? deep * deep - ey * ey : 0;
        /* the columns this row is wholly inside the pill */
        int whole = c.x1 + 1, last = c.x1;
        if (q > 0) {
            const float reach = straight + sqrtf(q);
            whole = iceil(op->a - reach - .5f);
            last = ifloor(op->a + reach - .5f);
            if (whole < c.x0) whole = c.x0;
            if (last > c.x1) last = c.x1;
        }
        uint16_t *row = &fb[y * SCREEN_PX];
        for (int x = c.x0; x <= c.x1; x++) {
            if (x == whole && last >= whole) {
                blend_run(&row[x], last - x + 1, op->rgb, op->alpha);
                x = last;
                continue;
            }
            const float ex = maxf(0, fabsf(x + .5f - op->a) - straight);
            const float cover = clamp01(rad + .5f - sqrtf(ex * ex + ey * ey));
            if (cover > 0) blend(&row[x], op->rgb, (int)(op->alpha * cover));
        }
    }
}

/* a letter of brick_caption.h: four bits a pixel */
static void paint_caption_glyph(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const cap_glyph_t *g = &CAP_GLYPH[op->color];
    const uint8_t *a = CAP_ALPHA + g->at;
    if (c.x0 < op->a) c.x0 = op->a;
    if (c.y0 < op->b) c.y0 = op->b;
    if (c.x1 > op->a + g->w - 1) c.x1 = (int16_t)(op->a + g->w - 1);
    if (c.y1 > op->b + g->h - 1) c.y1 = (int16_t)(op->b + g->h - 1);
    for (int y = c.y0; y <= c.y1; y++) {
        uint16_t *row = &fb[y * SCREEN_PX];
        for (int x = c.x0; x <= c.x1; x++) {
            const int i = (y - op->b) * g->w + x - op->a;
            blend(&row[x], op->rgb, (a[i >> 1] >> (i & 1 ? 4 : 0) & 15) * 17);
        }
    }
}

static void paint_glyph(uint16_t *fb, const render_op_t *op, rect_t c)
{
    if (op->face == FACE_CAPTION) {
        paint_caption_glyph(fb, op, c);
        return;
    }
    const ui_font_t *f = &UI_FONT[op->face];
    const ui_glyph_t *g = &f->glyph[op->color];
    const uint8_t *a = f->alpha + g->at;
    if (c.x0 < op->a) c.x0 = op->a;
    if (c.y0 < op->b) c.y0 = op->b;
    if (c.x1 > op->a + g->w - 1) c.x1 = (int16_t)(op->a + g->w - 1);
    if (c.y1 > op->b + g->h - 1) c.y1 = (int16_t)(op->b + g->h - 1);
    for (int y = c.y0; y <= c.y1; y++) {
        uint16_t *row = &fb[y * SCREEN_PX];
        for (int x = c.x0; x <= c.x1; x++) blend(&row[x], op->rgb, a[(y - op->b) * g->w + x - op->a]);
    }
}

/* a moving icon: the nearest pixel, in whole numbers */
static void paint_sprite_moving(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const ui_sprite_t *s = &UI_SPRITE[op->face];
    const int size = op->c / 4, left = op->a / 4 - size / 2, top = op->b / 4 - size / 2;
    if (size < 1) return;
    const int32_t step = ((int32_t)s->size << 16) / size;      /* in 65536ths of a source pixel */
    for (int y = c.y0; y <= c.y1; y++) {
        const int j = ((y - top) * step + step / 2) >> 16;
        if (y < top || j >= s->size) continue;
        const uint16_t *rgb = s->rgb + j * s->size;
        const uint8_t *alpha = s->alpha + j * s->size;
        int x = c.x0 > left ? c.x0 : left;
        for (int32_t u = (x - left) * step + step / 2; x <= c.x1 && u >> 16 < s->size; x++, u += step) {
            const int i = u >> 16;
            if (alpha[i] == 255) fb[y * SCREEN_PX + x] = rgb[i];
            else if (alpha[i]) blend(&fb[y * SCREEN_PX + x], rgb[i], alpha[i]);
        }
    }
}

/* smoothed between the four nearest pixels, each counting only as much as it is solid */
static void paint_sprite(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const ui_sprite_t *s = &UI_SPRITE[op->face];
    const float size = op->c / 4.0f, left = op->a / 4.0f - size / 2, top = op->b / 4.0f - size / 2;
    if (size < 1) return;
    /* its own size on whole pixels: nothing to smooth, a plain copy */
    if (op->c == s->size * 4 && !((op->a - op->c / 2) & 3) && !((op->b - op->c / 2) & 3)) {
        const int x0 = (op->a - op->c / 2) / 4, y0 = (op->b - op->c / 2) / 4;
        const int from = c.x0 > x0 ? c.x0 : x0, to = c.x1 < x0 + s->size - 1 ? c.x1 : x0 + s->size - 1;
        const int top_row = c.y0 > y0 ? c.y0 : y0, last = c.y1 < y0 + s->size - 1 ? c.y1 : y0 + s->size - 1;
        for (int y = top_row; y <= last; y++) {
            const int at = (y - y0) * s->size - x0;
            uint16_t *row = &fb[y * SCREEN_PX];
            for (int x = from; x <= to; x++) {
                const int a = s->alpha[at + x];
                if (a == 255 && op->alpha == 255) row[x] = s->rgb[at + x];
                else if (a >= 4) blend(&row[x], s->rgb[at + x], a * op->alpha / 255);
            }
        }
        return;
    }
    const float step = s->size / size;
    for (int y = c.y0; y <= c.y1; y++) {
        const float v = (y + .5f - top) * step - .5f;
        const int j = ifloor(v);
        const float fv = v - j;
        for (int x = c.x0; x <= c.x1; x++) {
            const float u = (x + .5f - left) * step - .5f;
            const int i = ifloor(u);
            const float fu = u - i;
            /* most of a picture is flat: four solid pixels of one colour need no mixing */
            if (i >= 0 && j >= 0 && i < s->size - 1 && j < s->size - 1) {
                const uint8_t *a0 = s->alpha + j * s->size + i, *a1 = a0 + s->size;
                const uint16_t *p0 = s->rgb + j * s->size + i, *p1 = p0 + s->size;
                if ((a0[0] & a0[1] & a1[0] & a1[1]) == 255 && p0[0] == p0[1] && p0[0] == p1[0] && p0[0] == p1[1]) {
                    blend(&fb[y * SCREEN_PX + x], p0[0], op->alpha);
                    continue;
                }
                if (!(a0[0] | a0[1] | a1[0] | a1[1])) continue;
            }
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

/*
 * The spinner is flat colour, so rows are filled from edge to edge and only the edge pixels are
 * blended. A shape is a disc, or a bar (four corners); four lines through each row of pixels give
 * the cover at the edges. No square root per pixel, no turned picture.
 */
/* where the three weights are, for a turn given in SPIN_STEPS of a third */
static void spin_weights(int steps, float x[3], float y[3])
{
    const float a = (float)steps / SPIN_STEPS * (TAU_F / 3) - TAU_F / 4;
    for (int i = 0; i < 3; i++) {
        x[i] = SCREEN_C + cosf(a + i * TAU_F / 3) * SPIN_OUT;
        y[i] = SCREEN_C + sinf(a + i * TAU_F / 3) * SPIN_OUT;
    }
}

/* `over` laid at strength a on `under` laid at the same strength, as one colour to lay at *strength */
static uint16_t two_as_one(uint32_t under, uint32_t over, int a, int *strength)
{
    const int both = 255 - (255 - a) * (255 - a) / 255;
    uint32_t out = 0;
    for (int shift = 0; both && shift < 24; shift += 8) {
        const int u = under >> shift & 0xFF, o = over >> shift & 0xFF;
        out |= (uint32_t)((o * a + u * a * (255 - a) / 255 + both / 2) / both) << shift;
    }
    *strength = both;
    return rgb565(out);
}

/* Going too fast to see: rings, each as strong as the share of its circle the arms and weights fill. */
#define BLUR_RINGS ((SPIN_OUT + SPIN_WEIGHT - SPIN_HUB + 7) / 8)

static void blur_shares(float *share)
{
    static float kept[BLUR_RINGS];
    static bool done;
    for (int i = 0; !done && i < BLUR_RINGS; i++) {
        const float mid = SPIN_HUB + i * 8 + 4.0f;
        /* half the angle one weight, or its arm, takes up at this distance */
        float half = 0;
        const float u = (mid * mid + (float)SPIN_OUT * SPIN_OUT - (float)SPIN_WEIGHT * SPIN_WEIGHT) / (2 * mid * SPIN_OUT);
        if (u < 1) half = acosf(fmaxf(-1, u));
        if (mid < SPIN_OUT) half = fmaxf(half, asinf(fminf(1, SPIN_ARM / 2.0f / mid)));
        float s = fminf(1, half * 3 / (TAU_F / 2));
        const float v = (mid * mid + (float)SPIN_OUT * SPIN_OUT - (float)SPIN_HOLE * SPIN_HOLE) / (2 * mid * SPIN_OUT);
        if (v < 1) s -= .6f * fminf(1, acosf(fmaxf(-1, v)) * 3 / (TAU_F / 2));
        kept[i] = fmaxf(0, s);
    }
    done = true;
    memcpy(share, kept, sizeof kept);
}

#define BLUR_REACH (SPIN_HUB + BLUR_RINGS * 8)
_Static_assert(BLUR_REACH < 256 && SCREEN_PX == 2 * SCREEN_C, "the table of row ends is bytes, mirrored about the middle");

_Static_assert(sizeof BLUR_END == BLUR_REACH * (BLUR_RINGS + 1) && SPIN_HUB == 44,
               "blur_rows.h was worked out for other sizes");

void apps_blur_span(int *in, int *out)
{
    *in = SPIN_HUB - 1;
    *out = BLUR_REACH + 1;
}

/* what each ring of the blur comes to on the black under it, at this strength; black if it shows nothing */
static void blur_tints(int color, int strength, uint16_t tint[BLUR_RINGS])
{
    const uint16_t body = rgb565(BRICK_PAL[color][3]);
    float share[BLUR_RINGS];
    blur_shares(share);
    for (int ring = 0; ring < BLUR_RINGS; ring++) {
        tint[ring] = 0;
        const int alpha = (int)(strength * share[ring]);
        if (alpha >= 4) blend(&tint[ring], body, alpha);
    }
}

/*
 * The rings as colours along a row: the ring ends where the colour changes, nearest the middle
 * first, and the colour before, between and after them.
 */
typedef struct {
    uint8_t cuts, cut[BLUR_RINGS + 1];
    uint16_t color[BLUR_RINGS + 2];
} rings_t;

static void rings_of(rings_t *r, const uint16_t tint[BLUR_RINGS])
{
    r->cuts = 0;
    r->color[0] = 0;
    for (int end = 0; end <= BLUR_RINGS; end++) {
        const uint16_t outside = end < BLUR_RINGS ? tint[end] : 0;
        if (outside == r->color[r->cuts]) continue;
        r->cut[r->cuts] = (uint8_t)end;
        r->color[++r->cuts] = outside;
    }
}

/* how many of a row's colour changes lie at or inside d pixels from the middle */
static inline int ring_at(const rings_t *r, const uint8_t *end, int d)
{
    int lo = 0, hi = r->cuts;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (d >= end[r->cut[mid]]) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* the columns [from, to] of a row, a colour at a time */
static void fill_rings(uint16_t *row, int from, int to, const uint8_t *end, const rings_t *r)
{
    if (from < SCREEN_C) {
        int k = ring_at(r, end, SCREEN_C - 1 - from);
        while (from <= to && from < SCREEN_C) {      /* towards the middle */
            int last = SCREEN_C - 1 - (k ? end[r->cut[k - 1]] : 0);
            if (last > to) last = to;
            fill_run(&row[from], last - from + 1, r->color[k]);
            from = last + 1;
            k--;
        }
    }
    if (from > to) return;
    int k = ring_at(r, end, from - SCREEN_C);
    while (from <= to) {                            /* and away from it */
        int last = k < r->cuts ? SCREEN_C + end[r->cut[k]] - 1 : to;
        if (last > to) last = to;
        fill_run(&row[from], last - from + 1, r->color[k]);
        from = last + 1;
        k++;
    }
}

/*
 * The arms are painted as rows of spans. Each shape gives, for every pixel row, where it begins and
 * ends along two sample lines, a quarter and three quarters of the way down; the pixels inside both
 * are filled in one run and only those at the ends are worked out singly.
 */
typedef struct { int32_t l0, r0, l1, r1; } span_t;      /* in 256ths of a pixel; l == r: nothing */

/* a side of an arm: the rows it is crossed by, and its x there */
typedef struct { float top, bottom, x, run; } side_t;
typedef struct { side_t side[4]; float top, bottom, west, east; } bar_t;

static bar_t bar_shape(float x1, float y1, float half)
{
    const float x0 = SCREEN_C, y0 = SCREEN_C;
    const float len = hypotf(x1 - x0, y1 - y0), nx = -(y1 - y0) / len * half, ny = (x1 - x0) / len * half;
    const float px[4] = { x0 + nx, x1 + nx, x1 - nx, x0 - nx }, py[4] = { y0 + ny, y1 + ny, y1 - ny, y0 - ny };
    bar_t b = { .top = 1e9f, .bottom = -1e9f, .west = 1e9f, .east = -1e9f };
    for (int i = 0; i < 4; i++) {
        const int j = (i + 1) & 3, upper = py[i] <= py[j] ? i : j;
        const float rise = py[j] - py[i];
        /* a level side is never crossed: its top is its bottom */
        b.side[i] = (side_t){ minf(py[i], py[j]), maxf(py[i], py[j]), px[upper], rise != 0 ? (px[j] - px[i]) / rise : 0 };
        b.top = minf(b.top, py[i]);
        b.bottom = maxf(b.bottom, py[i]);
        b.west = minf(b.west, px[i]);
        b.east = maxf(b.east, px[i]);
    }
    return b;
}

static void bar_rows(const bar_t *b, int y, int n, span_t *out)
{
    /* side by side rather than row by row, so that each row does not try all four */
    float lo[2 * STRIP_LINES], hi[2 * STRIP_LINES];
    for (int i = 0; i < 2 * n; i++) {
        lo[i] = 1e9f;
        hi[i] = -1e9f;
    }
    for (int e = 0; e < 4; e++) {
        const side_t *s = &b->side[e];
        /* line i lies at y + .25 + i / 2: the lines in [top, bottom) */
        int i = iceil((s->top - y - .25f) * 2), end = iceil((s->bottom - y - .25f) * 2);
        if (i < 0) i = 0;
        if (end > 2 * n) end = 2 * n;
        /* by the line's number on the glass, so that a row comes out the same whichever strip it is in */
        const float base = s->x + (.25f - s->top) * s->run, step = .5f * s->run;
        for (; i < end; i++) {
            const float x = base + (float)(2 * y + i) * step;
            if (x < lo[i]) lo[i] = x;
            if (x > hi[i]) hi[i] = x;
        }
    }
    for (int i = 0; i < n; i++) {
        const bool one = hi[2 * i] > lo[2 * i], two = hi[2 * i + 1] > lo[2 * i + 1];
        out[i] = (span_t){ one ? (int32_t)(lo[2 * i] * 256) : 0, one ? (int32_t)(hi[2 * i] * 256) : 0,
                           two ? (int32_t)(lo[2 * i + 1] * 256) : 0, two ? (int32_t)(hi[2 * i + 1] * 256) : 0 };
    }
}

static void disc_rows(float cx, float cy, float r, int y, int n, span_t *out)
{
    for (int i = 0; i < n; i++) {
        int32_t at[4];
        for (int k = 0; k < 2; k++) {
            const float dy = y + i + .25f + .5f * k - cy, d2 = r * r - dy * dy;
            const float half = d2 > 0 ? d2 * one_over_root(d2) : 0;
            at[2 * k] = d2 > 0 ? (int32_t)((cx - half) * 256) : 0;
            at[2 * k + 1] = d2 > 0 ? (int32_t)((cx + half) * 256) : 0;
        }
        out[i] = (span_t){ at[0], at[1], at[2], at[3] };
    }
}

/*
 * What a shape is painted with. Sharp, one colour. While it fades into the blur, what it comes to
 * over each ring of the blur, worked out beforehand and filled in: nothing is read back, and where
 * two parts of the arms lie on each other the upper one shows, once.
 */
typedef struct {
    uint16_t color;
    uint8_t alpha;
    bool fading;
    rings_t over;
} coat_t;

static inline void coat_run(uint16_t *row, int from, int to, const coat_t *p, const uint8_t *end)
{
    if (from > to) return;
    if (p->fading) fill_rings(row, from, to, end, &p->over);
    else fill_run(&row[from], to - from + 1, p->color);
}

/*
 * One shape, rows y to y + n - 1. The pixels wholly inside `over`, which is painted on top of it
 * afterwards, are left to that: a shape and the smaller one inside it are a rim and a middle.
 */
static void coat_rows(uint16_t *fb, rect_t c, int y, int n, const span_t *shape, const span_t *over,
                      const coat_t *p)
{
    static const uint8_t none[BLUR_RINGS + 1];
    for (int i = 0; i < n; i++) {
        const span_t s = shape[i];
        const bool a = s.r0 > s.l0, b = s.r1 > s.l1;
        if (!a && !b) continue;
        const int32_t lo = !b || (a && s.l0 < s.l1) ? s.l0 : s.l1, hi = !b || (a && s.r0 > s.r1) ? s.r0 : s.r1;
        int from = lo >> 8, to = (hi - 1) >> 8;
        if (from < c.x0) from = c.x0;
        if (to > c.x1) to = c.x1;
        if (from > to) continue;
        /* the pixels inside on both lines, none when full_from > full_to */
        int full_from = to + 1, full_to = to;
        if (a && b) {
            const int f = ((s.l0 > s.l1 ? s.l0 : s.l1) + 255) >> 8, t = ((s.r0 < s.r1 ? s.r0 : s.r1) >> 8) - 1;
            if (f <= t) {
                full_from = f;
                full_to = t;
            }
        }
        int skip_from = to + 1, skip_to = to;
        if (over && over[i].r0 > over[i].l0 && over[i].r1 > over[i].l1) {
            const span_t o = over[i];
            const int f = ((o.l0 > o.l1 ? o.l0 : o.l1) + 255) >> 8, t = ((o.r0 < o.r1 ? o.r0 : o.r1) >> 8) - 1;
            if (f <= t) {
                skip_from = f;
                skip_to = t;
            }
        }
        const int row_y = y + i, k = row_y >= SCREEN_C ? row_y - SCREEN_C : SCREEN_C - 1 - row_y;
        const uint8_t *const end = k < BLUR_REACH ? BLUR_END[k] : none;
        uint16_t *const row = &fb[row_y * SCREEN_PX];

        const int solid_from = full_from > from ? full_from : from, solid_to = full_to < to ? full_to : to;
        if (solid_from <= solid_to) {
            coat_run(row, solid_from, skip_from - 1 < solid_to ? skip_from - 1 : solid_to, p, end);
            coat_run(row, skip_to + 1 > solid_from ? skip_to + 1 : solid_from, solid_to, p, end);
        }
        for (int x = from; x <= to; x++) {
            if (x >= skip_from && x <= skip_to) {
                x = skip_to;
                continue;
            }
            if (x >= solid_from && x <= solid_to) {
                x = solid_to;
                continue;
            }
            const int32_t left = x << 8, right = left + 256;
            const int32_t one = (s.r0 < right ? s.r0 : right) - (s.l0 > left ? s.l0 : left);
            const int32_t two = (s.r1 < right ? s.r1 : right) - (s.l1 > left ? s.l1 : left);
            const int cover = (one > 0 ? (int)one : 0) + (two > 0 ? (int)two : 0);
            /* over what is there, fading or not: on the blur that comes to the same as the fill does */
            if (cover > 0) blend(&row[x], p->color, p->alpha * cover >> 9);
        }
    }
}

/* where the arms are at one turn: worked out once, then used for every area that holds some of them */
typedef struct {
    int16_t at;
    bool made;
    float x[3], y[3];
    bar_t arm[3], middle[3];
} arms_t;

/* the rows of [y0, y1] that reach from `top` to `bottom`, if any of [west, east] is in the area */
static int rows_of(rect_t c, int y0, int y1, float top, float bottom, float west, float east, int *y)
{
    if (east < c.x0 || west > c.x1 + 1) return 0;
    const int from = ifloor(top) > y0 ? ifloor(top) : y0, to = iceil(bottom) < y1 ? iceil(bottom) : y1;
    *y = from;
    return to - from + 1 > 0 ? to - from + 1 : 0;
}

/* a shape's rows in the strip being painted: worked out once, for skipping and then for painting */
typedef struct {
    int y, n;
    span_t row[STRIP_LINES];
} rows_t;

/* one set for the arms and the hub: painting is done by one task, one shape at a time */
static rows_t s_rows[7];

static void bar_in(rows_t *out, const bar_t *b, rect_t c, int y0, int y1)
{
    out->n = rows_of(c, y0, y1, b->top, b->bottom, b->west, b->east, &out->y);
    if (out->n) bar_rows(b, out->y, out->n, out->row);
}

static void disc_in(rows_t *out, float cx, float cy, float r, rect_t c, int y0, int y1)
{
    out->n = rows_of(c, y0, y1, cy - r, cy + r, cx - r, cx + r, &out->y);
    if (out->n) disc_rows(cx, cy, r, out->y, out->n, out->row);
}

/* `within`, if any, is painted over it later; it is smaller, so its rows are among these */
static void coat(uint16_t *fb, rect_t c, const rows_t *shape, const rows_t *within, const coat_t *p)
{
    if (!shape->n) return;
    static const span_t nothing;
    span_t over[STRIP_LINES];
    if (within) {
        for (int i = 0; i < shape->n; i++) {
            const int j = shape->y + i - within->y;
            over[i] = j >= 0 && j < within->n ? within->row[j] : nothing;
        }
    }
    coat_rows(fb, c, shape->y, shape->n, shape->row, within ? over : NULL, p);
}

/* `color` as a shape wears it at this strength */
static void coat_of(coat_t *p, uint16_t color, int strength, const uint16_t tint[BLUR_RINGS])
{
    p->color = color;
    p->alpha = (uint8_t)strength;
    p->fading = strength < 252;
    if (!p->fading) return;
    uint16_t mixed[BLUR_RINGS], black = 0;
    for (int ring = 0; ring < BLUR_RINGS; ring++) {
        mixed[ring] = tint[ring];
        blend(&mixed[ring], color, strength);
    }
    blend(&black, color, strength);
    /* inside the rings and outside them it lies on black */
    p->over.cuts = 0;
    p->over.color[0] = black;
    for (int end = 0; end <= BLUR_RINGS; end++) {
        const uint16_t outside = end < BLUR_RINGS ? mixed[end] : black;
        if (outside == p->over.color[p->over.cuts]) continue;
        p->over.cut[p->over.cuts] = (uint8_t)end;
        p->over.color[++p->over.cuts] = outside;
    }
}

/*
 * Three arms with a weight at each end: rims first, then what is inside them, then the holes. The
 * spinner is painted into many small areas of a frame, so its shapes are worked out once a turn.
 */
static void paint_spin(uint16_t *fb, const render_op_t *op, rect_t c)
{
    static arms_t arms;
    if (!arms.made || arms.at != op->a) {
        arms.made = true;
        arms.at = op->a;
        spin_weights(op->a, arms.x, arms.y);
        for (int i = 0; i < 3; i++) {
            arms.arm[i] = bar_shape(arms.x[i], arms.y[i], SPIN_ARM / 2.0f);
            arms.middle[i] = bar_shape(arms.x[i], arms.y[i], SPIN_ARM / 2.0f - SPIN_EDGE);
        }
    }
    static struct {
        bool made;
        uint8_t color, alpha;
        int16_t blurred;
        coat_t edge, body, dark;
    } k;
    if (!k.made || k.color != op->color || k.alpha != op->alpha || k.blurred != op->b) {
        k.made = true;
        k.color = op->color;
        k.blurred = op->b;
        k.alpha = op->alpha;
        const uint32_t *pal = BRICK_PAL[op->color];
        /* fading into the blur, a middle and its rim are laid in one go */
        int strength = op->alpha, hole_strength = op->alpha;
        uint16_t body = rgb565(pal[3]), dark = rgb565(0x08080A);
        uint16_t tint[BLUR_RINGS];
        if (op->alpha < 252) {
            body = two_as_one(pal[0], pal[3], op->alpha, &strength);
            dark = two_as_one(pal[0], 0x08080A, op->alpha, &hole_strength);
            blur_tints(op->color, op->b, tint);     /* what is under them */
        }
        coat_of(&k.edge, rgb565(pal[0]), op->alpha, tint);
        coat_of(&k.body, body, strength, tint);
        coat_of(&k.dark, dark, hole_strength, tint);
    }

    rows_t *const middle = &s_rows[0], *const inside = &s_rows[3], *const rim = &s_rows[6];
    for (int y0 = c.y0; y0 <= c.y1; y0 += STRIP_LINES) {
        const int y1 = y0 + STRIP_LINES - 1 < c.y1 ? y0 + STRIP_LINES - 1 : c.y1;
        for (int i = 0; i < 3; i++) {
            bar_in(rim, &arms.arm[i], c, y0, y1);
            bar_in(&middle[i], &arms.middle[i], c, y0, y1);
            coat(fb, c, rim, &middle[i], &k.edge);
            disc_in(rim, arms.x[i], arms.y[i], SPIN_WEIGHT, c, y0, y1);
            disc_in(&inside[i], arms.x[i], arms.y[i], SPIN_WEIGHT - SPIN_EDGE, c, y0, y1);
            coat(fb, c, rim, &inside[i], &k.edge);
        }
        for (int i = 0; i < 3; i++) {
            coat(fb, c, &middle[i], NULL, &k.body);
            coat(fb, c, &inside[i], NULL, &k.body);
        }
        for (int i = 0; i < 3; i++) {
            rows_t *const hole = &middle[0];     /* all the arm interiors have been painted */
            disc_in(rim, arms.x[i], arms.y[i], SPIN_HOLE + SPIN_EDGE, c, y0, y1);
            disc_in(hole, arms.x[i], arms.y[i], SPIN_HOLE, c, y0, y1);
            coat(fb, c, rim, hole, &k.edge);
            coat(fb, c, hole, NULL, &k.dark);
        }
    }
}

/* the round middle: a rim and a dark face, painted as the arms are and much quicker than two ellipses */
static void paint_hub(uint16_t *fb, const render_op_t *op, rect_t c)
{
    rows_t *const rim = &s_rows[0], *const face = &s_rows[1];
    const coat_t edge = { .color = op->rgb, .alpha = 255 }, dark = { .color = rgb565(0x17171C), .alpha = 255 };
    for (int y0 = c.y0; y0 <= c.y1; y0 += STRIP_LINES) {
        const int y1 = y0 + STRIP_LINES - 1 < c.y1 ? y0 + STRIP_LINES - 1 : c.y1;
        disc_in(rim, SCREEN_C, SCREEN_C, SPIN_HUB, c, y0, y1);
        disc_in(face, SCREEN_C, SCREEN_C, SPIN_HUB - SPIN_EDGE, c, y0, y1);
        coat(fb, c, rim, face, &edge);
        coat(fb, c, face, NULL, &dark);
    }
}

static void paint_blur(uint16_t *fb, const render_op_t *op, rect_t c)
{
    /* Every piece, and often many frames, sees the same strength of blur. */
    static rings_t rings;
    static uint8_t color, strength;
    if (color != op->color || strength != op->alpha) {
        uint16_t tint[BLUR_RINGS];
        color = op->color;
        strength = op->alpha;
        blur_tints(color, strength, tint);
        rings_of(&rings, tint);
    }
    const int y0 = SCREEN_C - BLUR_REACH > c.y0 ? SCREEN_C - BLUR_REACH : c.y0;
    const int y1 = SCREEN_C + BLUR_REACH - 1 < c.y1 ? SCREEN_C + BLUR_REACH - 1 : c.y1;
    for (int y = y0; y <= y1; y++) {
        const uint8_t *const end = BLUR_END[y >= SCREEN_C ? y - SCREEN_C : SCREEN_C - 1 - y];
        /* The rings are first on black. Start with the ring at the piece's own left edge. */
        fill_rings(&fb[y * SCREEN_PX], c.x0, c.x1, end, &rings);
    }
}

/* The squares of the screen the spinner itself covers: much less than the box round it. */
void apps_spin_cover(const render_op_t *op, int tile, uint32_t *tiles, int rows)
{
    float x[3], y[3];
    spin_weights(op->a, x, y);
    const float spare = tile * .7072f + 1;      /* a square's middle to its corner */
    const float wr = SPIN_WEIGHT + spare, br = SPIN_ARM / 2.0f + spare, per = 1.0f / tile;
    for (int i = 0; i < 3; i++) {
        const float ax = x[i] - SCREEN_C, ay = y[i] - SCREEN_C, over = 1 / (ax * ax + ay * ay);
        /* only the squares round this arm: most of the screen holds none of it */
        int tx0 = ifloor((minf(SCREEN_C - br, x[i] - wr)) * per), tx1 = ifloor(maxf(SCREEN_C + br, x[i] + wr) * per);
        int ty0 = ifloor((minf(SCREEN_C - br, y[i] - wr)) * per), ty1 = ifloor(maxf(SCREEN_C + br, y[i] + wr) * per);
        if (tx0 < 0) tx0 = 0;
        if (ty0 < 0) ty0 = 0;
        if (tx1 > rows - 1) tx1 = rows - 1;
        if (ty1 > rows - 1) ty1 = rows - 1;
        for (int ty = ty0; ty <= ty1; ty++)
            for (int tx = tx0; tx <= tx1; tx++) {
                if (tiles[ty] >> tx & 1) continue;
                const float cx = tx * tile + tile / 2.0f, cy = ty * tile + tile / 2.0f;
                const float t = clamp01(((cx - SCREEN_C) * ax + (cy - SCREEN_C) * ay) * over);
                /* squared distances: a square root for every square of the screen is dear */
                const float wx = cx - x[i], wy = cy - y[i];
                const float bx = cx - SCREEN_C - t * ax, by = cy - SCREEN_C - t * ay;
                if (wx * wx + wy * wy < wr * wr || bx * bx + by * by < br * br) tiles[ty] |= 1u << tx;
            }
    }
}

/*
 * The drawing itself, scaled, squashed and leaning. A screen pixel takes the cell of the drawing that
 * its middle falls in. Most of a drawing is empty and the rest runs long in one pen, so each row is
 * done by runs of cells: two sums to find where a run starts and ends, not one for every pixel.
 */
typedef struct { float x, ly, lean, per, sx, half; } live_row_t;

/* where screen column dx lands, in cells across the drawing */
static inline float live_u(const live_row_t *l, int dx)
{
    /* Dividing is a call into a library on this chip, too dear to do freely. Times 1/sx is out by a
       hair at most, so only near the edge of a cell is it divided, to the same answer. */
    const float at = dx + .5f - l->x + l->lean * l->ly;
    float u = at * l->per + l->half;
    if (u < -1) return u;
    const float part = u - (int)u;
    if (part < .01f || part > .99f) u = at / l->sx + l->half;
    return u;
}

/* The first column from x0 that lands in cell k or beyond; end when there is none before it. */
static int live_from(const live_row_t *l, int k, int x0, int end)
{
    const float guess = (k - l->half) * l->sx + l->x - l->lean * l->ly - .5f;
    int dx = guess <= x0 ? x0 : guess >= end ? end : (int)guess;
    while (dx > x0 && live_u(l, dx - 1) >= k) dx--;
    while (dx < end && live_u(l, dx) < k) dx++;
    return dx;
}

static void paint_live(const render_t *r, uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float x = op->a / 4.0f, feet = op->b / 4.0f, sx = op->c / 1000.0f, sy = op->d / 1000.0f;
    const float lean = op->e / 1000.0f;
    if (!r->ink || sx <= 0 || sy <= 0) return;
    uint16_t ink[INK_COLORS + 1];
    for (int i = 0; i < INK_COLORS; i++) ink[i + 1] = rgb565(INK[i]);
    ink[INK_COLORS] = rgb565(0x41895B);     /* the soft green over the night behind */
    const int w = r->live_w, end = c.x1 + 1;
    live_row_t l = { .x = x, .lean = lean, .per = 1 / sx, .sx = sx, .half = w / 2.0f };
    for (int y = c.y0; y <= c.y1; y++) {
        const float ly = y + .5f - feet, v = ly / sy + r->live_h;
        if (v < 0 || v >= r->live_h) continue;
        const uint8_t *row = r->ink + (r->live_y + (int)v) * INK_PX + r->live_x;
        l.ly = ly;
        /* the cells this row of the area can reach, with one to spare each side */
        const float left = live_u(&l, c.x0) - 1, right = live_u(&l, c.x1) + 2;
        int k = left <= 0 ? 0 : left >= w ? w : (int)left;
        const int last = right <= 0 ? 0 : right >= w ? w : (int)right;
        int done = -1, done_at = 0;     /* where the run before ended, in cells and on the screen */
        while (k < last) {
            /* nothing drawn: four cells at a time */
            k = next_ink(row, k, last - 1);
            if (k >= last) break;
            const int p = row[k], from = k;
            const uint32_t same = p * 0x01010101u;
            while (k < last && row[k] == p && ((uintptr_t)(row + k) & 3)) k++;
            if (!((uintptr_t)(row + k) & 3))
                while (k + 4 <= last && *(const four_t *)(row + k) == same) k += 4;
            while (k < last && row[k] == p) k++;
            const int a = from == done ? done_at : live_from(&l, from, c.x0, end);
            const int b = live_from(&l, k, a, end);
            fill_run(&fb[y * SCREEN_PX + a], b - a, ink[p]);
            done = k, done_at = b;
            if (b >= end) break;
        }
    }
}

void apps_paint(const render_t *r, uint16_t *fb, const render_op_t *op, rect_t clip)
{
    switch (op->type) {
    case OP_ARC: paint_arc(fb, op, clip); break;
    case OP_PILL: paint_pill(fb, op, clip); break;
    case OP_GLYPH: paint_glyph(fb, op, clip); break;
    case OP_SPRITE:
        if (op->color) paint_sprite_moving(fb, op, clip);
        else paint_sprite(fb, op, clip);
        break;
    case OP_TRI: paint_triangle(fb, op, clip); break;
    case OP_SPIN: paint_spin(fb, op, clip); break;
    case OP_HUB: paint_hub(fb, op, clip); break;
    case OP_BLUR: paint_blur(fb, op, clip); break;
    case OP_LIVE: paint_live(r, fb, op, clip); break;
    default: break;
    }
}
