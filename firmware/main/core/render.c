#include "render.h"

#include <math.h>
#include <string.h>

#include "brick_text.h"
#include "stickers.h"
#include "render_int.h"
#include "wear.h"

/* which still picture: these, or an app's (apps_bg_key, from 1024 up) */
#define KEY_SKY 1             /* the game's sky */
#define KEY_BLACK 2
#define KEY_LIVING (1 << 20)  /* home's living picture, beyond every app's */

static uint8_t alpha8(float a) { return (uint8_t)(a <= 0 ? 0 : a >= 1 ? 255 : a * 255 + .5f); }

/* ---------------------------------------------------------------- building the list */

static void flush_still(render_t *r);

/* How far a new screen's opening circle is: 1 and more once it is open. */
static float wipe_so_far(const world_t *w) { return (float)((w->now - w->wipe_at) / .3); }

/* Eased gently enough that no one frame has to send much of the screen. */
static float wipe_radius(float u)
{
    const float e = u < 0 ? 0 : 1 - (1 - u) * (1 - u);
    return 20 + e * SCREEN_PX;
}

void render_add(render_t *r, render_op_t op, float x0, float y0, float x1, float y1)
{
    int bx0 = ifloor(x0) - 1, by0 = ifloor(y0) - 1;
    int bx1 = iceil(x1) + 1, by1 = iceil(y1) + 1;
    if (bx0 < 0) bx0 = 0;
    if (by0 < 0) by0 = 0;
    if (bx1 > SCREEN_PX - 1) bx1 = SCREEN_PX - 1;
    if (by1 > SCREEN_PX - 1) by1 = SCREEN_PX - 1;
    if (bx0 > bx1 || by0 > by1) return;
    if (r->nops[r->cur] >= MAX_OPS) {
        if (!r->still) {
            r->dropped++;
            return;
        }
        flush_still(r);
    }
    op.box = (rect_t){ (int16_t)bx0, (int16_t)by0, (int16_t)bx1, (int16_t)by1 };
    r->ops[r->cur][r->nops[r->cur]++] = op;
}

render_op_t render_op_new(int type, uint32_t color, float alpha)
{
    render_op_t op;
    memset(&op, 0, sizeof op);     /* padding too: ops are compared byte for byte */
    op.type = (uint8_t)type;
    op.alpha = alpha8(alpha);
    op.rgb = rgb565(color);
    return op;
}

void render_add_rect(render_t *r, float x, float y, float w, float h, uint32_t color, float alpha)
{
    render_op_t op = render_op_new(OP_RECT, color, alpha);
    op.a = (int16_t)q4(x);
    op.b = (int16_t)q4(y);
    op.c = (int16_t)q4(w);
    op.d = (int16_t)q4(h);
    render_add(r, op, x, y, x + w, y + h);
}

/* a 2 px wide line with round ends */
static void add_line(render_t *r, float x0, float y0, float x1, float y1, uint32_t color, float alpha)
{
    render_op_t op = render_op_new(OP_LINE, color, alpha);
    op.a = (int16_t)q4(x0);
    op.b = (int16_t)q4(y0);
    op.c = (int16_t)q4(x1);
    op.d = (int16_t)q4(y1);
    render_add(r, op, fminf(x0, x1) - 1, fminf(y0, y1) - 1, fmaxf(x0, x1) + 1, fmaxf(y0, y1) + 1);
}

void render_add_ellipse(render_t *r, int type, float cx, float cy, float rx, float ry, uint32_t color, float alpha)
{
    render_op_t op = render_op_new(type, color, alpha);
    op.a = (int16_t)q4(cx);
    op.b = (int16_t)q4(cy);
    op.c = (int16_t)q4(rx);
    op.d = (int16_t)q4(ry);
    render_add(r, op, cx - rx - 1, cy - ry - 1, cx + rx + 1, cy + ry + 1);
}

/* Fades change in 16 steps, so a slowly twinkling star is not resent every single frame. */
static float steps(float a) { return floorf(a * 16 + .5f) / 16; }

static float fract(double v) { return (float)(v - floor(v)); }

/* The stars, behind everything that moves. They stay out of the landmark and the moon. */
static void living_stars(render_t *r, const world_t *w)
{
    const living_t *s = &w->living.sky;
    const float dark = living_night(s);
    if ((s->weather != WX_CLEAR && s->weather != WX_CLOUDS) || dark <= .55f) return;
    for (int i = 1; i < 55; i++) {
        const int x = (int)(fract(i * .7548777) * SCREEN_PX), y = (int)(fract(i * .5698403) * 270);
        const float z = i % 7 ? 2.0f : 4.0f;
        if (living_covered(s, x, y) || living_under_words((float)x, (float)y, z, z)) continue;
        const float a = (dark - .55f) * 2.2f * (.35f + .6f * fabsf((float)sin(w->now * .8 + i * 1.7)));
        render_add_rect(r, (float)x, (float)y, z, z, 0xE6ECFF, steps(fminf(1, a)));
    }
}

/* a pixel z: two bars and the three squares of its slant */
static void add_z(render_t *r, float x, float y, float size, float alpha)
{
    const float wide = floorf(size * .5f), high = floorf(size * .6f), t = floorf(size / 8 + .5f);
    render_add_rect(r, x - wide / 2, y - high / 2, wide, t, 0xDFE4FF, alpha);
    render_add_rect(r, x - wide / 2, y + high / 2 - t, wide, t, 0xDFE4FF, alpha);
    for (int i = 0; i < 3; i++)
        render_add_rect(r, x + wide / 2 - t - (wide - t) * (i + .5f) / 3, y - high / 2 + t + (high - 2 * t) * i / 3,
                        t + 1, floorf((high - 2 * t) / 3 + 1), 0xDFE4FF, alpha);
}

/* The wheel by the river turns: its cabins go round. */
static void living_wheel(render_t *r, const world_t *w)
{
    const uint32_t colour = living_night(&w->living.sky) > .4f ? 0xFFD9E6 : 0xFFFFFF;
    for (int i = 0; i < 16; i++) {
        const float a = i * 3.14159265f / 8 + (float)fmod(w->now * .05, 6.28318531);
        render_add_ellipse(r, OP_ELLIPSE, 386 + cosf(a) * 64, 226 + sinf(a) * 64, 5, 5, colour, 1);
    }
}

/* Lanterns on their cords, swaying, on a Ramadan evening. */
static void living_lanterns(render_t *r, const world_t *w)
{
    static const struct { int16_t x, cord; float size; } LANTERN[4] = { { 92, 64, 1 }, { 150, 30, .8f },
                                                                        { 318, 30, .8f }, { 376, 64, 1 } };
    for (int i = 0; i < 4; i++) {
        const float z = LANTERN[i].size, drop = LANTERN[i].cord + 28.0f;
        const float a = sinf((float)fmod(w->now * 1.1 + LANTERN[i].x, 6.28318531)) * .05f;
        const float x = floorf(LANTERN[i].x - a * drop + .5f), y = drop;
        add_line(r, LANTERN[i].x, 0, x, y - 8 * z, 0xCAA24A, 1);
        render_add_ellipse(r, OP_ELLIPSE, x, y + 26 * z, 38 * z, 38 * z, 0xFFD57A, .25f);
        /* the cap, the glass in two halves and the foot */
        for (int k = 0; k < 4; k++)
            render_add_rect(r, x - (k + 1) * 3.25f * z, y + (k * 4 - 8) * z, (k + 1) * 6.5f * z, 4 * z + 1, 0xCAA24A, 1);
        for (int k = 0; k < 9; k++) {
            const float wide = (13 + 5 * (1 - fabsf(k - 4.0f) / 4)) * z;
            const uint32_t glow = k < 3 ? 0xFFE9A8 : k < 6 ? 0xFFC477 : 0xFF9D4A;
            render_add_rect(r, x - wide, y + (8 + k * 4) * z, wide * 2, 4 * z + 1, glow, 1);
        }
        add_line(r, x, y + 8 * z, x, y + 44 * z, 0xA87A2A, 1);
        render_add_rect(r, x - 13 * z, y + 44 * z, 26 * z, 5 * z, 0xCAA24A, 1);
    }
}

/* Four bursts, one after another, for the new year. */
static void living_fireworks(render_t *r, const world_t *w)
{
    static const struct { int16_t x, y; } AT[4] = { { 118, 112 }, { 340, 96 }, { 214, 150 }, { 292, 170 } };
    static const uint32_t COLOUR[4] = { 0xFFDA6B, 0xFC86AE, 0x7AEBCC, 0x80CDFF };
    const float bright = living_night(&w->living.sky) > .3f ? 1 : .5f;
    for (int i = 0; i < 4; i++) {
        const float u = fract(w->now * .45 + i * .27), out = 14 + 72 * sqrtf(u);
        for (int k = 0; k < 18; k++) {
            const float a = k * 6.28318531f / 18;
            const float x = AT[i].x + cosf(a) * out - 3, y = AT[i].y + sinf(a) * out + u * u * 24 - 3;
            if (living_under_words(x, y, 7, 7)) continue;
            render_add_rect(r, x, y, 7, 7, COLOUR[(i + k % 2) % 4], steps((1 - u) * bright));
        }
    }
}

/* Lightning lights its own patch of sky, not the whole screen. */
static float living_flash(const world_t *w)
{
    if (w->living.sky.weather != WX_STORM) return 0;
    return fmaxf(0, 1 - (float)fmod(w->now, 5.2) * 3.2f);
}

static void living_lightning(render_t *r, const world_t *w)
{
    const float flash = living_flash(w);
    if (flash <= 0) return;
    render_add_ellipse(r, OP_ELLIPSE, 364, 134, 74, 62, 0xDFE6FF, steps(flash * .45f));
    if (flash <= .35f) return;
    /* the bolt, as slanted strokes side by side */
    for (int i = 0; i < 7; i++) {
        add_line(r, 364 + i * 3, 96, 334 + i * 3, 168, 0xFFF6C4, 1);
        if (i < 5) add_line(r, 352 + i * 3, 166, 330 + i * 3, 232, 0xFFF6C4, 1);
    }
}

/* What a mood does to a Brick at rest: a face (0: its own), a squash, a shiver, a hop. */
typedef struct { brick_face_t face; float q, jit, up; int8_t dx; } moody_t;

static moody_t living_moody(const world_t *w)
{
    moody_t m = { 0 };
    const float t = (float)fmod(w->now, 376.9911);      /* a whole number of turns of every sine below */
    const float shiver = fmodf(t, 4);
    switch (w->living.mood) {
    case MOOD_SLEEP:
        m.face = FACE_BLINK;
        m.q = -.03f * sinf(t * 1.3f);
        break;
    case MOOD_STORM:
        m.face = living_flash(w) > .02f ? FACE_SQUEEZE : FACE_OPEN;
        m.up = floorf(living_flash(w) * 16);
        break;
    case MOOD_COLD:
        if (shiver < 1.6f) m.jit = 1.6f * sinf(t * 30);
        m.face = w->living.sky.weather == WX_SNOW ? FACE_OPEN : shiver < 1.6f ? FACE_SQUEEZE : FACE_REST;
        break;
    case MOOD_HOT:
        m.q = w->living.temp >= 42 ? .1f + .03f * sinf(t * 2) : .03f * sinf(t * 2.4f);
        break;
    case MOOD_WOKEN:
        m.face = fmodf(t, 4) < .4f ? FACE_HAPPY : FACE_OPEN;
        m.dx = (int8_t)floorf(2 * sinf(t * .8f) + .5f);
        break;
    case MOOD_MORNING: {
        const float v = fmodf(t, 5);
        if (v < 1.4f) m.q = -.16f * sinf(v / 1.4f * 3.14159265f);
        m.face = v < 1.4f ? FACE_BLINK : FACE_HAPPY;
        break;
    }
    case MOOD_DAY: m.dx = (int8_t)floorf(2 * sinf(t * .6f) + .5f); break;
    case MOOD_EVENING:
        if (w->living.sky.crescent) m.face = FACE_HAPPY;
        break;
    case MOOD_PARTY:
        m.face = FACE_HAPPY;
        m.up = floorf(fabsf(sinf(t * 3)) * 12);
        break;
    default: break;
    }
    /* the yawn before it dozes off */
    if (w->living.yawn > 0) {
        m.q = -.16f * sinf(w->living.yawn * 3.14159265f);
        m.face = FACE_BLINK;
    }
    return m;
}

/* Behind everything that moves, in front of the still picture. */
static void living_behind(render_t *r, const world_t *w)
{
    living_stars(r, w);
    if (w->living.sky.land == LAND_LONDON) living_wheel(r, w);
    if (w->living.party) living_fireworks(r, w);
    living_lightning(r, w);
    if (w->living.sky.crescent) living_lanterns(r, w);
}

/*
 * The time the i'th of many falling things goes by: it moves so many times a second, and they take
 * turns, so that each frame only one group of them is new on the screen and has to be sent.
 */
static double in_turn(double now, int i, int rate, int groups)
{
    const double phase = (double)(i % groups) / groups;
    return (floor(now * rate + phase) - phase) / rate;
}

/* What goes with the Brick's mood, and the weather in front of it. */
static void living_front(render_t *r, const world_t *w)
{
    const double t = w->now;
    const float x = w->pose.x, y = w->pose.y;
    const uint8_t mood = w->living.mood, weather = w->living.sky.weather;
    if (mood == MOOD_SLEEP)
        for (int i = 0; i < 3; i++) {
            const float u = fract(t * .35 + i / 3.0);
            add_z(r, x + 72 + u * 34, y - 134 - u * 62, 16 + u * 18, steps(sinf(u * 3.14159f)));
        }
    if (mood == MOOD_HOT) {
        static const int8_t side[4] = { -66, 66, -50, 48 };
        const int drops = w->living.temp >= 42 ? 4 : 2;
        for (int i = 0; i < drops; i++) {
            const float u = fract(t * .7 + i * .37);
            render_add_rect(r, x + side[i], y - 104 + u * 76, 6, 10, 0x7FD4FF, steps(1 - u));
        }
    }
    if (mood == MOOD_COLD) {
        const float u = fract(t * .5);
        render_add_ellipse(r, OP_ELLIPSE, x - 58 - u * 46, y - 34 - u * 22, 7 + u * 15, 7 + u * 15, 0xFFFFFF,
                           steps((1 - u) * .65f));
    }
    if (w->living.wear & WEAR_TEA)
        for (int i = 0; i < 2; i++)
            for (int k = 0; k < 5; k++) {
                const float a = x + 103 + i * 11 + (float)sin(t * 3 + k * .9 + i) * 3;
                const float b = x + 103 + i * 11 + (float)sin(t * 3 + (k + 1) * .9 + i) * 3;
                add_line(r, a, y - 44 - k * 5, b, y - 49 - k * 5, 0xFFFFFF, .75f);
            }
    if (weather == WX_RAIN || weather == WX_STORM)
        for (int i = 0; i < 46; i++) {
            const float dy = (float)fmod(i * 71 + in_turn(w->now, i, 30, 2) * 560, 480.0) - 20;
            const float dx = (float)((i * 83) % SCREEN_PX) - dy * .12f;
            if (fabsf(dx - x) < 96 && dy > y - 190 && dy < y) continue;
            add_line(r, dx, dy, dx - 3, dy + 20, 0xCDE8F5, .55f);
        }
    if (weather == WX_SNOW)
        for (int i = 0; i < 60; i++) {
            const float z = 1 + (i % 3) * 1.2f;
            const double at = in_turn(w->now, i, 20, 3);
            const float dy = (float)fmod(i * 67 + at * (34 + z * 18), 480.0) - 8;
            const float dx = (float)fmod((i * 89) % SCREEN_PX + sin(at * .9 + i) * 14 + SCREEN_PX, SCREEN_PX);
            render_add_ellipse(r, OP_ELLIPSE, dx, dy, z + 1, z + 1, 0xFFFFFF, .9f);
        }
}

/* a, b: where it stands. c, d: width and height in half pixels. e: turn in 1/128 radian. */
/*
 * A Brick keeps what it has on in the upper halves of its face and colour bytes, so that the two lists
 * of things on the screen stay small: they are in the fast internal memory.
 */
_Static_assert(FACE_COUNT <= 16 && BRICK_COLORS <= 16 && WEAR_TEA < 64, "a Brick's bytes are full");
static inline int brick_face(const render_op_t *op) { return op->face & 15; }
static inline int brick_colour(const render_op_t *op) { return op->color & 15; }
static inline unsigned brick_wear(const render_op_t *op) { return (unsigned)(op->face >> 4 | (op->color >> 4) << 4); }

static void add_worn_brick(render_t *r, float fx, float fy, float px, float q, float lean_f, float rot,
                           brick_face_t face, int color, int dx, int dy, unsigned wear)
{
    const float x = floorf(fx + .5f), y = floorf(fy + .5f);
    /* size and lean are kept to half a pixel so a resting Brick is not resent for nothing */
    const float size = 32.0f * px;
    const float width = floorf(size * (1 + q * .8f) * 2 + .5f) / 2;
    const float height = floorf(size * (1 - q) * 2 + .5f) / 2;
    const float lean = floorf(lean_f * 384 + .5f) / 384;
    if (width <= 0 || height <= 0) return;     /* too small to see, and drawing it would divide by nothing */

    render_op_t op = render_op_new(OP_BRICK, 0, 0);     /* alpha: the blush */
    op.a = (int16_t)x;
    op.b = (int16_t)y;
    op.c = (int16_t)(width * 2);
    op.d = (int16_t)(height * 2);
    op.e = (int16_t)floorf(rot * 128 + .5f);
    op.rgb = (uint16_t)(int16_t)(lean * 384);
    op.face = (uint8_t)(face | (wear & 15) << 4);
    op.color = (uint8_t)(color | (wear >> 4) << 4);
    op.dx = (int8_t)dx;
    op.dy = (int8_t)dy;

    int u0, v0, u1, v1;
    wear_reach(wear, &u0, &v0, &u1, &v1);
    const float spread = fabsf(lean) * height * (32 - v0) / 32;
    float left = x - width / 2 + u0 * width / 32 - spread, right = x - width / 2 + u1 * width / 32 + spread;
    float top = y - height * (31 - v0) / 32, bottom = y + height * (v1 - 31) / 32;
    if (op.e) {
        /* turned about a point 11 Brick pixels above where it stands: the box round its four corners */
        const float a = op.e / 128.0f, co = cosf(a), si = sinf(a), py = y - height * 11 / 32;
        const float side = fmaxf(x - left, right - x), up = top - py, down = bottom - py;
        left = x - side * fabsf(co) - fmaxf(up * si, down * si);
        right = x + side * fabsf(co) - fminf(up * si, down * si);
        top = py - side * fabsf(si) + fminf(up * co, down * co);
        bottom = py + side * fabsf(si) + fmaxf(up * co, down * co);
    }
    render_add(r, op, left, top, right, bottom);
}

void render_add_brick(render_t *r, float fx, float fy, float px, float q, float lean_f, float rot,
                      brick_face_t face, int color, int dx, int dy)
{
    add_worn_brick(r, fx, fy, px, q, lean_f, rot, face, color, dx, dy, 0);
}

/* words or a digit, centred on x, with the middle of the line at y */
static void add_text(render_t *r, brick_text_t id, int left, int y)
{
    const brick_glyph_t *g = &BRICK_TEXT[id];
    render_op_t op = render_op_new(OP_TEXT, 0xFFFFFF, 1);
    op.a = (int16_t)(left + g->ox);
    op.b = (int16_t)(y + g->oy);
    op.face = (uint8_t)id;
    render_add(r, op, op.a, op.b, (float)(op.a + g->w - 1), (float)(op.b + g->h - 1));
}

static void add_words(render_t *r, brick_text_t id, int cx, int y)
{
    add_text(r, id, cx - BRICK_TEXT[id].adv / 2, y);
}

static void add_home(render_t *r, const world_t *w)
{
    living_behind(r, w);
    net_build_home(r, w);      /* behind the Brick, so a flung Brick passes over the time */
    link_build_home(r, w);
    fun_build(r, w, false);
    /* the shadow stays on the ground while it hops */
    render_add_ellipse(r, OP_ELLIPSE, w->pose.x, w->b.y + 3, w->pose.shadow, 9, 0x000000, .35f);
    const int before = r->nops[r->cur];
    brick_face_t face = w->pose.face;
    moody_t m = { 0 };
    if (face == FACE_REST && !w->b.free && !w->b.held && !w->p.on) m = living_moody(w);
    if (m.face) face = m.face;
    add_worn_brick(r, w->pose.x + m.jit, w->pose.y - m.up, BRICK_PX, w->pose.q + m.q, w->pose.lean, w->pose.turn, face, w->color,
                     w->pose.dx + m.dx, w->pose.dy, w->living.wear);
    if (w->pose.blush > 0 && r->nops[r->cur] > before)
        r->ops[r->cur][before].alpha = (uint8_t)((int)(w->pose.blush * 8 + .5f) * 255 / 8);     /* eight steps of blush */
    fun_build(r, w, true);
    living_front(r, w);
}

static void add_flappy(render_t *r, const world_t *w)
{
    const flappy_t *f = &w->game;
    for (int i = 0; i < 3; i++) {
        double x = fmod(i * 210 - w->now * 18, 640.0);
        if (x < 0) x += 640;
        render_op_t op = render_op_new(OP_CLOUD, 0xFFFFFF, .75f);
        op.a = (int16_t)(floor((x - 80) / 2) * 2);     /* drifts two pixels at a time */
        op.b = (int16_t)(120 + i * 70);
        render_add(r, op, (float)(op.a - 27), (float)(op.b - 43), (float)(op.a + 87), (float)(op.b + 27));
    }
    for (int i = 0; i < WALLS; i++) {
        const int x = ifloor(f->wall[i].x + .5f), gap = (int)f->wall[i].gap;
        for (int half = 0; half < 2; half++) {
            render_op_t op = render_op_new(OP_WALL, 0, 1);
            op.a = (int16_t)x;
            op.b = (int16_t)(half ? gap + 86 : 0);
            op.c = (int16_t)(half ? SCREEN_PX : gap - 86);
            render_add(r, op, (float)(x - 37), (float)op.b, (float)(x + 32), (float)(op.c - 1));
        }
    }
    const float rot = fminf(.5f, fmaxf(-.35f, f->v / 1400));
    render_add_brick(r, FLAPPY_X, f->y + 24, 2.3f, 0, 0, rot,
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
        render_op_t op = render_op_new(OP_PILL, 0x000000, 1);
        op.a = SCREEN_C;
        op.b = 392;
        op.c = 220;
        op.d = 58;
        render_add(r, op, SCREEN_C - 110, 392 - 29, SCREEN_C + 110, 392 + 29);
        add_words(r, f->dead ? TEXT_TRY_AGAIN : TEXT_TAP_TO_FLY, SCREEN_C, 393);
    }
}

static const uint32_t BIT_COLORS[7] = { 0xFC86AE, 0x7AEBCC, 0x80CDFF, 0xBC9AFA, 0xFFDA6B, 0xC9D2FF, 0xBDEAFF };

static void build(render_t *r, const world_t *w)
{
    r->nops[r->cur] = 0;
    if (world_talking(w)) {
        talk_build_screen(r, w);
        apps_build_power(r, w);
        return;
    }
    if (w->view == VIEW_HOME) {
        add_home(r, w);
        apps_build_status(r, w);
    } else if (w->view == VIEW_APPS) {
        apps_build_ring(r, w);
    } else if (w->view == VIEW_FLAPPY) {
        add_flappy(r, w);
    } else {
        apps_build(r, w);
    }

    for (int i = 0; i < w->nbits; i++) {
        const brick_bit_t *p = &w->bits[i];
        render_add_rect(r, p->x, p->y, p->size, p->size, BIT_COLORS[p->color], fminf(1, p->life * 3));
    }

    /* a new screen opens as a growing circle: a, b centre, c radius */
    const float u = wipe_so_far(w);
    if (u < 1) {
        render_op_t op = render_op_new(OP_WIPE, 0, 1);
        op.a = (int16_t)w->wipe_x;
        op.b = (int16_t)w->wipe_y;
        op.c = (int16_t)wipe_radius(u);
        render_add(r, op, 0, 0, SCREEN_PX - 1, SCREEN_PX - 1);
    }
    /* above the opening circle */
    if (w->view != VIEW_APPS && world_icons_leaving(w)) apps_build_leaving(r, w);
    apps_build_power(r, w);
}

/* where the opening circle is in a list, or -1: what comes before it is clipped to it */
static int wipe_in(const render_t *r, int which)
{
    for (int i = r->nops[which] - 1; i >= 0; i--)
        if (r->ops[which][i].type == OP_WIPE) return i;
    return -1;
}

/* ---------------------------------------------------------------- drawing */

static void draw_rect(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float x0 = op->a / 4.0f, y0 = op->b / 4.0f, x1 = x0 + op->c / 4.0f, y1 = y0 + op->d / 4.0f;
    /* the columns the rectangle covers from side to side */
    const int whole = iceil(x0), after = ifloor(x1);
    for (int y = c.y0; y <= c.y1; y++) {
        const float cy = clamp01(minf(y1, y + 1.0f) - maxf(y0, (float)y));
        if (cy <= 0) continue;
        uint16_t *row = &fb[y * SCREEN_PX];
        for (int x = c.x0; x <= c.x1; x++) {
            if (x == whole && after > whole) {
                const int end = after - 1 < c.x1 ? after - 1 : c.x1;
                blend_run(&row[x], end - x + 1, op->rgb, (int)(op->alpha * cy));
                x = end;
                continue;
            }
            const float cx = clamp01(minf(x1, x + 1.0f) - maxf(x0, (float)x));
            if (cx > 0) blend(&row[x], op->rgb, (int)(op->alpha * cx * cy));
        }
    }
}

static void draw_line(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float x0 = op->a / 4.0f, y0 = op->b / 4.0f, dx = op->c / 4.0f - x0, dy = op->d / 4.0f - y0;
    const float len2 = dx * dx + dy * dy, inv = len2 > 0 ? 1 / len2 : 0;
    const float half = op->e ? op->e / 4.0f : 1, far = (half + .5f) * (half + .5f);
    for (int y = c.y0; y <= c.y1; y++) {
        for (int x = c.x0; x <= c.x1; x++) {
            const float px = x + .5f - x0, py = y + .5f - y0;
            const float t = clamp01((px * dx + py * dy) * inv);
            const float ex = px - t * dx, ey = py - t * dy, d2 = ex * ex + ey * ey;
            if (d2 >= far) continue;
            const float cover = clamp01(half + .5f - sqrtf(d2));
            blend(&fb[y * SCREEN_PX + x], op->rgb, (int)(op->alpha * cover));
        }
    }
}

/* how far a pixel's middle is outside the ellipse's edge, about; negative inside */
static inline float ellipse_off(float px, float py, float irx, float iry, float inner)
{
    const float nx = px * irx, ny = py * iry, k2 = nx * nx + ny * ny;
    const float gx = nx * irx, gy = ny * iry, g2 = gx * gx + gy * gy;
    return g2 > 1e-12f ? (k2 - k2 * one_over_root(k2)) * one_over_root(g2) : -inner;
}

/*
 * One side of one row of a filled ellipse, from its end towards the middle: paints while the pixels
 * are only partly inside and returns the first that is wholly inside (or the first past the middle,
 * last). A flat oval, the shadow, has long stretches of one strength on its top and bottom rows: once
 * two pixels running came out alike, the eighth one on is tried, and if it is alike too then so is
 * everything between, the strength only rising towards the middle.
 */
static int ellipse_edge(uint16_t *row, const render_op_t *op, int x, int last, int step, float cx, float py,
                        float irx, float iry, float inner)
{
    int before = -1;
    while ((last - x) * step >= 0) {
        const float cover = clamp01(.5f - ellipse_off(x + .5f - cx, py, irx, iry, inner));
        if (cover >= 1) break;
        const int alpha = cover > 0 ? (int)(op->alpha * cover) : 0, level = (alpha + 4) >> 3;
        int n = 1;
        if (level == before && (last - x) * step >= 8) {
            const float far = clamp01(.5f - ellipse_off(x + 8 * step + .5f - cx, py, irx, iry, inner));
            if (far < 1 && ((far > 0 ? (int)(op->alpha * far) : 0) + 4) >> 3 == level) n = 9;
        }
        if (level) blend_run(&row[step > 0 ? x : x - n + 1], n, op->rgb, alpha);
        before = level;
        x += n * step;
    }
    return x;
}

/*
 * Filled ellipse, or its 2 px outline. Only the pixels round the edge are worked out: each row is
 * followed from either side until it is wholly inside, and what lies between is one run.
 */
static void draw_ellipse(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float cx = op->a / 4.0f, cy = op->b / 4.0f, rx = op->c / 4.0f, ry = op->d / 4.0f;
    if (rx < .5f || ry < .5f) return;
    const float irx = 1 / rx, iry = 1 / ry, inner = minf(rx, ry);
    const bool ring = op->type == OP_RING;
    /* nothing is painted further out than the ellipse this many times as large */
    const float most = 1 + (ring ? 1.5f : .5f) / inner;
    const int middle = ifloor(cx);
    for (int y = c.y0; y <= c.y1; y++) {
        const float py = y + .5f - cy, up = py * iry, room = most * most - up * up;
        if (room <= 0) continue;
        const float half = rx * room * one_over_root(room) + 1;   /* sqrtf() is slow on the chip */
        const int left = ifloor(cx - half), right = iceil(cx + half);
        int x = left > c.x0 ? left : c.x0;
        int z = right < c.x1 ? right : c.x1;
        if (x > z) continue;
        uint16_t *row = &fb[y * SCREEN_PX];
        if (ring) {
            const int to = z;
            for (; x <= to; x++) {
                const float d = ellipse_off(x + .5f - cx, py, irx, iry, inner);
                if (d <= -1.5f) break;
                const float cover = clamp01(1.5f - fabsf(d));
                if (cover > 0) blend(&row[x], op->rgb, (int)(op->alpha * cover));
            }
            for (; z > x; z--) {
                const float d = ellipse_off(z + .5f - cx, py, irx, iry, inner);
                if (d <= -1.5f) break;
                const float cover = clamp01(1.5f - fabsf(d));
                if (cover > 0) blend(&row[z], op->rgb, (int)(op->alpha * cover));
            }
            continue;
        }
        /* each side as far as the middle; a row never wholly inside goes all the way across */
        const int to = z;
        if (x <= middle) x = ellipse_edge(row, op, x, middle < to ? middle : to, 1, cx, py, irx, iry, inner);
        if (z > middle) z = ellipse_edge(row, op, z, middle + 1 > x ? middle + 1 : x, -1, cx, py, irx, iry, inner);
        blend_run(&row[x], z - x + 1, op->rgb, op->alpha);
    }
}

/* The Brick's 32x32 pixels with its eyes and what it has on, as numbers into a short list of colours. */
enum { CLEAR, SHADE_A, SHADE_B, SHADE_C, SHADE_D, SHADE_E, EYE_SHINE, EYE_PINK, BLUSH_A, WEAR_A = BLUSH_A + 5,
       SHADES = WEAR_A + W_COLOURS };

static void compose(uint8_t grid[BRICK_GRID_H][BRICK_GRID_W], uint16_t shade[SHADES], const render_op_t *op)
{
    uint8_t cell[32][32];
    const uint32_t *pal = BRICK_PAL[brick_colour(op)];
    shade[CLEAR] = 0;
    for (int i = 0; i < 5; i++) shade[SHADE_A + i] = rgb565(pal[i]);
    shade[EYE_SHINE] = 0xFFFF;
    shade[EYE_PINK] = rgb565(0xe01e5a);
    /* op->alpha of a Brick is how much it blushes: each body colour that far towards rose */
    const int blush = op->type == OP_BRICK ? op->alpha : 0;
    for (int i = 0; i < 5; i++) {
        uint32_t mixed = 0;
        for (int c = 0; c < 24; c += 8) {
            const int from = (pal[i] >> c) & 0xFF, to = (0xff6b81 >> c) & 0xFF;
            mixed |= (uint32_t)(from + (to - from) * blush / 255) << c;
        }
        shade[BLUSH_A + i] = rgb565(mixed);
    }
    for (int j = 0; j < 32; j++)
        for (int i = 0; i < 32; i++) {
            const char m = BRICK_MAP[j][i];
            cell[j][i] = m == '.' ? CLEAR : (uint8_t)(SHADE_A + (m - 'a'));
        }

    if (blush)
        for (int j = 24; j < 26; j++)
            for (int i = 0; i < 4; i++) {
                if (cell[j][5 + i] >= SHADE_A) cell[j][5 + i] += BLUSH_A - SHADE_A;
                if (cell[j][23 + i] >= SHADE_A) cell[j][23 + i] += BLUSH_A - SHADE_A;
            }

    for (int s = 0; !(brick_wear(op) & WEAR_SHADES) && s < 2; s++) {
        /* a wink is one open eye and one happy one */
        const int face = brick_face(op) != FACE_WINKY ? brick_face(op) : s ? FACE_HAPPY : FACE_OPEN;
        const brick_eye_t *e = &BRICK_EYE[face];
        const int ex = (s ? 20 : 11) - e->w / 2 + op->dx;
        int ey = 24 - (e->h + 1) / 2 + op->dy;
        if (ey < 19) ey = 19;
        if (ey > 27 - e->h) ey = 27 - e->h;
        const bool flip = s && (face == FACE_SQUEEZE || face == FACE_FOCUS || face == FACE_LAUGH || face == FACE_CROSS);
        for (int j = 0; j < e->h; j++)
            for (int i = 0; i < e->w; i++) {
                const char m = e->rows[j][flip ? e->w - 1 - i : i];
                if (m == '.' || ex + i < 0 || ex + i > 31) continue;
                cell[ey + j][ex + i] = m == 'o' ? EYE_SHINE : m == 'p' ? EYE_PINK : SHADE_A;
            }
    }

    memset(grid, CLEAR, BRICK_GRID_H * BRICK_GRID_W);
    for (int j = 0; j < 32; j++) memcpy(&grid[j + WEAR_TOP][WEAR_LEFT], cell[j], 32);
    for (int i = 0; i < W_COLOURS; i++) shade[WEAR_A + i] = rgb565(WEAR_COLOUR[i]);
    for (int i = 0; brick_wear(op) && i < WEAR_RECTS; i++) {
        const wear_rect_t *w = &WEAR_RECT[i];
        if (!(brick_wear(op) & w->what)) continue;
        for (int j = 0; j < w->h; j++) memset(&grid[w->y + j + WEAR_TOP][w->x + WEAR_LEFT], WEAR_A + w->colour, w->w);
    }
}

static void draw_brick(uint16_t *fb, const render_op_t *op, rect_t c)
{
    /* the same face is painted into many areas of a frame and many frames running: composed once */
    static uint8_t cell[BRICK_GRID_H][BRICK_GRID_W];
    static uint16_t shade[SHADES];
    static uint64_t composed;
    /* each row of cells as runs of one colour, clear ones left out; from and to in Brick pixels */
    enum { RUNS = 24 };
    static struct { int8_t from, to; uint8_t col; } runs[BRICK_GRID_H][RUNS];
    static uint8_t nruns[BRICK_GRID_H];
    const uint32_t blush = op->type == OP_BRICK ? op->alpha : 0;
    const uint64_t look = 1ull << 40 | (uint64_t)op->face << 28 | (uint64_t)op->color << 20 | (blush >> 4) << 16
                          | (uint32_t)(uint8_t)op->dx << 8 | (uint8_t)op->dy;
    if (look != composed) {
        compose(cell, shade, op);
        composed = look;
        for (int j = 0; j < BRICK_GRID_H; j++) {
            int n = 0;
            for (int i = 0, k; i < BRICK_GRID_W && n < RUNS; i = k) {
                for (k = i + 1; k < BRICK_GRID_W && cell[j][k] == cell[j][i]; k++) {}
                if (cell[j][i] == CLEAR) continue;
                runs[j][n].from = (int8_t)(i - WEAR_LEFT);
                runs[j][n].to = (int8_t)(k - WEAR_LEFT);
                runs[j][n++].col = cell[j][i];
            }
            nruns[j] = (uint8_t)n;
        }
    }
    /* how much of the grid is in use: the Brick's own square, and the room round it when dressed */
    const unsigned worn = brick_wear(op);
    const int left = worn ? WEAR_LEFT : 0, top = worn ? WEAR_TOP : 0;
    const int wide = worn ? BRICK_GRID_W : 32, high = worn ? BRICK_GRID_H : 32;

    const float x = op->a, y = op->b, width = op->c / 2.0f, height = op->d / 2.0f;
    const float lean = (int16_t)op->rgb / 384.0f;
    const float iu = 32 / width, iv = 32 / height;
    /* 16.16 fixed point from here on, always counted from the item's own left edge so that a
       partly redrawn Brick rounds the same way */
    const unsigned edge_u = (unsigned)wide << 16, edge_v = (unsigned)high << 16;

    if (op->e) {
        /* turned about a point 11 Brick pixels above where it stands */
        const float a = op->e / 128.0f, co = cosf(a), si = sinf(a), py = y - height * 11 / 32;
        const int du = (int)(co * iu * 65536), dv = (int)(-si * iv * 65536);
        const float rx = op->box.x0 + .5f - x;
        for (int sy = c.y0; sy <= c.y1; sy++) {
            const float ry = sy + .5f - py;
            const float ly = -rx * si + ry * co + (py - y);
            int u = ifloor((rx * co + ry * si + width / 2) * iu * 65536) + (c.x0 - op->box.x0) * du + (left << 16);
            int v = ifloor((ly + height * 31 / 32) * iv * 65536) + (c.x0 - op->box.x0) * dv + (top << 16);
            uint16_t *row = &fb[sy * SCREEN_PX];
            /* only the stretch of the row that lies on the Brick */
            int from = c.x0, to = c.x1;
            inside(u, du, edge_u, c.x0, &from, &to);
            inside(v, dv, edge_v, c.x0, &from, &to);
            u += (from - c.x0) * du;
            v += (from - c.x0) * dv;
            /* that may be a pixel generous at either end */
            while (from <= to && ((unsigned)u >= edge_u || (unsigned)v >= edge_v)) from++, u += du, v += dv;
            while (to >= from && ((unsigned)(u + (to - from) * du) >= edge_u || (unsigned)(v + (to - from) * dv) >= edge_v))
                to--;
            /* one cell of the Brick at a time: the pixels as far as the next edge are all its colour */
            for (int sx = from; sx <= to;) {
                int n = to - sx + 1, k = cell_steps(u, du, n);
                if (k < n) n = k;
                k = cell_steps(v, dv, n);
                if (k < n) n = k;
                const uint8_t col = cell[(v >> 16) + WEAR_TOP - top][(u >> 16) + WEAR_LEFT - left];
                if (col != CLEAR) fill_run(row + sx, n, shade[col]);
                sx += n;
                u += n * du;
                v += n * dv;
            }
        }
        return;
    }

    const int du = (int)(iu * 65536);
    if (du <= 0) return;
    for (int sy = c.y0; sy <= c.y1; sy++) {
        const float ly = sy + .5f - y;
        const int v = ifloor((ly + height * 31 / 32) * iv) + WEAR_TOP;
        if (v < WEAR_TOP - top || v >= WEAR_TOP - top + high) continue;
        const int u = ifloor((op->box.x0 + .5f - x + lean * ly + width / 2) * iu * 65536)
                      + (c.x0 - op->box.x0) * du;
        uint16_t *row = &fb[sy * SCREEN_PX + c.x0];
        for (int k = 0; k < nruns[v]; k++) {
            int from, to;
            steps_within(u, du, runs[v][k].from * 65536, runs[v][k].to * 65536, c.x1 - c.x0 + 1, &from, &to);
            fill_run(row + from, to - from, shade[runs[v][k].col]);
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
    for (int y = y0; y < y1; y++) fill_run(&fb[y * SCREEN_PX + x0], x1 - x0, color);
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

/* how many columns each side of a puff's middle pass the test; d2 grows outwards, so they are one run */
static int puff_reach(float dy2, float limit, bool edge_too)
{
    const float room = limit - dy2;
    if (room < 0) return 0;
    int n = (int)(sqrtf(room) + .5f);
    while (n > 0) {
        const float dx = n - .5f, d2 = dx * dx + dy2;
        if (edge_too ? d2 <= limit : d2 < limit) break;
        n--;
    }
    for (;;) {
        const float dx = n + .5f, d2 = dx * dx + dy2;
        if (!(edge_too ? d2 <= limit : d2 < limit)) return n;
        n++;
    }
}

/*
 * Three see-through puffs laid over each other, so they are thicker where they overlap. A puff's
 * middle is on a whole pixel, so a row of it is the same to both sides: wholly covered columns go
 * in one run, and only the soft edge needs a root for each pixel.
 */
static void draw_cloud(uint16_t *fb, const render_op_t *op, rect_t c)
{
    static const int8_t puff[3][3] = { { 0, 0, 26 }, { 30, -10, 32 }, { 62, 0, 24 } };
    for (int y = c.y0; y <= c.y1; y++)
        for (int i = 0; i < 3; i++) {
            const int mid = op->a + puff[i][0];
            const float dy = y + .5f - (op->b + puff[i][1]), dy2 = dy * dy, out = puff[i][2] + .5f;
            const int soft = puff_reach(dy2, out * out, false);
            if (!soft) continue;
            const int solid = puff_reach(dy2, (out - 1) * (out - 1), true);
            uint16_t *row = &fb[y * SCREEN_PX];
            int from = mid - solid, to = mid + solid;
            if (from < c.x0) from = c.x0;
            if (to > c.x1 + 1) to = c.x1 + 1;
            if (to > from) blend_run(row + from, to - from, op->rgb, op->alpha);
            for (int side = 0; side < 2; side++) {
                int x = side ? mid + solid : mid - soft, end = side ? mid + soft : mid - solid;
                if (x < c.x0) x = c.x0;
                if (end > c.x1 + 1) end = c.x1 + 1;
                for (; x < end; x++) {
                    const float dx = x + .5f - mid;
                    blend(&row[x], op->rgb, (int)(op->alpha * (out - sqrtf(dx * dx + dy2))));
                }
            }
        }
}

static void draw_text(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const brick_glyph_t *g = &BRICK_TEXT[op->face];
    if (c.x0 < op->a) c.x0 = op->a;
    if (c.y0 < op->b) c.y0 = op->b;
    if (c.x1 > op->a + g->w - 1) c.x1 = (int16_t)(op->a + g->w - 1);
    if (c.y1 > op->b + g->h - 1) c.y1 = (int16_t)(op->b + g->h - 1);
    for (int y = c.y0; y <= c.y1; y++) {
        uint16_t *row = &fb[y * SCREEN_PX];
        for (int x = c.x0; x <= c.x1; x++) blend(&row[x], op->rgb, g->a[(y - op->b) * g->w + x - op->a]);
    }
}

/* everything outside the circle is black */
static void draw_wipe(uint16_t *fb, const render_op_t *op, rect_t c)
{
    const float rad = op->c;
    for (int y = c.y0; y <= c.y1; y++) {
        const float dy = y + .5f - op->b, d2 = rad * rad - dy * dy;
        const float half = d2 > 0 ? sqrtf(d2) : 0;
        const int from = ifloor(op->a - half + .5f), to = ifloor(op->a + half + .5f);
        fill(fb, c, c.x0, y, from, y + 1, 0);
        fill(fb, c, to, y, c.x1 + 1, y + 1, 0);
    }
}

static void paint(const render_t *r, uint16_t *fb, const render_op_t *op, rect_t c)
{
#if BRICK_PAINT_STATS
    const uint32_t began = render_ticks();
#endif
    switch (op->type) {
    case OP_RECT: draw_rect(fb, op, c); break;
    case OP_LINE: draw_line(fb, op, c); break;
    case OP_BRICK: draw_brick(fb, op, c); break;
    case OP_WALL: draw_wall(fb, op, c); break;
    case OP_CLOUD: draw_cloud(fb, op, c); break;
    case OP_TEXT: draw_text(fb, op, c); break;
    case OP_WIPE: draw_wipe(fb, op, c); break;
    case OP_QR:
    case OP_NETGLYPH: net_paint(r, fb, op, c); break;
    case OP_ELLIPSE:
    case OP_RING: draw_ellipse(fb, op, c); break;
    case OP_STICKER: fun_paint_sticker(fb, op, c); break;
    case OP_RIPPLE: fun_paint_ripple(fb, op, c); break;
    case OP_BARS: bars_paint(r, fb, op, c); break;
    default: apps_paint(r, fb, op, c); break;
    }
#if BRICK_PAINT_STATS
    render_stat(op->type, render_ticks() - began, (c.x1 - c.x0 + 1) * (c.y1 - c.y0 + 1));
#endif
}

/* What flat[] says of a row of the still picture that is not kept in it */
enum { ROW_KEPT, ROW_ONE_COLOUR, ROW_SKY };

/*
 * One row of the game's sky, from x0 up to x1: a gradient dithered so that it does not band, which
 * repeats every four pixels. Made as it is painted, so that opening the game writes no picture of it
 * into slow memory.
 */
static void sky_run(uint16_t *row, int y, int x0, int x1)
{
    static const uint8_t bayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
    const float u = (y + .5f) / SCREEN_PX;
    const float red = 0x58 + (0xD3 - 0x58) * u, green = 0xBF + (0xF2 - 0xBF) * u, blue = 0xF0 + (0xFF - 0xF0) * u;
    const float fr = red * 31 / 255, fg = green * 63 / 255, fb = blue * 31 / 255;
    uint16_t four[4];
    for (int x = 0; x < 4; x++) {
        const float t = (bayer[y & 3][x] + .5f) / 16;
        const int cr = (int)(fr + t), cg = (int)(fg + t), cb = (int)(fb + t);
        four[x] = (uint16_t)((cr > 31 ? 31 : cr) << 11 | (cg > 63 ? 63 : cg) << 5 | (cb > 31 ? 31 : cb));
    }
    typedef uint32_t __attribute__((may_alias)) pair_t;
    int x = x0;
    for (; x < x1 && ((x & 3) || ((uintptr_t)&row[x] & 3)); x++) row[x] = four[x & 3];
    const uint32_t first = four[0] | (uint32_t)four[1] << 16, second = four[2] | (uint32_t)four[3] << 16;
    for (; x + 4 <= x1; x += 4) {
        pair_t *pair = (pair_t *)&row[x];
        pair[0] = first;
        pair[1] = second;
    }
    for (; x < x1; x++) row[x] = four[x & 3];
}

/* The bare scene of row y, from x0 up to x1, into that row. */
static inline void still_run(const render_t *r, uint16_t *row, int y, int x0, int x1)
{
    if (r->flat[y] == ROW_ONE_COLOUR) fill_run(&row[x0], x1 - x0, r->flat_color);
    else if (r->flat[y] == ROW_SKY) sky_run(row, y, x0, x1);
    else memcpy(&row[x0], &r->src[y * SCREEN_PX + x0], (size_t)(x1 - x0) * sizeof(uint16_t));
}

/* Puts the bare scene back in one rectangle and draws everything that reaches into it. */
static void repaint(const render_t *r, uint16_t *fb, rect_t area)
{
    const int n = r->nops[r->cur];
    const int wi = wipe_in(r, r->cur);
    const render_op_t *wipe = wi >= 0 ? &r->ops[r->cur][wi] : NULL;
    const rect_t asked = area;
#if BRICK_PAINT_STATS
    const uint32_t began = render_ticks();
#endif
    if (!wipe) {
        for (int y = area.y0; y <= area.y1; y++) still_run(r, &fb[y * SCREEN_PX], y, area.x0, area.x1 + 1);
    } else {
        /* outside the circle is black, the same edge as draw_wipe cuts */
        const float rad = wipe->c;
        int left = SCREEN_PX, right = -1, top = SCREEN_PX, bottom = -1;
        for (int y = area.y0; y <= area.y1; y++) {
            const float dy = y + .5f - wipe->b, d2 = rad * rad - dy * dy;
            const float half = d2 > 0 ? sqrtf(d2) : 0;
            int from = ifloor(wipe->a - half + .5f), to = ifloor(wipe->a + half + .5f);
            if (from < area.x0) from = area.x0;
            if (to > area.x1 + 1) to = area.x1 + 1;
            uint16_t *row = &fb[y * SCREEN_PX];
            if (to <= from) {
                memset(&row[area.x0], 0, (size_t)(area.x1 - area.x0 + 1) * sizeof(uint16_t));
                continue;
            }
            memset(&row[area.x0], 0, (size_t)(from - area.x0) * sizeof(uint16_t));
            still_run(r, row, y, from, to);
            memset(&row[to], 0, (size_t)(area.x1 + 1 - to) * sizeof(uint16_t));
            if (from < left) left = from;
            if (to - 1 > right) right = to - 1;
            if (y < top) top = y;
            bottom = y;
        }
        area = right < 0 ? (rect_t){ 1, 1, 0, 0 }
                         : (rect_t){ (int16_t)left, (int16_t)top, (int16_t)right, (int16_t)bottom };
    }

#if BRICK_PAINT_STATS
    render_stat(RENDER_STAT_STILL, render_ticks() - began, (asked.x1 - asked.x0 + 1) * (asked.y1 - asked.y0 + 1));
#endif
    /* up to the circle and the circle itself only inside it, what lies above everywhere */
    for (int i = 0; i < n; i++) {
        const render_op_t *op = &r->ops[r->cur][i];
        rect_t c;
        if (meet(op->box, wipe && i > wi ? asked : area, &c)) paint(r, fb, op, c);
    }
}

/* A row that is all one colour, or the sky's, is only remembered as such; before anything is put
   on it, it is written out. */
static void real_row(render_t *r, int y)
{
    if (r->flat[y] == ROW_ONE_COLOUR) fill_run(&r->bg[y * SCREEN_PX], SCREEN_PX, r->flat_color);
    else if (r->flat[y] == ROW_SKY) sky_run(&r->bg[y * SCREEN_PX], y, 0, SCREEN_PX);
    r->flat[y] = ROW_KEPT;
}

static void flush_still(render_t *r)
{
    for (int i = 0; i < r->nops[r->cur]; i++) {
        const render_op_t *op = &r->ops[r->cur][i];
        rect_t c;
        if (meet(op->box, r->still_area, &c)) {
            for (int y = c.y0; y <= c.y1; y++) real_row(r, y);
            paint(r, r->bg, op, c);
        }
    }
    r->nops[r->cur] = 0;
}

/*
 * An app's still picture, or a part of it: its colour or ink, then the things on it that never move.
 * Whole rows of one colour are not written at all: the slow memory is where a new screen's time goes.
 */
static void app_background(render_t *r, const world_t *w, rect_t area)
{
    const uint16_t color = apps_bg_color(w);
    const bool whole_rows = area.x0 == 0 && area.x1 == SCREEN_PX - 1;
    if (whole_rows) r->flat_color = color;
    for (int y = area.y0; y <= area.y1; y++) {
        if (whole_rows) {
            r->flat[y] = ROW_ONE_COLOUR;
        } else if (!(r->flat[y] == ROW_ONE_COLOUR && r->flat_color == color)) {
            /* a part of a row says nothing about the rest of it */
            real_row(r, y);
            fill_run(&r->bg[y * SCREEN_PX + area.x0], area.x1 - area.x0 + 1, color);
        }
        if (apps_has_ink(w, y, area.x0, area.x1)) {
            real_row(r, y);
            apps_add_ink(w, &r->bg[y * SCREEN_PX], y, area.x0, area.x1);
        }
    }
    r->nops[r->cur] = 0;
    r->still = true;
    r->still_area = area;
    apps_build_static(r, w);
    flush_still(r);
    r->still = false;
    for (int y = area.y0; r->write_flat && y <= area.y1; y++) real_row(r, y);
}

/* The rows of a new screen that can be seen: those the opening circle has reached, or all. */
static void rows_shown(const world_t *w, int *y0, int *y1)
{
    *y0 = 0;
    *y1 = SCREEN_PX - 1;
    const float u = wipe_so_far(w);
    if (u >= 1) return;
    const float reach = wipe_radius(u) + 2;
    const int top = (int)(w->wipe_y - reach), bottom = (int)(w->wipe_y + reach) + 1;
    if (top > *y0) *y0 = top < *y1 ? top : *y1;
    if (bottom < *y1) *y1 = bottom > *y0 ? bottom : *y0;
}

static void app_rows(render_t *r, const world_t *w, int y0, int y1)
{
    app_background(r, w, (rect_t){ 0, (int16_t)y0, SCREEN_PX - 1, (int16_t)y1 });
}

/* ---------------------------------------------------------------- what changed */

#define TILE 16
#define TILES ((SCREEN_PX + TILE - 1) / TILE)    /* 30 */
typedef uint32_t tiles_t;

static void mark(tiles_t *tiles, rect_t b)
{
    for (int ty = b.y0 / TILE; ty <= b.y1 / TILE; ty++)
        for (int tx = b.x0 / TILE; tx <= b.x1 / TILE; tx++) tiles[ty] |= (tiles_t)1 << tx;
}

/* how near to and how far from a point the pixels of a tile come */
static void tile_span(int tx, int ty, int cx, int cy, int *near2, int *far2)
{
    const int x0 = tx * TILE, x1 = x0 + TILE, y0 = ty * TILE, y1 = y0 + TILE;
    const int nx = cx < x0 ? x0 - cx : cx > x1 ? cx - x1 : 0, ny = cy < y0 ? y0 - cy : cy > y1 ? cy - y1 : 0;
    const int fx = cx - x0 > x1 - cx ? cx - x0 : x1 - cx, fy = cy - y0 > y1 - cy ? cy - y0 : y1 - cy;
    *near2 = nx * nx + ny * ny;
    *far2 = fx * fx + fy * fy;
}

/*
 * Something turned: only the tiles its own slanted rectangle reaches, not the whole box round it.
 * u runs from u0 to u1 and v from v0 to v1, measured from (x, y) along the turned sides.
 */
static void mark_turned(tiles_t *tiles, rect_t box, float x, float y, float turn, float u0, float u1, float v0, float v1)
{
    const float co = cosf(turn), si = sinf(turn);
    const float reach = TILE / 2 * (fabsf(co) + fabsf(si)) + 2;
    for (int ty = box.y0 / TILE; ty <= box.y1 / TILE; ty++)
        for (int tx = box.x0 / TILE; tx <= box.x1 / TILE; tx++) {
            const float dx = tx * TILE + TILE / 2 - x, dy = ty * TILE + TILE / 2 - y;
            const float u = dx * co + dy * si, v = dy * co - dx * si;
            if (u >= u0 - reach && u <= u1 + reach && v >= v0 - reach && v <= v1 + reach) tiles[ty] |= (tiles_t)1 << tx;
        }
}

/*
 * Falling drops and flakes touch many tiles but fill very little of each one. Keep the
 * outermost pairs of pixels touched in each direction, so we can trim a joined rectangle
 * afterwards without opening any more windows. A bit is two pixels, as the panel requires.
 */
_Static_assert(TILE == 16, "a tile holds eight pairs of pixels");
typedef struct { uint8_t x, y; } extent_t;
typedef struct { tiles_t rows[TILES]; extent_t at[TILES][TILES]; } fine_t;

static uint8_t ends(int lo, int hi, int tile)
{
    const int a = tile == lo / TILE ? lo % TILE : 0;
    const int b = tile == hi / TILE ? hi % TILE : TILE - 1;
    return (uint8_t)((1 << (a / 2)) | (1 << (b / 2)));
}

static void fine_mark(fine_t *fine, rect_t b)
{
    for (int y = b.y0 / TILE; y <= b.y1 / TILE; y++) {
        const uint8_t rows = ends(b.y0, b.y1, y);
        for (int x = b.x0 / TILE; x <= b.x1 / TILE; x++) {
            fine->rows[y] |= (tiles_t)1 << x;
            fine->at[y][x].x |= ends(b.x0, b.x1, x);
            fine->at[y][x].y |= rows;
        }
    }
}

static void trim(rect_t *a, const fine_t *fine)
{
    const int x0 = a->x0 / TILE, x1 = a->x1 / TILE, y0 = a->y0 / TILE, y1 = a->y1 / TILE;
    unsigned left = 0, right = 0, top = 0, bottom = 0;
    for (int y = y0; y <= y1; y++) {
        left |= fine->at[y][x0].x;
        right |= fine->at[y][x1].x;
    }
    for (int x = x0; x <= x1; x++) {
        top |= fine->at[y0][x].y;
        bottom |= fine->at[y1][x].y;
    }
    /* The last column and row are already just one pair wide. */
    if (left) a->x0 += 2 * __builtin_ctz(left);
    if (top) a->y0 += 2 * __builtin_ctz(top);
    if (right && x1 < TILES - 1) a->x1 = x1 * TILE + 2 * (32 - __builtin_clz(right)) - 1;
    if (bottom && y1 < TILES - 1) a->y1 = y1 * TILE + 2 * (32 - __builtin_clz(bottom)) - 1;
}

/* where an item of list `which` paints: its box, except where that is mostly empty */
static void mark_op(tiles_t *tiles, const render_t *r, int which, const render_op_t *op, fine_t *fine)
{
    if (op->type == OP_SPIN) apps_spin_cover(op, TILE, tiles, TILES);
    else if (op->type == OP_BLUR) {
        /* rings: the middle and the corners of its box hold none of it */
        int in, out;
        apps_blur_span(&in, &out);
        for (int ty = 0; ty < TILES; ty++)
            for (int tx = 0; tx < TILES; tx++) {
                int near2, far2;
                tile_span(tx, ty, SCREEN_C, SCREEN_C, &near2, &far2);
                if (near2 <= out * out && far2 >= in * in) tiles[ty] |= (tiles_t)1 << tx;
            }
    }
    else if (op->type == OP_BARS) bars_mark(op, r->bar_len[which], r->bar_alpha[which], NULL, NULL, TILE, tiles);
    else if (op->type == OP_RIPPLE) {
        const int out = op->c + op->d / 8 + 2, in = op->c - op->d / 8 - 2;
        for (int ty = 0; ty < TILES; ty++)
            for (int tx = 0; tx < TILES; tx++) {
                int near2, far2;
                tile_span(tx, ty, op->a, op->b, &near2, &far2);
                if (near2 <= out * out && (in <= 0 || far2 >= in * in)) tiles[ty] |= (tiles_t)1 << tx;
            }
    }
    else if (op->type == OP_BRICK && op->e) {
        /* the same sizes render_add_brick worked from */
        const float width = op->c / 2.0f, height = op->d / 2.0f, side = width / 2 + fabsf((int16_t)op->rgb / 384.0f) * height;
        int u0, v0, u1, v1;
        wear_reach(brick_wear(op), &u0, &v0, &u1, &v1);
        mark_turned(tiles, op->box, op->a, op->b - height * 11 / 32, op->e / 128.0f,
                    -side + u0 * width / 32, side + (u1 - 32) * width / 32,
                    height * (11 - 31 + v0) / 32, height * (11 + v1 - 31) / 32);
    } else if (op->type == OP_STICKER && op->d) {
        const float w = STICKER[op->e].w * op->c / 16.0f, h = STICKER[op->e].h * op->c / 16.0f;
        mark_turned(tiles, op->box, op->a, op->b, op->d * (TAU_F / STICK_TURNS), -w, w, -h, h);
    }
    else if (fine) fine_mark(fine, op->box);
    else mark(tiles, op->box);
}

/* The glass is round: tiles wholly outside it are never seen, so never drawn or sent. */
#define GLASS_R (SCREEN_C + 3)      /* and a little over, for the burn-in nudge */

static void all_glass(tiles_t *tiles)
{
    for (int ty = 0; ty < TILES; ty++) {
        tiles[ty] = 0;
        for (int tx = 0; tx < TILES; tx++) {
            int near2, far2;
            tile_span(tx, ty, SCREEN_C, SCREEN_C, &near2, &far2);
            if (near2 <= GLASS_R * GLASS_R) tiles[ty] |= (tiles_t)1 << tx;
        }
    }
}

/*
 * The opening circle. It only grows, so this frame differs from the last where the circle has
 * newly reached, and inside it where things moved. Outside it stays black.
 */
static void wipe_tiles(tiles_t *tiles, const render_op_t *was, const render_op_t *now)
{
    const render_op_t *at = now ? now : was;
    const int from = was->c - 2;
    for (int ty = 0; ty < TILES; ty++)
        for (int tx = 0; tx < TILES; tx++) {
            int near2, far2;
            tile_span(tx, ty, at->a, at->b, &near2, &far2);
            if (now && near2 > (now->c + 2) * (now->c + 2)) tiles[ty] &= ~((tiles_t)1 << tx);    /* still black */
            else if (far2 >= from * from) tiles[ty] |= (tiles_t)1 << tx;                         /* newly uncovered */
        }
}

/*
 * A band of tile rows cut into at most three stretches across, at its two widest gaps, so a
 * ring of marks keeps its hole and what moves in the middle stays by itself.
 */
typedef struct { tiles_t m; int16_t y0, y1, n, wide; int8_t x0[3], x1[3]; } band_t;

static band_t band_of(tiles_t m, int y0, int y1)
{
    band_t b = { .m = m, .y0 = (int16_t)y0, .y1 = (int16_t)y1 };
    const int first = __builtin_ctz(m), last = 31 - __builtin_clz(m);
    /* the two widest gaps: where each starts and how many tiles it is */
    int at[2] = { 0, 0 }, len[2] = { 0, 0 };
    for (int x = first; x <= last;) {
        if (m >> x & 1) {
            x++;
            continue;
        }
        const int gap = __builtin_ctz(m >> x);
        const int k = len[0] <= len[1] ? 0 : 1;
        if (gap > len[k]) {
            at[k] = x;
            len[k] = gap;
        }
        x += gap;
    }
    if (len[1] && (!len[0] || at[1] < at[0])) {     /* in order from the left */
        const int a = at[0], l = len[0];
        at[0] = at[1], len[0] = len[1];
        at[1] = a, len[1] = l;
    }
    int from = first;
    for (int k = 0; k < 2; k++) {
        if (!len[k]) continue;
        b.x0[b.n] = (int8_t)from;
        b.x1[b.n] = (int8_t)(at[k] - 1);
        b.wide = (int16_t)(b.wide + at[k] - from);
        b.n++;
        from = at[k] + len[k];
    }
    b.x0[b.n] = (int8_t)from;
    b.x1[b.n] = (int8_t)last;
    b.wide = (int16_t)(b.wide + last + 1 - from);
    b.n++;
    return b;
}

static int band_cost(const band_t *b) { return b->wide * (b->y1 - b->y0 + 1); }

static void add_rect(render_t *r, int tx0, int ty0, int tx1, int ty1)
{
    const int x1 = (tx1 + 1) * TILE - 1, y1 = (ty1 + 1) * TILE - 1;
    r->rects[r->nrects++] = (rect_t){ (int16_t)(tx0 * TILE), (int16_t)(ty0 * TILE),
                                      (int16_t)(x1 < SCREEN_PX ? x1 : SCREEN_PX - 1),
                                      (int16_t)(y1 < SCREEN_PX ? y1 : SCREEN_PX - 1) };
}

/*
 * Turns marked tiles into rectangles that never share a pixel. First runs along each row of
 * tiles, stacked where they match. If that is more than MAX_RECTS, rows are gathered into
 * bands instead, joining the neighbours that bring in the fewest unmarked tiles for each
 * rectangle saved.
 */
static void rects_from(const tiles_t *tiles, render_t *r)
{
    /* Once the list has overflowed it cannot shrink. Save this space for fine marks. */
    static rect_t run[MAX_RECTS + 1];   /* in tiles */
    int n = 0;
    for (int ty = 0; ty < TILES && n <= MAX_RECTS; ty++)
        for (int tx = 0; tx < TILES && n <= MAX_RECTS;) {
            if (!(tiles[ty] >> tx & 1)) {
                tx++;
                continue;
            }
            int end = tx;
            while (end + 1 < TILES && (tiles[ty] >> (end + 1) & 1)) end++;
            int i = 0;
            while (i < n && !(run[i].x0 == tx && run[i].x1 == end && run[i].y1 == ty - 1)) i++;
            if (i < n) run[i].y1 = (int16_t)ty;
            else run[n++] = (rect_t){ (int16_t)tx, (int16_t)ty, (int16_t)end, (int16_t)ty };
            tx = end + 1;
        }

    r->nrects = 0;
    if (n <= MAX_RECTS) {
        for (int i = 0; i < n; i++) add_rect(r, run[i].x0, run[i].y0, run[i].x1, run[i].y1);
        return;
    }

    band_t band[TILES];
    int bands = 0, total = 0;
    for (int ty = 0; ty < TILES; ty++) {
        if (!tiles[ty]) continue;
        band[bands] = band_of(tiles[ty], ty, ty);
        total += band[bands].n;
        bands++;
    }
    /* stacked rows that match cost one set of rectangles: join those first, for nothing */
    for (int i = 0; i + 1 < bands;) {
        if (band[i].m == band[i + 1].m && band[i].y1 + 1 == band[i + 1].y0) {
            band[i].y1 = band[i + 1].y1;
            total -= band[i + 1].n;
            memmove(&band[i + 1], &band[i + 2], (size_t)(bands - i - 2) * sizeof band[0]);
            bands--;
        } else i++;
    }
    while (total > MAX_RECTS) {
        int pick = 0, best_extra = 0, best_saved = 0;
        band_t joined = band[0];
        for (int i = 0; i + 1 < bands; i++) {
            const band_t j = band_of(band[i].m | band[i + 1].m, band[i].y0, band[i + 1].y1);
            const int extra = band_cost(&j) - band_cost(&band[i]) - band_cost(&band[i + 1]);
            const int saved = band[i].n + band[i + 1].n - j.n;
            /* fewest extra tiles for each rectangle saved; saving none counts as half of one */
            const int s2 = saved > 0 ? saved * 2 : 1;
            if (!best_saved || extra * best_saved < best_extra * s2) {
                pick = i;
                best_extra = extra;
                best_saved = s2;
                joined = j;
            }
        }
        total -= band[pick].n + band[pick + 1].n - joined.n;
        band[pick] = joined;
        memmove(&band[pick + 1], &band[pick + 2], (size_t)(bands - pick - 2) * sizeof band[0]);
        bands--;
    }
    for (int i = 0; i < bands; i++)
        for (int k = 0; k < band[i].n; k++) add_rect(r, band[i].x0[k], band[i].y0, band[i].x1[k], band[i].y1);
}

void render_init(render_t *r, uint16_t *fb, uint16_t *bg)
{
    memset(r, 0, sizeof *r);
    r->fb = fb;
    r->bg = bg;
    r->bg_key = -1;
    r->home = NULL;
    r->home_key = -1;
    r->src = bg;
    r->spare = NULL;
    r->made = -1;
}

void render_reset(render_t *r) { r->bg_key = -1; }

/*
 * A frame's share of the new living picture. Returns the lines of the picture on show that are new,
 * none while the new one is still being made. Nothing is done under a finger or a flying Brick.
 */
static rect_t picture_work(render_t *r, const world_t *w)
{
    rect_t shown = { 0, 0, -1, -1 };
    if (w->p.on || w->b.free || (r->made < 0 && r->have_picture == w->living.picture)) return shown;
    if (r->made < 0) {
        r->making = w->living.sky;
        r->making_picture = w->living.picture;
        r->made = r->shown = 0;
    }
    uint16_t *picture = r->home ? r->home : r->bg;
    if (r->made < SCREEN_PX) {
        const int to = r->made + PICTURE_ROWS < SCREEN_PX ? r->made + PICTURE_ROWS : SCREEN_PX;
        living_paint(&r->making, r->spare ? r->spare : picture, r->made, to - 1);
        /* with no spare, what was made is already on show */
        if (!r->spare) shown = (rect_t){ 0, (int16_t)r->made, SCREEN_PX - 1, (int16_t)(to - 1) };
        r->made = to;
        if (!r->spare && to == SCREEN_PX) r->shown = SCREEN_PX;
    } else {
        const int to = r->shown + PICTURE_SHOWN < SCREEN_PX ? r->shown + PICTURE_SHOWN : SCREEN_PX;
        memcpy(picture + r->shown * SCREEN_PX, r->spare + r->shown * SCREEN_PX,
               (size_t)(to - r->shown) * SCREEN_PX * sizeof *picture);
        shown = (rect_t){ 0, (int16_t)r->shown, SCREEN_PX - 1, (int16_t)(to - 1) };
        r->shown = to;
    }
    if (r->shown >= SCREEN_PX) {
        r->have_picture = r->making_picture;
        r->made = -1;
    }
    return shown;
}

void render_frame(render_t *r, world_t *w)
{
    const bool talk = world_talking(w);     /* on black, over whatever view is waiting behind */
    const bool app = !talk && w->view != VIEW_HOME && w->view != VIEW_APPS && w->view != VIEW_FLAPPY;
    const int key = talk || w->view == VIEW_APPS ? KEY_BLACK : w->view == VIEW_HOME ? KEY_LIVING
                  : w->view == VIEW_FLAPPY ? KEY_SKY : apps_bg_key(w);
    const bool fresh = r->bg_key != key;
    const bool was_black = r->bg_key == KEY_BLACK;     /* the ring or a talk screen: black all round */
    const bool picture = key == KEY_LIVING;

    r->ink = w->app.ink.px;
    r->live_x = w->app.draw.bx;
    r->live_y = w->app.draw.by;
    r->live_w = w->app.draw.bw;
    r->live_h = w->app.draw.bh;

    /* new ink since the last frame goes into the still picture */
    rect_t inked = { 0, 0, -1, -1 };
    ink_t *ink = &w->app.ink;
    if (!talk && w->view == VIEW_DRAW && !w->app.draw.live && ink->x0 <= ink->x1) {
        inked = (rect_t){ ink->x0, ink->y0, ink->x1, ink->y1 };
        ink->x0 = 1;
        ink->x1 = 0;
    }
    /* before this frame's list is made: the still picture borrows the same list */
    r->cur = 1 - r->cur;
    const int prev = 1 - r->cur;
    if (fresh) {
        r->bg_key = key;
        r->src = picture && r->home ? r->home : r->bg;
        r->ready0 = SCREEN_PX;
        r->ready1 = -1;
        if (!app) {
            /* black and the sky need no picture at all, and home's is still here from last time */
            if (picture && (!r->home || r->home_key != key)) {
                uint16_t *to = r->home ? r->home : r->bg;
                /* none there at all: made whole, once */
                living_paint(&w->living.sky, to, 0, SCREEN_PX - 1);
                r->have_picture = w->living.picture;
                r->made = -1;
                if (r->home) r->home_key = key;
            }
            memset(r->flat, key == KEY_BLACK ? ROW_ONE_COLOUR : key == KEY_SKY ? ROW_SKY : ROW_KEPT, sizeof r->flat);
            r->flat_color = 0;
            if ((key == KEY_BLACK || key == KEY_SKY) && r->write_flat)
                for (int y = 0; y < SCREEN_PX; y++) real_row(r, y);
        }
    }
    if (app) {
        /* a new screen's picture is made as the circle reaches it, so no one frame makes it all */
        int y0, y1;
        rows_shown(w, &y0, &y1);
        if (r->ready0 > r->ready1) {
            app_rows(r, w, y0, y1);
            r->ready0 = y0;
            r->ready1 = y1;
        } else {
            if (y0 < r->ready0) app_rows(r, w, y0, r->ready0 - 1), r->ready0 = y0;
            if (y1 > r->ready1) app_rows(r, w, r->ready1 + 1, y1), r->ready1 = y1;
        }
    }
    if (!fresh && inked.x0 <= inked.x1) app_background(r, w, inked);
    rect_t renewed = { 0, 0, -1, -1 };
    if (picture && !fresh) renewed = picture_work(r, w);
    /* bubbles popped or back since the last frame, each painted again in the still picture */
    rect_t redone[BUBBLE_MAX];
    int nredone = 0;
    if (!talk && w->view == VIEW_BUBBLES && w->app.bubbles.redo) {
        for (int i = 0; !fresh && i < w->app.bubbles.n; i++)
            if (w->app.bubbles.redo >> i & 1) {
                const int x = w->app.bubbles.b[i].x, y = w->app.bubbles.b[i].y;
                redone[nredone] = (rect_t){ (int16_t)(x - 29), (int16_t)(y - 29), (int16_t)(x + 29), (int16_t)(y + 29) };
                app_background(r, w, redone[nredone++]);
            }
        w->app.bubbles.redo = 0;
    }
    build(r, w);

    const int n = r->nops[r->cur], was_n = r->nops[prev];
    const int wi = wipe_in(r, r->cur), was_wi = wipe_in(r, prev);
    const render_op_t *wipe = wi >= 0 ? &r->ops[r->cur][wi] : NULL;
    const render_op_t *was = was_wi >= 0 ? &r->ops[prev][was_wi] : NULL;
    /* a circle that has just started blacks out everything round it */
    const bool new_wipe = wipe && (!was || wipe->a != was->a || wipe->b != was->b || wipe->c < was->c);

    static tiles_t tiles[TILES], glass[TILES];
    static fine_t detail;
    const int weather = w->living.sky.weather;
    fine_t *fine = picture && !fresh && !wipe && !was &&
                   (weather == WX_RAIN || weather == WX_STORM || weather == WX_SNOW) ? &detail : NULL;
    if (fine) memset(fine, 0, sizeof *fine);
    memset(tiles, 0, sizeof tiles);
    all_glass(glass);
    if (new_wipe && !fresh) {
        memcpy(tiles, glass, sizeof tiles);
    } else if (!fresh) {
        /* anything that is new, gone or different dirties where it is or was */
        bool kept[MAX_OPS] = { false }, same[MAX_OPS] = { false };
        if (inked.x0 <= inked.x1) mark(tiles, inked);
        for (int i = 0; i < nredone; i++) mark(tiles, redone[i]);
        for (int i = 0; i < n; i++) {
            const render_op_t *op = &r->ops[r->cur][i];
            if (i == wi) continue;
            int j = 0;
            while (j < was_n && (j == was_wi || kept[j] || memcmp(op, &r->ops[prev][j], sizeof *op))) j++;
            if (j < was_n) kept[j] = same[i] = true;
        }
        /* first what the circle clips, then the circle, then what lies above it: the circle
           takes marks away outside itself, which must not touch what is drawn over it */
        for (int above = 0; above < 2; above++) {
            if (above && was) wipe_tiles(tiles, was, wipe);
            for (int i = 0; i < n; i++) {
                const render_op_t *op = &r->ops[r->cur][i];
                if (i == wi || (wi >= 0 && i > wi) != above) continue;
                if (!same[i]) mark_op(tiles, r, r->cur, op, fine);
                /* the same ring of bars, but some of them may have moved */
                else if (op->type == OP_BARS)
                    bars_mark(op, r->bar_len[r->cur], r->bar_alpha[r->cur], r->bar_len[prev], r->bar_alpha[prev],
                              TILE, tiles);
            }
            for (int j = 0; j < was_n; j++)
                if (j != was_wi && !kept[j] && (was_wi >= 0 && j > was_wi) == above)
                    mark_op(tiles, r, prev, &r->ops[prev][j], fine);
        }
        if (renewed.y0 <= renewed.y1) mark(tiles, renewed);
        if (fine) {
            /* Music bars, turns, newly painted sky and other whole tiles have priority. */
            for (int y = 0; y < TILES; y++) {
                for (tiles_t m = tiles[y]; m; m &= m - 1)
                    fine->at[y][__builtin_ctz(m)] = (extent_t){ 255, 255 };
                tiles[y] |= fine->rows[y];
            }
        }
        for (int i = 0; i < TILES; i++) tiles[i] &= glass[i];
    }

    /*
     * An app opening over black: outside its circle the glass stays as it was, so only the circle
     * what stood on the black before and what stands above the circle now have to go (the new screen's
     * own things are clipped to the circle). All of it at once took the opening frame past its time.
     */
    const bool over_black = fresh && was_black && wipe && !was;
    if (over_black) {
        const int reach = wipe->c + 2;
        rect_t circle = { (int16_t)(wipe->a - reach), (int16_t)(wipe->b - reach), (int16_t)(wipe->a + reach),
                          (int16_t)(wipe->b + reach) };
        const rect_t all = { 0, 0, SCREEN_PX - 1, SCREEN_PX - 1 };
        if (meet(circle, all, &circle)) mark(tiles, circle);
        for (int i = wi + 1; i < n; i++) mark_op(tiles, r, r->cur, &r->ops[r->cur][i], NULL);
        for (int j = 0; j < was_n; j++) mark_op(tiles, r, prev, &r->ops[prev][j], NULL);
        for (int i = 0; i < TILES; i++) tiles[i] &= glass[i];
    }

    if (fresh && !over_black) {     /* a new still picture: all of it, once */
        r->rects[0] = (rect_t){ 0, 0, SCREEN_PX - 1, SCREEN_PX - 1 };
        r->nrects = 1;
    } else {
        rects_from(tiles, r);
        if (fine) for (int i = 0; i < r->nrects; i++) trim(&r->rects[i], fine);
    }
    for (int i = 0; r->fb && i < r->nrects; i++) repaint(r, r->fb, r->rects[i]);
}

void render_strip(const render_t *r, rect_t piece, uint16_t *strip)
{
    /* The painters find a pixel at y * SCREEN_PX + x. Counted from this far before the strip, that
       lands in the strip for the piece's own lines, and nothing outside the piece is painted. */
    uint16_t *as_if_whole = (uint16_t *)((uintptr_t)strip - (uintptr_t)piece.y0 * SCREEN_PX * sizeof(uint16_t));
    repaint(r, as_if_whole, piece);
}

static inline uint16_t swapped(uint16_t c) { return (uint16_t)(c << 8 | c >> 8); }

#if BRICK_PIE
/*
 * Sixteen pixels a turn with the chip's vector instructions. `to` is 16-byte aligned; `from` need
 * not be, and lies at or after it. Each turn reads only beyond what has been written so far, and
 * up to 15 bytes past the pixels it takes.
 */
static void swap_blocks(uint16_t *to, const uint16_t *from, int blocks)
{
    __asm__ volatile(
        "ee.ld.128.usar.ip q0, %1, 16\n"      /* also notes how far off 16 bytes `from` is */
        "loopgtz %2, 1f\n"
        "ee.vld.128.ip q1, %1, 16\n"
        "ee.vld.128.ip q2, %1, 16\n"
        "ee.src.q q3, q0, q1\n"
        "ee.src.q q4, q1, q2\n"
        "ee.orq q0, q2, q2\n"                  /* kept: it is read before it can be written over */
        "ee.vunzip.8 q3, q4\n"                 /* low bytes to q3, high ones to q4 */
        "ee.vzip.8 q4, q3\n"                   /* and together again, the other way round */
        "ee.vst.128.ip q4, %0, 16\n"
        "ee.vst.128.ip q3, %0, 16\n"
        "1:\n"
        : "+a"(to), "+a"(from), "+a"(blocks) : : "memory");
}
#endif

void strip_pack(uint16_t *strip, int x0, int w, int h)
{
    /* the front never catches up with what is still to be read */
    uint16_t *to = strip;
    for (int y = 0; y < h; y++) {
        const uint16_t *from = strip + y * SCREEN_PX + x0;
        int n = w;
#if BRICK_PIE
        while (n && ((uintptr_t)to & 15)) {
            *to++ = swapped(*from++);
            n--;
        }
        const int blocks = (n - 8) / 16;        /* stopping short, so that nothing past the row is read */
        if (blocks > 0) {
            swap_blocks(to, from, blocks);
            to += blocks * 16;
            from += blocks * 16;
            n -= blocks * 16;
        }
#else
        /* two pixels at a time: everything here starts on an even pixel */
        typedef uint32_t __attribute__((may_alias)) pair_t;
        for (; n >= 8 && !(((uintptr_t)to | (uintptr_t)from) & 3); n -= 8, to += 8, from += 8) {
            const pair_t *in = (const pair_t *)from;
            pair_t *out = (pair_t *)to;
            const uint32_t a = in[0], b = in[1], c = in[2], d = in[3];
            out[0] = (a & 0x00FF00FFu) << 8 | (a >> 8 & 0x00FF00FFu);
            out[1] = (b & 0x00FF00FFu) << 8 | (b >> 8 & 0x00FF00FFu);
            out[2] = (c & 0x00FF00FFu) << 8 | (c >> 8 & 0x00FF00FFu);
            out[3] = (d & 0x00FF00FFu) << 8 | (d >> 8 & 0x00FF00FFu);
        }
#endif
        while (n--) *to++ = swapped(*from++);
    }
}
