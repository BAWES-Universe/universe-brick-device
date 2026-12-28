#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "power.h"
#include "sound.h"
#include "world_int.h"

#define TAU_F 6.2831853f

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static bool hit(float px, float py, float x, float y, float w, float h) { return fabsf(px - x) < w / 2 && fabsf(py - y) < h / 2; }

/* ---------------------------------------------------------------- balance */

#define BAL_EDGE_DEG   45.0f    /* ...means this far from level */
#define BAL_MIDDLE     46.0f
#define BAL_SPRING     24.0f    /* a soft spring, so that it glides... */
#define BAL_DAMP       1.0f     /* ...and does not overshoot */
#define BAL_ZERO_DEG   0.5f     /* this near level it settles into the middle, and the number says 0 */
#define BAL_ZERO_OUT   1.0f     /* from here on the ball is exactly at its angle's place */
#define BAL_STEADY_S   2.0f     /* give up if the hand never settles */
#define BAL_STILL_G    .0025f   /* about .14 degrees from the running average... */
#define BAL_LOOSE_G    .02f     /* ...and 1.1 for a hand that has not held that still: its middle is taken */
#define BAL_FOLLOW_G   .003f    /* about .17 degrees of movement opens the filter */
#define BAL_WAIT_S     0.25f    /* after the tap's finger lifts, */
#define BAL_TAKE_S     0.6f     /* this much of the readings makes the new level */
#define BAL_KEEP_COS   .9976f   /* opened within 4 degrees of the set level: that one stays */
#define DEG_PER_RAD    57.29578f

/*
 * How far from the middle an angle puts the ball: far for a small tilt, then ever less, the
 * original level's scale. Its five marks, joined by curves with no kinks that only ever rise.
 */
float bal_reach(float deg)
{
    static const float at[7] = { 0, 1, 2, 5, 10, 20, BAL_EDGE_DEG };
    static const float share[7] = { 0, .046f, .102f, .296f, .51f, .79f, 1 };
    static const float slope[7] = { .042f, .051f, .061f, .054f, .034f, .016f, .006f };
    if (!(deg > 0)) return 0;
    if (deg >= BAL_EDGE_DEG) return BAL_EDGE;
    int i = 0;
    while (deg > at[i + 1]) i++;
    const float span = at[i + 1] - at[i], t = (deg - at[i]) / span, t2 = t * t, t3 = t2 * t;
    return BAL_EDGE * ((2 * t3 - 3 * t2 + 1) * share[i] + (t3 - 2 * t2 + t) * span * slope[i]
                       + (-2 * t3 + 3 * t2) * share[i + 1] + (t3 - t2) * span * slope[i + 1]);
}

static void balance_enter(balance_t *b)
{
    const float best = b->best;
    /* It starts from how it is held, as tilt games do: from flat, a hand would find the ball at the rim */
    *b = (balance_t){ .best = best, .press = -1, .ring_age = 9, .starting = true, .take = BAL_WAIT_S + BAL_STEADY_S };
}

static bool unit3(float v[3])
{
    const float n = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (!(n > .2f)) return false;       /* falling, or no sensor */
    for (int i = 0; i < 3; i++) v[i] /= n;
    return true;
}

/*
 * How g leans from the level l (both unit length): out x and y are the way it leans, z the cosine of
 * how far. The level is turned, the short way, onto "flat"; either face may be up.
 */
static void from_level(const float g[3], const float l[3], float out[3])
{
    const float s = l[2] < 0 ? -1.0f : 1.0f;
    const float k0 = l[1], k1 = -l[0], c = s * l[2], z = s * g[2];
    const float along = (k0 * g[0] + k1 * g[1]) / (1 + c);
    out[0] = c * g[0] + k1 * z + k0 * along;
    out[1] = c * g[1] - k0 * z + k1 * along;
    out[2] = c * z + k0 * g[1] - k1 * g[0];
}

static void set_level_say(balance_t *b, level_say_t say)
{
    b->say = say;
    b->say_left = 1.5f;
    b->ring_age = 0;
    b->hold = b->hand = 0;
    b->won = false;
    if (say == LEVEL_SET) sound_note(660, .14f, WAVE_SINE, .3f, 0, 880);
    else sound_note(520, .14f, WAVE_SINE, .3f, 0, 390);
}

/* The level in use now. */
static const float *level_now(const apps_t *a, const float now[3])
{
    static const float up[3] = { 0, 0, 1 }, down[3] = { 0, 0, -1 };
    return a->bal.own_set ? a->bal.own : a->level_set ? a->level : now[2] < 0 ? down : up;
}

/* Opened: g is how it is held. A level near it, set by hand or flat on a table, is left as it is. */
static void start_from(apps_t *a, const float g[3])
{
    balance_t *b = &a->bal;
    const float *l = level_now(a, g);
    b->starting = false;
    b->take = 0;
    b->ring_age = 0;
    if (l[0] * g[0] + l[1] * g[1] + l[2] * g[2] >= BAL_KEEP_COS) return;
    memcpy(b->own, g, sizeof b->own);
    b->own_set = true;
}

/* A moving hand or a missing reading restarts the sample, never the deadline. */
static void take_level(apps_t *a, const float g[3], bool valid, float dt)
{
    balance_t *b = &a->bal;
    b->take -= dt;
    if (b->take > BAL_STEADY_S) return;        /* let the finger clear */
    float *sum = b->sum;
    /* For nearly parallel unit vectors the length of the integral is time held still. */
    float n = sqrtf(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
    float error = 0;
    for (int i = 0; i < 3; i++) {
        const float d = sum[i] - n * g[i];
        error += d * d;
    }
    /* the longer it takes, the less still it has to be, early enough to leave a whole sample's time;
       to open, the ring being wide, no more is asked than a hand can do */
    const float late = clampf((BAL_STEADY_S - b->take - BAL_TAKE_S) / (BAL_STEADY_S - 2.2f * BAL_TAKE_S), 0, 1);
    const float slack = b->starting ? BAL_LOOSE_G : BAL_STILL_G + (BAL_LOOSE_G - BAL_STILL_G) * late;
    if (!valid || error > slack * slack * n * n) {
        sum[0] = sum[1] = sum[2] = 0;
        n = 0;
    }
    if (valid) for (int i = 0; i < 3; i++) sum[i] += g[i] * dt;
    if (valid && n + dt >= BAL_TAKE_S && unit3(sum)) {
        if (b->starting) {
            start_from(a, sum);
            return;
        }
        b->own_set = false;
        memcpy(a->level, sum, sizeof a->level);
        a->level_set = a->level_used = true;
        b->take = 0;
        set_level_say(b, LEVEL_SET);
    } else if (b->take <= 0 && !b->starting) {
        b->say = LEVEL_RETRY;
        b->say_left = 1.5f;
    }
}

/* The ball shows the angle from the set level: it goes there and stays; it does not roll away. */
static void balance_step(world_t *w, float dt)
{
    apps_t *a = &w->app;
    balance_t *b = &a->bal;
    float g[3] = { w->gravity[0], w->gravity[1], w->gravity[2] };
    const bool valid = unit3(g);
    if (!valid) g[0] = g[1] = 0, g[2] = 1;

    /* Past a fraction of a degree, follow the sensor directly. Inside it, quiet the pulse. */
    float gap = 0;
    for (int i = 0; i < 3; i++) gap += (g[i] - b->g[i]) * (g[i] - b->g[i]);
    const float ratio = gap / (BAL_FOLLOW_G * BAL_FOLLOW_G);
    const float follow = fminf(1, dt * (3 + 60 * ratio * ratio));
    for (int i = 0; i < 3; i++) b->g[i] += (g[i] - b->g[i]) * follow;
    unit3(b->g);
    const float *now = b->g;

    if (b->take > 0) take_level(a, g, valid, dt);
    /* never settled, or a finger came first: how it is held now will do */
    if (b->starting && b->take <= 0) start_from(a, now);
    /* touch and hold: back to true level */
    if (b->press >= 0) {
        if (!w->p.on || w->p.moved >= 16) {
            b->press = -1;
        } else if ((b->press += dt) >= 1) {
            b->press = -1;
            b->take = 0;
            a->level_set = b->own_set = false;
            set_level_say(b, LEVEL_RESET);
        }
    }

    float lean[3];
    from_level(now, b->starting ? now : level_now(a, now), lean);
    b->deg = acosf(clampf(lean[2], -1, 1)) * DEG_PER_RAD;
    /* the number: a tenth of a degree, at most 15 times a second, and not flickering between two */
    b->shown_wait -= dt;
    b->zeroed = b->deg < (b->zeroed ? BAL_ZERO_DEG + .05f : BAL_ZERO_DEG);
    if (b->zeroed) {
        b->shown_tenths = 0;
        b->shown_wait = 0;
    } else if (b->shown_wait <= 0 && fabsf(b->deg * 10 - (float)b->shown_tenths) > .9f) {
        b->shown_tenths = (int)(b->deg * 10 + .5f);
        b->shown_wait = 1.0f / 15;
    }

    const float side = hypotf(lean[0], lean[1]);
    const float in = clampf((b->deg - BAL_ZERO_DEG) / (BAL_ZERO_OUT - BAL_ZERO_DEG), 0, 1);
    const float reach = b->zeroed ? 0 : bal_reach(b->deg) * in * in * (3 - 2 * in);
    float px = side > 1e-5f ? lean[0] / side * reach : 0, py = side > 1e-5f ? lean[1] / side * reach : 0;
    if (side <= 1e-5f && lean[2] < 0) py = reach;       /* turned right over is as far off as can be, not level */
    /* A pixel stays selected through a small reversal. */
    if (fabsf(px - b->tx) > .9f) b->tx = floorf(px + .5f);
    if (fabsf(py - b->ty) > .9f) b->ty = floorf(py + .5f);
    const float spring = b->zeroed ? 20 : BAL_SPRING;  /* setting a new level can move the target all at once */
    const int steps = (int)ceilf(dt / .002f);
    for (int i = 0; i < steps; i++) {
        const float h = dt / (float)steps;
        b->vx += (spring * spring * (b->tx - b->x) - 2 * BAL_DAMP * spring * b->vx) * h;
        b->vy += (spring * spring * (b->ty - b->y) - 2 * BAL_DAMP * spring * b->vy) * h;
        b->x += b->vx * h;
        b->y += b->vy * h;
    }

    b->say_left = fmaxf(0, b->say_left - dt);
    b->ring_age += dt;
    if (b->starting) return;
    if (hypotf(b->x, b->y) < BAL_MIDDLE) {
        b->out = 0;
        b->hold += dt;
        if (w->in_hand) b->hand += dt;          /* left lying on a table is no feat */
        if (b->hand > b->best) b->best = b->hand;
        if (b->hold > 3 && !b->won) {
            b->won = b->shown_how = true;
            world_burst(w, SCREEN_C, SCREEN_C, 34, 300, BIT_RAINBOW);
            sound_note(523, .2f, WAVE_TRIANGLE, .3f, 0, 0);
            sound_note(659, .2f, WAVE_TRIANGLE, .3f, .09f, 0);
            sound_note(784, .2f, WAVE_TRIANGLE, .3f, .18f, 0);
        }
    } else {
        b->out += dt;
        b->hold = b->hand = 0;
        b->won = false;
    }
}

/* ---------------------------------------------------------------- calculator */

static const char KEYS[16] = "789/456*123-C0=+";

static int calc_key(float x, float y)
{
    for (int i = 0; i < 16; i++)
        if (hypotf(x - (SCREEN_C - 114 + (i % 4) * 76), y - (162 + (i / 4) * 68)) < 37) return i;
    return -1;
}

/* At most CALC_DIGITS characters, eight figures, and never a number cut off half way. */
static void calc_format(char *out, size_t room, double v)
{
    if (v == 0) {
        snprintf(out, room, "0");
        return;
    }
    char t[40];
    if (fabs(v) < 1e9 && fabs(v) >= 1e-6) {
        for (int p = 8; p >= 1; p--) {
            snprintf(t, sizeof t, "%.*g", p, v);
            /* %g turns to powers of ten for small numbers: keep it only if it fits */
            if (strlen(t) <= CALC_DIGITS && !strchr(t, 'e')) {
                snprintf(out, room, "%s", t);
                return;
            }
        }
    }
    for (int p = 6; p >= 0; p--) {
        snprintf(t, sizeof t, "%.*e", p, v);
        char *e = strchr(t, 'e');
        const int power = atoi(e + 1);
        /* trailing zeros of the figures go */
        char *end = e;
        if (memchr(t, '.', (size_t)(e - t))) {
            while (end[-1] == '0') end--;
            if (end[-1] == '.') end--;
        }
        char shortened[40];
        snprintf(shortened, sizeof shortened, "%.*se%d", (int)(end - t), t, power);
        if (strlen(shortened) <= CALC_DIGITS) {
            snprintf(out, room, "%s", shortened);
            return;
        }
    }
    snprintf(out, room, "No");
}

static void calc_clear(calc_t *c)
{
    c->a = 0;
    c->op = CALC_NONE;
    c->fresh = c->error = false;
    strcpy(c->s, "0");
}

static void calc_press(calc_t *c, char k)
{
    if (k == 'C') {
        calc_clear(c);
        return;
    }
    if (k >= '0' && k <= '9') {
        const size_t n = strlen(c->s);
        if (c->error || c->fresh || !strcmp(c->s, "0")) snprintf(c->s, sizeof c->s, "%c", k);
        else if (n < CALC_DIGITS) c->s[n] = k, c->s[n + 1] = 0;
        c->fresh = c->error = false;
        return;
    }
    if (c->error) return;               /* "No" stays until C or a new number */
    const double b = atof(c->s);
    if (c->op != CALC_NONE && !c->fresh) {
        const double r = c->op == CALC_DIV ? c->a / b : c->op == CALC_MUL ? c->a * b
                       : c->op == CALC_SUB ? c->a - b : c->a + b;
        if (!isfinite(r)) {
            calc_clear(c);
            strcpy(c->s, "No");
            c->fresh = c->error = true;
            return;
        }
        calc_format(c->s, sizeof c->s, r);
    }
    c->a = atof(c->s);
    c->op = k == '/' ? CALC_DIV : k == '*' ? CALC_MUL : k == '-' ? CALC_SUB : k == '+' ? CALC_ADD : CALC_NONE;
    c->fresh = true;
}

/* ---------------------------------------------------------------- focus */

static void focus_set_from(focus_t *f, float x, float y, bool turning)
{
    float a = atan2f(y - SCREEN_C, x - SCREEN_C) + TAU_F / 4;
    a = fmodf(a + TAU_F, TAU_F);
    float minutes = a / TAU_F * 60;
    /* Keep counting turns past either stop, so only coming back past it moves the hand. */
    if (turning) minutes += 60 * roundf((f->dial - minutes) / 60);
    f->dial = minutes;
    if (turning && fabsf(minutes - f->left / 60) < .65f) return;   /* play between minutes */
    minutes = clampf(floorf(minutes + .5f), 1, 60);
    f->left = f->total = minutes * 60;
    f->run = false;
}

static void focus_toggle(world_t *w)
{
    focus_t *f = &w->app.focus;
    if (f->run) {
        f->left = (float)fmax(0, f->end_at - w->clock);
        f->run = false;
    } else {
        if (f->left <= 0) f->left = f->total;       /* again */
        f->end_at = w->clock + f->left;
        f->run = true;
    }
    sound_note(f->run ? 620 : 420, .12f, WAVE_TRIANGLE, .3f, 0, 0);
}

/* ---------------------------------------------------------------- draw */

static const uint8_t PEN_YELLOW = 4, PEN_GREEN = 5, PEN_PINK = 8, PEN_SOFT = 9;

static void ink_touched(ink_t *ink, int x0, int y0, int x1, int y1)
{
    if (ink->x0 > ink->x1) {
        ink->x0 = (int16_t)x0, ink->y0 = (int16_t)y0, ink->x1 = (int16_t)x1, ink->y1 = (int16_t)y1;
    } else {
        if (x0 < ink->x0) ink->x0 = (int16_t)x0;
        if (y0 < ink->y0) ink->y0 = (int16_t)y0;
        if (x1 > ink->x1) ink->x1 = (int16_t)x1;
        if (y1 > ink->y1) ink->y1 = (int16_t)y1;
    }
    ink->edits++;
}

/* A round-ended line 13 wide, so a fast finger leaves no gaps. */
static void ink_line(ink_t *ink, float ax, float ay, float bx, float by, uint8_t pen)
{
    if (!ink->px) return;
    const float r = 6.5f;
    const int x0 = (int)clampf(floorf(fminf(ax, bx) - r), 0, INK_PX - 1), x1 = (int)clampf(ceilf(fmaxf(ax, bx) + r), 0, INK_PX - 1);
    const int y0 = (int)clampf(floorf(fminf(ay, by) - r), 0, INK_PX - 1), y1 = (int)clampf(ceilf(fmaxf(ay, by) + r), 0, INK_PX - 1);
    const float dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy, inv = len2 > 0 ? 1 / len2 : 0;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            const float px = x + .5f - ax, py = y + .5f - ay, t = clampf((px * dx + py * dy) * inv, 0, 1);
            const float ex = px - t * dx, ey = py - t * dy;
            if (ex * ex + ey * ey <= r * r) ink->px[y * INK_PX + x] = pen;
        }
    ink_touched(ink, x0, y0, x1, y1);
}

static void ink_clear(ink_t *ink)
{
    if (!ink->px) return;
    memset(ink->px, 0, INK_PX * INK_PX);
    ink_touched(ink, 0, 0, INK_PX - 1, INK_PX - 1);
}

/* the mock's creature, shown before anything has been drawn */
static void ink_sample(world_t *w)
{
    ink_t *ink = &w->app.ink;
    if (!ink->px) return;
    float px = 0, py = 0;
    for (int i = 0; i <= 40; i++) {
        const float a = TAU_F * i / 40, r = 72 + (i % 8 < 4 ? 10 : -6) * sinf(a * 4);
        const float qx = SCREEN_C + cosf(a) * r, qy = 218 + sinf(a) * r * .82f;
        if (i) ink_line(ink, px, py, qx, qy, PEN_GREEN);
        px = qx, py = qy;
    }
    for (int y = 160; y <= 276; y++)
        for (int x = 163; x <= 303; x++) {
            const float nx = (x + .5f - SCREEN_C) / 70, ny = (y + .5f - 218) / 58;
            if (nx * nx + ny * ny <= 1 && !ink->px[y * INK_PX + x]) ink->px[y * INK_PX + x] = PEN_SOFT;
        }
    ink_line(ink, 200, 150, 180, 108, PEN_YELLOW);
    ink_line(ink, 266, 150, 290, 108, PEN_YELLOW);
    ink_line(ink, 205, 282, 196, 312, PEN_PINK);
    ink_line(ink, 262, 282, 270, 312, PEN_PINK);
    w->app.draw.any = true;
}

static void draw_wake(world_t *w)
{
    draw_t *d = &w->app.draw;
    const ink_t *ink = &w->app.ink;
    if (!ink->px) return;
    int a = INK_PX, b = INK_PX, c = 0, e = 0;
    for (int y = 0; y < INK_PX; y += 2)
        for (int x = 0; x < INK_PX; x += 2)
            if (ink->px[y * INK_PX + x]) {
                if (x < a) a = x;
                if (y < b) b = y;
                if (x > c) c = x;
                if (y > e) e = y;
            }
    if (c <= a) {
        d->empty_msg = 1.8f;
        return;
    }
    d->bx = a - 2 < 0 ? 0 : a - 2;
    d->by = b - 2 < 0 ? 0 : b - 2;
    d->bw = c - a + 4 > INK_PX - d->bx ? INK_PX - d->bx : c - a + 4;
    d->bh = e - b + 4 > INK_PX - d->by ? INK_PX - d->by : e - b + 4;
    d->live = true;
    d->woke = w->now;
    w->wipe_at = w->now;
    w->wipe_x = SCREEN_C;
    w->wipe_y = 404;
    world_burst(w, SCREEN_C, SCREEN_C, 30, 300, BIT_RAINBOW);
    static const float tune[4] = { 392, 523, 659, 784 };
    for (int i = 0; i < 4; i++) sound_note(tune[i], .18f, WAVE_TRIANGLE, .3f, i * .08f, 0);
}

static void draw_down(world_t *w, float x, float y)
{
    draw_t *d = &w->app.draw;
    d->pen = false;
    if (d->live || y > 374 || hit(x, y, SCREEN_C - 140, 352, 90, 50)) return;
    if (hypotf(x - SCREEN_C, y - SCREEN_C) > 170 && y < SCREEN_C) {
        float closest = 99;
        for (int i = 0; i < 8; i++) {
            const float a = TAU_F / 2 + .42f + i * (TAU_F / 2 - .84f) / 7;
            const float m = hypotf(x - SCREEN_C - cosf(a) * 204, y - SCREEN_C - sinf(a) * 204);
            if (m < closest) closest = m, d->color = i + 1;
        }
        sound_note(700, .04f, WAVE_TRIANGLE, .3f, 0, 0);
        return;
    }
    d->pen = true;
    d->lx = x;
    d->ly = y;
    ink_line(&w->app.ink, x, y, x, y, (uint8_t)d->color);
    d->any = true;
}

static void draw_up(world_t *w, bool tap)
{
    draw_t *d = &w->app.draw;
    const float x = w->p.x, y = w->p.y;
    if (!tap || d->pen) return;
    if (d->live) {
        if (y > 380) {
            d->live = false;
            w->wipe_at = w->now;
            w->wipe_x = x;
            w->wipe_y = y;
        } else {
            world_burst(w, x, y, 8, 200, BIT_RAINBOW);
        }
    } else if (y > 374) {
        draw_wake(w);
    } else if (hit(x, y, SCREEN_C - 140, 352, 90, 50)) {
        ink_clear(&w->app.ink);
        d->any = false;
    }
}

/* ---------------------------------------------------------------- spinner */

#define SPIN_MAX       157.08f      /* 1,500 turns a minute */
#define SPIN_DRY         0.2f       /* friction: what stops it at the end, gently... */
#define SPIN_DRAG        0.04f      /* ...and what slows a fast one. A strong flick runs most of a minute. */
#define SPIN_BRAKE       2.5f       /* under a finger that does not move */
#define SPIN_THIRD     (TAU_F / 3)
#define SPIN_TICKS_MAX   12         /* a second; faster than that it whirrs */

static float wrap_turn(float a)
{
    while (a > TAU_F / 2) a -= TAU_F;
    while (a < -TAU_F / 2) a += TAU_F;
    return a;
}

static void spin_note(spinner_t *s, double t)
{
    if (s->npast == SPIN_SAMPLES) memmove(s->past, s->past + 1, sizeof s->past[0] * --s->npast);
    s->past[s->npast].turned = s->turned;
    s->past[s->npast++].t = t;
}

/* A weight passing the top is heard; so is the finger turning it slowly. */
static void spin_turn(spinner_t *s, float by)
{
    s->a += by;
    while (s->a >= TAU_F) s->a -= TAU_F;
    while (s->a < 0) s->a += TAU_F;
    const int third = (int)(s->a / SPIN_THIRD) % 3;
    if (third != s->third && fabsf(s->v) <= SPIN_TICKS_MAX * SPIN_THIRD)
        sound_note(1500, .018f, WAVE_SINE, .09f, 0, 900);
    s->third = third;
}

static void spin_down(world_t *w, float x, float y)
{
    spinner_t *s = &w->app.spin;
    s->touch = true;
    s->grab = false;
    s->finger = atan2f(y - SCREEN_C, x - SCREEN_C);
    s->before = s->v;
    s->turned = 0;
    s->npast = 0;
    spin_note(s, w->p.t_down);
}

static void spin_move(world_t *w, float x, float y)
{
    spinner_t *s = &w->app.spin;
    if (!s->touch) return;
    if (!s->grab) {
        if (w->p.moved < 8) return;     /* a resting finger wobbles; it is braking, not turning */
        s->grab = true;
        s->v = 0;
    }
    /* exactly with the finger, the short way round */
    const float now = atan2f(y - SCREEN_C, x - SCREEN_C), by = wrap_turn(now - s->finger);
    s->finger = now;
    s->turned += by;
    spin_turn(s, by);
    spin_note(s, w->p.t_move);
}

static void spin_up(world_t *w, double t)
{
    spinner_t *s = &w->app.spin;
    if (!s->touch) return;
    s->touch = false;
    if (!s->grab) return;
    s->grab = false;
    /* how fast the finger was going in its last tenth of a second */
    float fling = 0;
    const int last = s->npast - 1;
    if (last > 0 && t - s->past[last].t < .09) {
        int from = last - 1;
        while (from > 0 && s->past[last].t - s->past[from - 1].t <= .1) from--;
        const double span = s->past[last].t - s->past[from].t;
        if (span > .004) fling = (float)((s->past[last].turned - s->past[from].turned) / span);
    }
    /* quick flicks the same way add up */
    const bool add = fling * s->before > 0 && t - w->p.t_down < .35;
    s->v = clampf(add ? s->before + fling : fling, -SPIN_MAX, SPIN_MAX);
}

static void spin_step(world_t *w, float dt)
{
    spinner_t *s = &w->app.spin;
    if (s->touch && !s->grab) s->v *= expf(-SPIN_BRAKE * dt);
    if (!s->grab && s->v != 0) {
        const float slow = (SPIN_DRY + SPIN_DRAG * fabsf(s->v)) * dt;
        if (fabsf(s->v) <= slow || fabsf(s->v) < .02f) s->v = 0;
        else s->v -= s->v > 0 ? slow : -slow;
        spin_turn(s, s->v * dt);
    }
    const float speed = fabsf(s->v);
    /* a long spin ending makes the Brick on the hub dizzy for a moment */
    s->dizzy = fmaxf(0, s->dizzy - dt);
    if (speed > 8) s->spun_for += dt;
    if (s->v == 0 && !s->grab && s->spun_for > 0) {
        if (s->spun_for > 6) s->dizzy = 1;
        s->spun_for = 0;
    }
    if (speed > SPIN_TICKS_MAX * SPIN_THIRD) sound_whirr(70 + speed * 2, .035f);
    /* the streaks go round with it, but never so fast as to seem to go backwards */
    s->streak = fmodf(s->streak + clampf(s->v, -9, 9) * dt + TAU_F, TAU_F);
}

float spin_rpm(const spinner_t *s) { return fabsf(s->v) * 60 / TAU_F; }

/* ---------------------------------------------------------------- bubble wrap */

static void bubbles_fill(bubbles_t *bb)
{
    bb->n = 0;
    bb->redo = 0;
    bb->coming = false;
    for (int r = -3; r <= 3; r++)
        for (int c = -3; c <= 3; c++) {
            const int x = SCREEN_C + c * 64 + (r % 2 ? 32 : 0), y = SCREEN_C + r * 56;
            if (hypotf((float)(x - SCREEN_C), (float)(y - SCREEN_C)) < 188 && bb->n < BUBBLE_MAX) {
                bb->b[bb->n].x = (int16_t)x;
                bb->b[bb->n].y = (int16_t)y;
                bb->b[bb->n].gone = false;
                bb->b[bb->n].popped = 0;
                bb->b[bb->n].back = 0;
                bb->n++;
            }
        }
}

/* bits that are soon gone, so they do not keep the bubbles under them being redrawn */
static void short_burst(world_t *w, float x, float y, int n, float speed, int color)
{
    const int from = w->nbits;
    world_burst(w, x, y, n, speed, color);
    for (int i = from; i < w->nbits; i++) w->bits[i].life = .3f;
}

/* Pops everything the finger passed over on its way here, however fast it went. */
static void bubbles_pop(world_t *w, float x, float y)
{
    bubbles_t *bb = &w->app.bubbles;
    const float dx = x - bb->lx, dy = y - bb->ly, len2 = dx * dx + dy * dy;
    int popped = 0;
    for (int i = 0; i < bb->n; i++) {
        if (bb->b[i].gone) continue;
        const float t = len2 > 0 ? clampf(((bb->b[i].x - bb->lx) * dx + (bb->b[i].y - bb->ly) * dy) / len2, 0, 1) : 0;
        if (hypotf(bb->lx + t * dx - bb->b[i].x, bb->ly + t * dy - bb->b[i].y) >= 30) continue;
        bb->b[i].gone = true;
        bb->b[i].popped = 0;
        bb->redo |= (uint64_t)1 << i;
        /* one behind the other, so that a swipe is heard as a run of pops */
        sound_pop(180 + world_rnd(w) * 160, popped++ * .035f);
        short_burst(w, bb->b[i].x, bb->b[i].y, 3, 130, BIT_WATER);
    }
    bb->lx = x;
    bb->ly = y;
}

static void bubbles_step(world_t *w, float dt)
{
    bubbles_t *bb = &w->app.bubbles;
    bool all = true, waiting = false;
    float newest = 1e9f;
    for (int i = 0; i < bb->n; i++) {
        if (bb->coming && bb->b[i].back > 0) {
            if ((bb->b[i].back -= dt) <= 0) {
                bb->b[i].gone = false;
                bb->redo |= (uint64_t)1 << i;
            } else {
                waiting = true;
            }
        }
        if (!bb->b[i].gone) {
            all = false;
            continue;
        }
        if (bb->b[i].popped < 100) bb->b[i].popped += dt;
        newest = fminf(newest, bb->b[i].popped);
    }
    if (bb->coming) {
        bb->coming = waiting;
        return;
    }
    if (all && bb->n && newest > .7f) {
        /* a new sheet, in a quick wave from the middle: a bubble or two each frame */
        for (int i = 0; i < bb->n; i++) {
            const float d = hypotf((float)(bb->b[i].x - SCREEN_C), (float)(bb->b[i].y - SCREEN_C));
            int rank = 0;
            for (int j = 0; j < bb->n; j++) {
                const float e = hypotf((float)(bb->b[j].x - SCREEN_C), (float)(bb->b[j].y - SCREEN_C));
                rank += e < d || (e == d && j < i);
            }
            bb->b[i].back = .02f + .33f * (float)rank / (float)bb->n;
        }
        bb->coming = true;
        short_burst(w, SCREEN_C, SCREEN_C, 12, 300, BIT_RAINBOW);
    }
}

/* ---------------------------------------------------------------- controls and music */

static void controls_move(world_t *w, float y)
{
    controls_t *c = &w->app.ctl;
    const float v = clampf((358 - y) / 250, 0, 1);
    if (c->zone == 1) c->bright = (int)(fmaxf(.25f, v) * 100 + .5f);
    if (c->zone == 2) {
        c->volume = (int)(v * 100 + .5f);
        sound_set_volume(c->volume / 100.0f);
    }
}

static void controls_up(world_t *w, bool tap)
{
    controls_t *c = &w->app.ctl;
    if (c->zone) {
        c->zone = 0;
        return;
    }
    if (!tap) {
        if (w->p.y < w->p.sy - 50) world_go(w, VIEW_HOME, SCREEN_C, 440);
        return;
    }
    if (netview_controls_up(w, tap)) return;
    if (fabsf(w->p.x - SCREEN_C) >= 100) return;
    bool lit;
    if (fabsf(w->p.y - CONTROLS_QUIET_Y) < 30) {
        c->quiet = !c->quiet;
        sound_set_quiet(c->quiet);
        sound_note(600, .08f, WAVE_TRIANGLE, .3f, 0, 0);
    } else if (fabsf(w->p.y - CONTROLS_LINK_Y) < 30 && linkview_pill(w, &lit)) {
        linkview_pill_up(w);
    }
}

int songs_count(void) { return music_count(); }

song_t song_at(int i)
{
    static const song_t tune[MUSIC_TRACKS] = {
        { "Low tide", "Calm, for focus", 0x80CDFF },
        { "Brick by brick", "Upbeat", 0xFFDA6B },
        { "Desert drive", "Late night", 0xFC86AE },
    };
    const char *title = music_title(i);
    if (title) return (song_t){ title, music_about(i), tune[i % MUSIC_TRACKS].color };
    return tune[i >= 0 && i < MUSIC_TRACKS ? i : 0];
}

static void music_up(world_t *w, bool tap)
{
    const float x = w->p.x - SCREEN_C;
    if (!tap || w->p.y < 310) return;
    if (fabsf(x) < 50) {
        if (music_playing()) music_pause();
        else music_play(music_track());
        return;
    }
    const int next = (music_track() + (x > 0 ? 1 : songs_count() - 1)) % songs_count();
    if (music_playing()) music_play(next);
    else music_select(next);
}

/* ---------------------------------------------------------------- music bars */

/*
 * The Music screen's bars move in steps of 4 px, the odd ones and the even ones in turn, each
 * 30 times a second. The small ones round home and the app menu move 15 times a second.
 */
#define BARS_TICK       (1.0f / 60)
#define BARS_SMALL_TICK (1.0f / 30)

static void bars_set(world_t *w, int half)
{
    const bool on = music_playing();
    const float level = on ? music_level() : 0, t = (float)fmod(w->now, 6.2831853 * 5);
    for (int i = half; i < BARS_MAX; i += 2) {
        float v = on ? fabsf(sinf(i * .9f + t * 4) * cosf(i * .37f - t * 2.6f)) * (.35f + level) : .04f;
        v = fminf(1, v);
        w->bars.len[i] = (uint8_t)(4 * (int)((6 + v * 46) / 4 + .5f));
        w->bars.alpha[i] = (uint8_t)(floorf((.45f + v * .55f) * 8) / 8 * 255 + .5f);
    }
}

static void bars_set_small(world_t *w, int half)
{
    const float level = music_level(), t = (float)fmod(w->now, 6.2831853);
    for (int i = half; i < BARS_SMALL; i += 2)
        w->bars.small[i] = (uint8_t)((3 + level * 10 * fabsf(sinf(i * 2.3f + t * 5))) * 4 + .5f);
}

/* how many turns are due, never more than one for each half */
static int bars_due(float *clock, float tick, float dt)
{
    int due = 0;
    *clock += dt;
    while (*clock > tick * .9f && due < 2) {
        *clock -= tick;
        due++;
    }
    if (*clock > tick) *clock = 0;
    return due;
}

static void bars_step(world_t *w, float dt)
{
    for (int n = bars_due(&w->bars.clock, BARS_TICK, dt); n > 0; n--, w->bars.half ^= 1)
        bars_set(w, w->bars.half);
    for (int n = bars_due(&w->bars.small_clock, BARS_SMALL_TICK, dt); n > 0; n--, w->bars.small_half ^= 1)
        bars_set_small(w, w->bars.small_half);
}

/* ---------------------------------------------------------------- the whole lot */

void apps_init(world_t *w)
{
    apps_t *a = &w->app;
    calc_clear(&a->calc);
    a->calc.hot = -1;
    a->focus.left = a->focus.total = 1500;
    a->draw.color = 3;
    a->ctl.bright = 95;
    a->ctl.volume = 60;
    a->ctl.battery = -1;
    a->ink.x0 = 1;              /* nothing changed */
    a->ink.x1 = 0;
    bubbles_fill(&a->bubbles);
    bars_set(w, 0);
    bars_set(w, 1);
    bars_set_small(w, 0);
    bars_set_small(w, 1);
}

void apps_enter(world_t *w, view_t view)
{
    apps_t *a = &w->app;
    switch (view) {
    case VIEW_BALANCE: balance_enter(&a->bal); break;
    case VIEW_CALC: a->calc.hot = -1; break;
    case VIEW_FOCUS: a->focus.rim = false; break;
    case VIEW_DRAW:
        a->draw.live = a->draw.pen = false;
        a->draw.empty_msg = 0;
        if (!a->draw.any && !a->draw.offered) ink_sample(w);
        a->draw.offered = true;
        break;
    case VIEW_SPINNER:
        a->spin = (spinner_t){ .a = a->spin.a, .third = a->spin.third };
        break;
    case VIEW_BUBBLES: bubbles_fill(&a->bubbles); break;
    case VIEW_CONTROLS: a->ctl.zone = 0; break;
    default: break;
    }
}

void apps_leave(world_t *w, view_t view)
{
    if (view == VIEW_DRAW) w->app.draw.pen = false;
    if (view == VIEW_CONTROLS) w->app.ctl.zone = 0;
    if (view == VIEW_CALC) w->app.calc.hot = -1;
    if (view == VIEW_SETUP) netview_leave(w);
    if (view == VIEW_LINK) linkview_leave(w);
}

void apps_step(world_t *w, float dt)
{
    netview_step(w, dt);
    linkview_step(w);
    bars_step(w, dt);
    switch (w->view) {
    case VIEW_BALANCE: balance_step(w, dt); break;
    case VIEW_SPINNER: spin_step(w, dt); break;
    case VIEW_BUBBLES: bubbles_step(w, dt); break;
    case VIEW_DRAW: w->app.draw.empty_msg = fmaxf(0, w->app.draw.empty_msg - dt); break;
    default: break;
    }
}

void apps_down(world_t *w, float x, float y)
{
    apps_t *a = &w->app;
    switch (w->view) {
    case VIEW_SPINNER: spin_down(w, x, y); break;
    case VIEW_BALANCE:
        a->bal.take = 0;    /* a new finger can tip the device again */
        a->bal.press = 0;
        break;
    case VIEW_CALC:
        a->calc.hot = calc_key(x, y);
        if (a->calc.hot >= 0) sound_note(420.0f + a->calc.hot * 22, .05f, WAVE_TRIANGLE, .3f, 0, 0);
        break;
    case VIEW_FOCUS:
        a->focus.rim = hypotf(x - SCREEN_C, y - SCREEN_C) > 160;
        if (a->focus.rim) focus_set_from(&a->focus, x, y, false);
        break;
    case VIEW_DRAW: draw_down(w, x, y); break;
    case VIEW_BUBBLES:
        a->bubbles.lx = x;
        a->bubbles.ly = y;
        bubbles_pop(w, x, y);
        break;
    case VIEW_CONTROLS:
        a->ctl.zone = x < 120 ? 1 : x > 346 ? 2 : 0;
        if (a->ctl.zone) controls_move(w, y);
        break;
    default: break;
    }
}

void apps_move(world_t *w, float x, float y)
{
    apps_t *a = &w->app;
    switch (w->view) {
    case VIEW_SPINNER: spin_move(w, x, y); break;
    case VIEW_FOCUS:
        if (a->focus.rim && hypotf(x - SCREEN_C, y - SCREEN_C) > 140) focus_set_from(&a->focus, x, y, true);
        break;
    case VIEW_DRAW:
        if (a->draw.pen) {
            ink_line(&a->ink, a->draw.lx, a->draw.ly, x, y, (uint8_t)a->draw.color);
            a->draw.lx = x;
            a->draw.ly = y;
        }
        break;
    case VIEW_BUBBLES: bubbles_pop(w, x, y); break;
    case VIEW_CONTROLS:
        if (a->ctl.zone) controls_move(w, y);
        break;
    default: break;
    }
}

void apps_up(world_t *w, bool tap)
{
    apps_t *a = &w->app;
    switch (w->view) {
    case VIEW_BALANCE:
        if (tap && a->bal.press >= 0) {
            a->bal.take = BAL_WAIT_S + BAL_STEADY_S;
            a->bal.sum[0] = a->bal.sum[1] = a->bal.sum[2] = 0;
        }
        a->bal.press = -1;
        break;
    case VIEW_CALC: {
        const int k = calc_key(w->p.x, w->p.y);
        a->calc.hot = -1;
        if (k >= 0) calc_press(&a->calc, KEYS[k]);
        break;
    }
    case VIEW_FOCUS:
        if (tap && !a->focus.rim) focus_toggle(w);
        a->focus.rim = false;
        break;
    case VIEW_DRAW: draw_up(w, tap); break;
    case VIEW_SPINNER: spin_up(w, w->p.t_up); break;
    case VIEW_MUSIC: music_up(w, tap); break;
    case VIEW_CONTROLS: controls_up(w, tap); break;
    case VIEW_SETUP: netview_up(w, tap); break;
    case VIEW_LINK: linkview_up(w, tap); break;
    default: break;
    }
}

bool world_background(world_t *w, double clock, float dt)
{
    apps_t *a = &w->app;
    w->clock = clock;
    (void)dt;
    focus_t *f = &a->focus;
    if (!f->run) return false;
    f->left = (float)fmax(0, f->end_at - clock);
    if (f->left > 0) return false;
    f->run = false;
    world_burst(w, SCREEN_C, SCREEN_C, 40, 320, BIT_RAINBOW);   /* seen on whatever screen is up */
    if (w->dozing) w->resume = VIEW_FOCUS;                      /* and waking shows the timer */
    for (int i = 0; i < 3; i++) {
        sound_note(660, .2f, WAVE_TRIANGLE, .35f, i * .8f, 0);
        sound_note(880, .3f, WAVE_TRIANGLE, .35f, i * .8f + .3f, 0);
    }
    return true;
}

bool world_busy(const world_t *w)
{
    /* somebody keeping the ball in the middle barely moves the device; a spinner going is in use */
    if (netview_busy(w) || linkview_busy(w)) return true;   /* a code must stay up while the phone is used */
    if (talkui_busy(w)) return true;
    return (w->view == VIEW_BALANCE && w->in_hand) || (w->view == VIEW_SPINNER && w->app.spin.v != 0);
}

bool world_moving_fast(const world_t *w)
{
    if (music_playing()) return true;                       /* the bars round the rim */
    if (w->view == VIEW_FLAPPY) return w->game.run;
    if (w->view == VIEW_SPINNER) return w->app.spin.v != 0;
    if (w->view == VIEW_BALANCE) return w->in_hand;
    if (w->view == VIEW_APPS && w->now - w->ring_at < .6) return true;
    if (world_icons_leaving(w)) return true;
    return w->view == VIEW_HOME                             /* thrown, or things flying about it */
           && (w->b.free || w->b.held || fabsf(w->b.vx) + fabsf(w->b.vy) > 40 || w->nbits > 0 || w->fun.nfx > 0);
}

void world_set_ink(world_t *w, uint8_t *ink)
{
    w->app.ink.px = ink;
    if (!ink) return;
    for (int i = 0; i < INK_PX * INK_PX; i++)
        if (ink[i]) {
            w->app.draw.any = true;
            break;
        }
}

void world_set_ink_copy(world_t *w, uint8_t *left)
{
    w->app.ink.left_px = left;
}

bool world_load_ink(world_t *w, const uint8_t *data, size_t len)
{
    if (!w->app.ink.px || !ink_unpack(data, len, w->app.ink.px)) return false;
    world_set_ink(w, w->app.ink.px);
    w->app.draw.offered = true;     /* a kept page is shown as it was left, empty or not */
    return true;
}

void world_keep(const world_t *w, kept_t *k)
{
    const apps_t *a = &w->app;
    memset(k, 0, sizeof *k);
    memcpy(k->pet, a->old_pet, sizeof k->pet);
    k->balance_best_ms = a->old_best_ms;
    k->bright = (uint8_t)a->ctl.bright;
    k->volume = (uint8_t)a->ctl.volume;
    k->quiet = a->ctl.quiet;
    k->track = (uint8_t)music_track();
    k->up_votes = (int8_t)a->ctl.up_votes;
}

void world_restore(world_t *w, const kept_t *k)
{
    apps_t *a = &w->app;
    memcpy(a->old_pet, k->pet, sizeof a->old_pet);
    /* a best saved before the level had its own record, loaded after this; the longer one counts */
    a->old_best_ms = k->balance_best_ms;
    a->bal.best = k->balance_best_ms / 1000.0f;
    if (k->bright >= 25 && k->bright <= 100) {      /* zero: nothing was ever saved */
        a->ctl.bright = k->bright;
        a->ctl.volume = k->volume <= 100 ? k->volume : 60;
        a->ctl.quiet = k->quiet;
    }
    a->ctl.up_votes = k->up_votes > FACE_VOTES_MAX ? FACE_VOTES_MAX : k->up_votes < -FACE_VOTES_MAX ? -FACE_VOTES_MAX : k->up_votes;
    sound_set_volume(a->ctl.volume / 100.0f);
    sound_set_quiet(a->ctl.quiet);
    if (k->track < songs_count()) music_select(k->track);
}

/* The level has its own record, so kept_t keeps its size and nothing saved before is lost. */
void world_keep_level(const world_t *w, level_kept_t *k)
{
    const apps_t *a = &w->app;
    memset(k, 0, sizeof *k);
    k->used = a->level_used;
    k->set = a->level_set;
    if (a->level_set)
        for (int i = 0; i < 3; i++) k->g[i] = (int16_t)lroundf(a->level[i] * 10000);
    k->best_ms = (uint32_t)(a->bal.best * 1000);
}

void world_restore_level(world_t *w, const level_kept_t *k)
{
    apps_t *a = &w->app;
    float g[3] = { k->g[0] / 10000.0f, k->g[1] / 10000.0f, k->g[2] / 10000.0f };
    a->level_used = k->used != 0;
    a->level_set = k->set != 0 && unit3(g);
    if (a->level_set) memcpy(a->level, g, sizeof a->level);
    /* the longer of the two: older firmware, put back for a while, writes only the old record */
    a->bal.best = fmaxf(a->bal.best, k->best_ms / 1000.0f);
}

/* ---------------------------------------------------------------- keeping the drawing */

size_t ink_pack(const uint8_t *ink, uint8_t *out, size_t room)
{
    size_t n = 0;
    for (int i = 0; i < INK_PX * INK_PX;) {
        int run = 1;
        while (run < 65535 && i + run < INK_PX * INK_PX && ink[i + run] == ink[i]) run++;
        if (n + 3 > room) return 0;
        out[n++] = (uint8_t)run;
        out[n++] = (uint8_t)(run >> 8);
        out[n++] = ink[i];
        i += run;
    }
    return n;
}

bool ink_take(ink_keep_t *k, const ink_t *ink, size_t room)
{
    const uint8_t *page = ink->left_px;     /* only the page as it was left, never the one being drawn on */
    if (!page || ink->left_at <= k->taken) return true;
    k->taken = ink->left_at;
    const size_t n = ink_pack(page, k->spare, room);    /* a cleared page packs small and is kept too */
    if (!n) return false;                               /* one still waiting to be written stays */
    uint8_t *const was = k->held;
    k->held = k->spare;
    k->spare = was;
    k->len = n;
    k->retry_at = 0;                            /* a new page does not wait out an old failure */
    return true;
}

bool ink_write_due(const ink_keep_t *k, int64_t now_us)
{
    return k->len > 0 && now_us >= k->retry_at;
}

void ink_wrote(ink_keep_t *k, bool ok, int64_t now_us)
{
    if (ok) k->len = 0;
    else k->retry_at = now_us + INK_RETRY_US;
}

bool ink_unpack(const uint8_t *data, size_t len, uint8_t *ink)
{
    int at = 0;
    size_t n;
    for (n = 0; n + 3 <= len; n += 3) {
        const int run = data[n] | data[n + 1] << 8;
        if (!run || run > INK_PX * INK_PX - at || data[n + 2] > INK_COLORS) break;
        memset(ink + at, data[n + 2], (size_t)run);
        at += run;
    }
    if (at == INK_PX * INK_PX && n == len) return true;    /* every record used, none left over */
    memset(ink, 0, INK_PX * INK_PX);
    return false;
}
