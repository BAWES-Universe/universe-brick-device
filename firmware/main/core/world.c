#include "world.h"

#include <math.h>
#include <string.h>

#include "sound.h"
#include "world_int.h"

#define TAU_F 6.2831853f
#define MAX_STEP (1.0f / 60.0f)   /* movement is worked out in steps no longer than this */
#define GAME_STEP (1.0f / 120.0f) /* so the game plays the same at any frame rate */
#define MAX_FRAME .1f             /* a longer stall than this slows time instead of jumping */

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

/* xorshift: its own generator so tests can repeat a run exactly */
static float rnd(world_t *w);
float world_rnd(world_t *w) { return rnd(w); }
static float rnd(world_t *w)
{
    uint32_t x = w->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    w->rng = x;
    return (float)(x >> 8) / 16777216.0f;
}

void world_init(world_t *w, scene_t scene, int color, uint32_t seed)
{
    memset(w, 0, sizeof *w);
    w->b.x = SCREEN_C;
    w->b.y = HOME_Y;
    w->scene = (unsigned)scene < SCENE_COUNT ? scene : SCENE_SUNSET;
    w->color = color >= 0 && color < BRICK_COLORS ? color : 0;
    w->blink_t = 2.0f;
    w->sel = SEL_NONE;
    w->wipe_at = -9;
    w->rng = seed ? seed : 0x42524943u;
    w->pose.face = FACE_REST;
    w->pose.x = w->b.x;
    w->pose.y = w->b.y;
    apps_init(w);
}

bool world_on_brick(const world_t *w, float x, float y)
{
    return fabsf(x - w->b.x) < 94 && y > w->b.y - 150 && y < w->b.y + 18;
}

static void physics(world_t *w, float dt)
{
    brick_body_t *b = &w->b;
    const float tilt = hypotf(w->tilt_x, w->tilt_y);

    if (b->held) {
        b->vx += ((w->p.x - b->x) * 420 - b->vx * 32) * dt;
        b->vy += ((w->p.y + BRICK_MID - b->y) * 420 - b->vy * 32) * dt;
    } else if (tilt > .12f || b->free) {
        b->vx += w->tilt_x * 1500 * dt;
        b->vy += w->tilt_y * 1500 * dt;
        const float f = expf(-1.5f * dt);
        b->vx *= f;
        b->vy *= f;
        if (tilt <= .12f && hypotf(b->vx, b->vy) < 45) b->free = false;
    } else {
        b->vx += ((HOME_X - b->x) * 130 - b->vx * 14) * dt;
        b->vy += ((HOME_Y - b->y) * 130 - b->vy * 14) * dt;
    }
    b->x += b->vx * dt;
    b->y += b->vy * dt;

    /* bounce off the round rim */
    const float x = b->x - SCREEN_C, y = b->y - BRICK_MID - SCREEN_C, d = hypotf(x, y);
    if (d > BOUNCE_R) {
        const float nx = x / d, ny = y / d, v = b->vx * nx + b->vy * ny;
        b->x -= nx * (d - BOUNCE_R);
        b->y -= ny * (d - BOUNCE_R);
        if (v > 0) {
            b->vx -= 1.65f * v * nx;
            b->vy -= 1.65f * v * ny;
            if (v > 150) {
                b->qv += fminf(9, v / 90);
                sound_note(150 + v / 6, .07f, WAVE_TRIANGLE, .3f, 0, 0);
                w->blink_t = .1f;
            }
        }
    }
    b->qv += (-b->q * 380 - b->qv * 11) * dt;
    b->q = clampf(b->q + b->qv * dt, -.28f, .32f);
    b->pet = fmaxf(0, b->pet - dt * .8f);
    b->tk = fmaxf(0, b->tk - dt * 1.2f);
}

/* ------------------------------------------------------------ Flappy Brick */

static void flappy_reset(world_t *w)
{
    flappy_t *f = &w->game;
    f->y = 210;
    f->v = 0;
    f->run = f->dead = false;
    f->score = 0;
    for (int i = 0; i < WALLS; i++) {
        f->wall[i].x = 430 + i * 190.0f;
        f->wall[i].gap = (float)(215 + (i * 47) % 60 - 20);
    }
}

void world_burst(world_t *w, float x, float y, int n, float speed, int color)
{
    for (int i = 0; i < n && w->nbits < MAX_BITS; i++) {
        const float a = rnd(w) * TAU_F, s = speed * (.4f + rnd(w) * .6f);
        const float life = .7f + rnd(w) * .6f, size = 5 + rnd(w) * 6;
        w->bits[w->nbits++] = (brick_bit_t){ x, y, cosf(a) * s, sinf(a) * s - speed * .5f,
                                             life, size, (uint8_t)(color < 0 ? i % 5 : color) };
    }
}

static void flappy_hit(world_t *w)
{
    flappy_t *f = &w->game;
    f->dead = true;
    f->dead_at = w->now;
    f->run = false;
    world_burst(w, FLAPPY_X, f->y, 18, 300, BIT_RAINBOW);
    sound_note(180, .3f, WAVE_SAW, .2f, 0, 60);
}

static void flappy_step(world_t *w, float dt)
{
    flappy_t *f = &w->game;
    if (!f->run || f->dead) return;
    f->v += 1050 * dt;
    f->y += f->v * dt;
    for (int i = 0; i < WALLS; i++) {
        const float was = f->wall[i].x;
        f->wall[i].x -= 150 * dt;
        if (was >= FLAPPY_X && f->wall[i].x < FLAPPY_X) {
            f->score++;
            sound_note(780, .09f, WAVE_SQUARE, .1f, 0, 0);
            if (f->score > f->best) f->best = f->score;
        }
        if (f->wall[i].x < -70) {
            f->wall[i].x += WALLS * 190;
            f->wall[i].gap = floorf(180 + rnd(w) * 100);
        }
        if (fabsf(f->wall[i].x - FLAPPY_X) < 56 && fabsf(f->y - f->wall[i].gap) > 62) {
            flappy_hit(w);
            return;
        }
    }
    if (f->y > 430 || f->y < 10) flappy_hit(w);
}

static void flappy_tap(world_t *w)
{
    flappy_t *f = &w->game;
    if (f->dead) {
        if (w->now - f->dead_at < .5) return;     /* a late tap does not restart by accident */
        flappy_reset(w);
    }
    f->run = true;
    f->v = -370;
    sound_note(420, .07f, WAVE_TRIANGLE, .2f, 0, 620);
}

/* ------------------------------------------------------------ moving between screens */

void world_app_spot(int i, float *x, float *y)
{
    const float a = -TAU_F / 4 + TAU_F * (float)i / APP_COUNT;
    *x = SCREEN_C + cosf(a) * APPS_R;
    *y = SCREEN_C + sinf(a) * APPS_R;
}

const char *world_app_name(int i)
{
    static const char *const name[APP_COUNT] = {
        "Balance", "Draw", "Music", "Calculator", "Focus", "Pet", "Flappy Brick", "Bubble wrap",
    };
    return i >= 0 && i < APP_COUNT ? name[i] : "";
}

static int ring_near(float x, float y)
{
    if (hypotf(x - SCREEN_C, y - SCREEN_C) < 100) return SEL_HOME;
    int best = SEL_NONE;
    float closest = 62;
    for (int i = 0; i < APP_COUNT; i++) {
        float sx, sy;
        world_app_spot(i, &sx, &sy);
        const float d = hypotf(x - sx, y - sy);
        if (d < closest) {
            closest = d;
            best = i;
        }
    }
    return best;
}

static void ring_point(world_t *w, float x, float y)
{
    const int n = ring_near(x, y);
    if (n != w->sel && n >= 0) sound_note(500.0f + n * 40, .04f, WAVE_TRIANGLE, .3f, 0, 0);
    w->sel = n;
}

/* The change of screen itself: no sound, and the app is left as it was. */
static void show(world_t *w, view_t view, float x, float y)
{
    if (w->view == VIEW_FLAPPY) w->game.run = false;     /* leaving ends the round */
    apps_leave(w, w->view);
    /* asked for here, so that a doze too short for the saving task to see is still kept */
    ink_t *ink = &w->app.ink;
    if (w->view == VIEW_DRAW && ink->edits != ink->left_at) {
        ink->left_at = ink->edits;
        if (ink->px && ink->left_px) memcpy(ink->left_px, ink->px, INK_PX * INK_PX);
    }
    w->view = view;
    w->wipe_at = w->now;
    w->wipe_x = x;
    w->wipe_y = y;
    w->nbits = 0;
    w->p.on = false;                   /* a finger already down does not act on the new screen */
    w->b.held = w->b.grab = false;
    w->sel = SEL_NONE;
    if (view == VIEW_APPS) w->ring_at = w->now;
    if (view == VIEW_FLAPPY) flappy_reset(w);
}

void world_go(world_t *w, view_t view, float x, float y)
{
    if (view == w->view) return;
    show(w, view, x, y);
    apps_enter(w, view);
    sound_note(520, .06f, WAVE_TRIANGLE, .3f, 0, 0);
}

void world_button(world_t *w, bool pressed, double t)
{
    if (!pressed) {
        /* held since start-up does not count: it has to be seen up first */
        if (w->button_down && t - w->button_since < 1.0) {
            const bool app = w->view >= VIEW_FIRST_APP && w->view < VIEW_FIRST_APP + APP_COUNT;
            const view_t to = w->view == VIEW_HOME ? VIEW_APPS : app ? VIEW_APPS : VIEW_HOME;
            world_go(w, to, SCREEN_C, SCREEN_C);
        }
        w->button_seen_up = true;
        w->button_down = false;
    } else if (w->button_seen_up && !w->button_down) {
        w->button_down = true;
        w->button_since = t;
    }
}

static void step_bits(world_t *w, float dt)
{
    for (int i = w->nbits - 1; i >= 0; i--) {
        brick_bit_t *p = &w->bits[i];
        p->life -= dt;
        if (p->life < 0) {
            *p = w->bits[--w->nbits];
            continue;
        }
        p->vy += 620 * dt;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
    }
}

void world_step(world_t *w, float dt)
{
    if (!(dt > .001f)) dt = .001f;      /* also catches zero, negative and not-a-number */
    if (dt > MAX_FRAME) dt = MAX_FRAME;
    w->now += (double)dt;
    w->dizzy = fmaxf(0, w->dizzy - dt);

    const float ease = fminf(1, dt * 12);
    w->tilt_x += (w->tilt_tx - w->tilt_x) * ease;
    w->tilt_y += (w->tilt_ty - w->tilt_y) * ease;
    w->level_x += (w->level_tx - w->level_x) * ease;
    w->level_y += (w->level_ty - w->level_y) * ease;

    if (w->view == VIEW_FLAPPY) {
        const int n = (int)ceilf(dt / GAME_STEP);
        for (int i = 0; i < n; i++) flappy_step(w, dt / (float)n);
    }
    apps_step(w, dt);
    if (w->view != VIEW_HOME) {
        step_bits(w, dt);
        return;
    }

    const int n = (int)ceilf(dt / MAX_STEP);
    for (int i = 0; i < n; i++) physics(w, dt / (float)n);

    brick_body_t *b = &w->b;
    const float now = (float)fmod(w->now, 3600.0 * 24);
    brick_face_t face = FACE_REST;
    float dx = 0, dy = 0;
    float lean = clampf(-b->vx * .00025f + w->tilt_x * .12f, -.2f, .2f);

    w->blink_t -= dt;
    if (w->blink_t < -.12f) w->blink_t = 2.5f + rnd(w) * 3;
    bool blink = w->blink_t < 0;

    if (w->p.on) {
        dx = clampf((w->p.x - b->x) / 45, -3, 3);
        dy = clampf((w->p.y - b->y + 70) / 60, -2, 1);
    } else {
        dx = 2 * floorf(sinf(now * .45f) + .5f) * (sinf(now * .9f) > .6f ? 1.0f : 0.0f);
    }

    if (b->held) face = FACE_WAIT;
    else if (b->free) face = hypotf(b->vx, b->vy) > 420 ? FACE_SQUEEZE : FACE_OPEN;
    if (b->pet > .4f) {
        face = FACE_HAPPY;
        blink = false;
        lean = .07f * sinf(now * 8);
        if (rnd(w) < dt * 4 && w->nbits < MAX_BITS)
            w->bits[w->nbits++] = (brick_bit_t){ b->x + rnd(w) * 100 - 50, b->y - 140, 0, -260, .7f, 9, 0 };
    }
    if (b->tk > .5f) {
        face = FACE_SQUEEZE;
        blink = false;
        lean = .1f * sinf(now * 42);
    }
    if (w->dizzy > 0) {
        face = FACE_DIZZY;
        blink = false;
        lean = .12f * sinf(now * 9);
    }
    if (blink) face = FACE_BLINK;

    if (w->dozing) {
        face = FACE_BLINK;
        dx = dy = lean = 0;
        if (rnd(w) < dt * .8f && w->nbits < MAX_BITS)
            w->bits[w->nbits++] = (brick_bit_t){ b->x + 56, b->y - 130, 20, -330, 1.0f, 8, 5 };
    }

    const float breathe = 1 + .012f * sinf(now * 1.7f);
    w->pose.face = face;
    w->pose.x = b->x;
    w->pose.y = b->y;
    w->pose.q = b->q - (breathe - 1);
    w->pose.lean = lean;
    w->pose.dx = (int)floorf(dx + .5f);
    w->pose.dy = (int)floorf(dy + .5f);

    step_bits(w, dt);
}

void world_touch_down(world_t *w, float x, float y, double t)
{
    w->p = (brick_pointer_t){ .on = true, .x = x, .y = y, .sx = x, .sy = y, .t_down = t, .t_move = t };
    w->b.grab = false;
    if (w->view == VIEW_HOME) w->b.grab = world_on_brick(w, x, y);
    else if (w->view == VIEW_APPS) ring_point(w, x, y);
    else if (w->view == VIEW_FLAPPY) flappy_tap(w);
    else apps_down(w, x, y);
}

void world_touch_move(world_t *w, float x, float y, double t)
{
    brick_pointer_t *p = &w->p;
    brick_body_t *b = &w->b;
    if (!p->on || (x == p->x && y == p->y)) return;   /* a repeated reading is not movement */

    const float d = hypotf(x - p->x, y - p->y);
    const float h = (float)fmax(.004, t - p->t_move);
    p->vx += ((x - p->x) / h - p->vx) * .5f;
    p->vy += ((y - p->y) / h - p->vy) * .5f;
    p->x = x;
    p->y = y;
    p->moved += d;
    p->t_move = t;

    if (w->view == VIEW_APPS) ring_point(w, x, y);
    else if (w->view != VIEW_HOME) apps_move(w, x, y);
    if (w->view != VIEW_HOME || !b->grab) return;
    const float speed = hypotf(p->vx, p->vy);
    if (!b->held && world_on_brick(w, x, y)) {
        const int s = p->vx > 0 ? 1 : p->vx < 0 ? -1 : 0;
        if (speed > 450) {
            /* fast, back and forth: tickle. Only fast strokes set the direction, because a
               finger slows down as it turns and that must not swallow the turn. */
            if (s && s != b->dir) b->tk = fminf(1.4f, b->tk + .24f);
            if (s) b->dir = s;
        } else {
            b->pet = fminf(1.2f, b->pet + d * .009f);                  /* slow stroke: pet */
        }
    } else if (!b->held && b->tk < .4f) {
        b->held = true;                                                /* dragged off itself: picked up */
    }
}

/* A swipe that did not start on the Brick: up opens the ring, sideways changes the scene. */
static void swipe(world_t *w, float x, float y)
{
    if (y < -60 && fabsf(y) > fabsf(x)) world_go(w, VIEW_APPS, SCREEN_C, 440);
    else if (y > 60 && fabsf(y) > fabsf(x)) world_go(w, VIEW_CONTROLS, SCREEN_C, 20);
    else if (fabsf(x) > 70) w->scene = (scene_t)((w->scene + (x < 0 ? 1 : SCENE_COUNT - 1)) % SCENE_COUNT);
}

void world_touch_up(world_t *w, double t)
{
    brick_pointer_t *p = &w->p;
    brick_body_t *b = &w->b;
    if (!p->on) return;
    p->on = false;

    if (w->view == VIEW_APPS) {
        const int s = ring_near(p->x, p->y);
        w->sel = SEL_NONE;
        if (s == SEL_HOME) {
            world_go(w, VIEW_HOME, SCREEN_C, SCREEN_C);
        } else if (s >= 0) {
            float sx, sy;
            world_app_spot(s, &sx, &sy);
            world_go(w, (view_t)(VIEW_FIRST_APP + s), sx, sy);
        }
        return;
    }
    const bool tap = p->moved < 16 && t - p->t_down < .6;
    if (w->view != VIEW_HOME) {
        apps_up(w, tap);
        return;
    }

    if (b->held) {
        b->held = false;
        b->free = true;
        const float k = t - p->t_move > .09 ? 0.0f : 1.0f;    /* held still before letting go: no fling */
        b->vx = clampf(p->vx * k, -1700, 1700);
        b->vy = clampf(p->vy * k, -1700, 1700);
        return;
    }
    if (!b->grab && !tap) {
        swipe(w, p->x - p->sx, p->y - p->sy);
        return;
    }
    if (tap && b->grab) {
        b->qv += 6;                       /* poke */
        sound_note(260, .09f, WAVE_TRIANGLE, .3f, 0, 430);
        b->vx += (b->x - p->x) * 3;
    }
}

void world_set_tilt(world_t *w, float x, float y)
{
    if (!isfinite(x) || !isfinite(y)) return;
    w->tilt_tx = clampf(x, -1, 1);
    w->tilt_ty = clampf(y, -1, 1);
}

void world_shake(world_t *w)
{
    /* in these, hard movement is part of using them, or would lose something */
    if (w->view == VIEW_BALANCE || w->view == VIEW_DRAW || w->view == VIEW_FLAPPY) return;
    world_go(w, VIEW_HOME, SCREEN_C, SCREEN_C);
    w->dizzy = 2.4f;
    w->b.qv += 4;
    static const float tune[4] = { 500, 440, 380, 320 };
    for (int i = 0; i < 4; i++) sound_note(tune[i], .1f, WAVE_TRIANGLE, .25f, i * .1f, 0);
}

void world_set_level(world_t *w, float x, float y)
{
    if (!isfinite(x) || !isfinite(y)) return;
    w->level_tx = clampf(x, -2, 2);
    w->level_ty = clampf(y, -2, 2);
}

void world_doze(world_t *w)
{
    w->resume = w->view >= VIEW_FIRST_APP && w->view < VIEW_FIRST_APP + APP_COUNT ? w->view : VIEW_HOME;
    if (w->view != VIEW_HOME) show(w, VIEW_HOME, SCREEN_C, SCREEN_C);
    w->p.on = false;
    w->b.held = w->b.grab = false;
    w->dozing = true;
    w->dizzy = 0;
    w->b.pet = w->b.tk = 0;
}

void world_wake(world_t *w)
{
    if (!w->dozing) return;
    w->dozing = false;
    w->blink_t = 2.0f;
    w->b.qv += 5;
    /* the sleep squares go; the timer's confetti, if it is what woke us, stays */
    int kept = 0;
    for (int i = 0; i < w->nbits; i++)
        if (w->bits[i].color != BIT_SLEEP) w->bits[kept++] = w->bits[i];
    if (w->resume != VIEW_HOME) show(w, w->resume, SCREEN_C, SCREEN_C);     /* as it was left */
    w->nbits = kept;
    w->resume = VIEW_HOME;
}
