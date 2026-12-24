#include "world.h"

#include <math.h>
#include <string.h>

#include "sound.h"
#include "world_int.h"

#define TAU_F 6.2831853f
#define MAX_STEP (1.0f / 60.0f)   /* movement is worked out in steps no longer than this */
#define GAME_STEP (1.0f / 120.0f) /* so the game plays the same at any frame rate */
#define MAX_FRAME .1f             /* a longer stall than this slows time instead of jumping */
#define REACT_S 1.3f              /* the Brick's answer to the cable */
#define LOW_PERCENT 15            /* heavy eyes */
#define EMPTY_PERCENT 5           /* one quiet warning */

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
    w->color = w->own_color = color >= 0 && color < BRICK_COLORS ? color : 0;
    w->blink_t = 2.0f;
    w->sel = SEL_NONE;
    w->wipe_at = -9;
    w->power.in_at = w->power.react_at = w->power.full_at = -100;
    w->rng = seed ? seed : 0x42524943u;
    w->pose.face = FACE_REST;
    w->pose.x = w->b.x;
    w->pose.y = w->b.y;
    w->pose.shadow = 74;
    fun_clear(w);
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
        if (tilt <= .12f && hypotf(b->vx, b->vy) < 45) {
            b->free = false;
            fun_settled(w);
        }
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
                fun_bounce(w, nx, ny, v);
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

const char *world_view_name(view_t view)
{
    if (view == VIEW_HOME) return "home";
    if (view == VIEW_APPS) return "app menu";
    if (view == VIEW_CONTROLS) return "controls";
    if (view == VIEW_SETUP) return "Wi-Fi setup";
    if (view == VIEW_LINK) return "link to Universe";
    return world_app_name((int)view - VIEW_FIRST_APP);
}

const char *world_app_name(int i)
{
    static const char *const name[APP_COUNT] = {
        "Balance", "Draw", "Music", "Calculator", "Focus", "Spinner", "Flappy Brick", "Bubble wrap",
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
static float eased(double now, double from, double seconds)
{
    const float t = (float)((now - from) / seconds);
    return t < 0 ? 0 : t > 1 ? 1 : t;
}

bool world_icons_leaving(const world_t *w)
{
    return (w->icons.mode == ICONS_HOME || w->icons.mode == ICONS_AWAY) && w->now - w->icons.at < ICONS_LEAVE_S;
}

void world_icon(const world_t *w, int i, float *u, float *size)
{
    const float u0 = w->icons.from_u[i], s0 = w->icons.from_s[i];
    if (w->icons.mode == ICONS_IN) {
        /* one after another out of the middle; one already on the glass turns round where it is */
        const float t = eased(w->now, w->icons.at + (s0 > 0 ? 0 : i * .035), .35);
        const float e = 1 - (1 - t) * (1 - t) * (1 - t);
        *u = u0 + (1 - u0) * e;
        *size = s0 + (1 - s0) * e;
    } else if (w->icons.mode == ICONS_HOME) {
        /* the way in, backwards: the last one first */
        const float t = eased(w->now, w->icons.at + (APP_COUNT - 1 - i) * .008, .16);
        *u = u0 * (1 - t * t);
        *size = s0 * (1 - t * t);
    } else if (w->icons.mode == ICONS_AWAY && i == w->icons.chosen) {
        /* swells once and is gone as the circle opens out of it */
        const float t = eased(w->now, w->icons.at, .22);
        *u = u0;
        *size = s0 * (1 + .45f * sinf(TAU_F / 2 * t)) * (1 - t * t * t);
    } else if (w->icons.mode == ICONS_AWAY) {
        /* out past the rim, the chosen one's neighbours first */
        int k = i > w->icons.chosen ? i - w->icons.chosen : w->icons.chosen - i;
        if (k > APP_COUNT / 2) k = APP_COUNT - k;
        const float t = eased(w->now, w->icons.at + (k - 1) * .015, .22), e = t * t;
        *u = u0 + (290 / APPS_R - u0) * e;
        *size = s0 * (1 - .75f * t);          /* smaller at once: that is what keeps it cheap */
    } else {
        *u = *size = 0;
    }
}

/* Starts the icons off in a new direction from wherever each of them is. */
static void turn_icons(world_t *w, int mode, int chosen)
{
    float u[APP_COUNT], size[APP_COUNT];
    const bool shown = w->icons.mode == ICONS_IN || world_icons_leaving(w);
    for (int i = 0; i < APP_COUNT; i++) {
        u[i] = size[i] = 0;
        if (shown) world_icon(w, i, &u[i], &size[i]);
        /* the one under the finger stands a size up */
        if (w->view == VIEW_APPS && w->sel == i) size[i] *= 1.2f;
    }
    for (int i = 0; i < APP_COUNT; i++) {
        w->icons.from_u[i] = u[i];
        w->icons.from_s[i] = size[i];
    }
    w->icons.mode = (uint8_t)mode;
    w->icons.chosen = (uint8_t)chosen;
    w->icons.at = w->now;
}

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
    const view_t was = w->view;
    w->hop_at = 0;
    if (view == VIEW_APPS) {
        turn_icons(w, ICONS_IN, 0);
    } else if (was == VIEW_APPS) {
        const bool app = view >= VIEW_FIRST_APP && view < VIEW_FIRST_APP + APP_COUNT;
        turn_icons(w, app ? ICONS_AWAY : ICONS_HOME, app ? (int)(view - VIEW_FIRST_APP) : 0);
    } else {
        w->icons.mode = ICONS_GONE;
    }
    w->view = view;
    w->wipe_at = w->now;
    w->wipe_x = x;
    w->wipe_y = y;
    w->nbits = 0;
    fun_clear(w);
    w->p.on = false;                   /* a finger already down does not act on the new screen */
    w->b.held = w->b.grab = false;
    w->sel = SEL_NONE;
    if (view == VIEW_APPS) w->ring_at = w->now;
    if (was == VIEW_APPS && view == VIEW_HOME) {
        w->wipe_at = -9;            /* home is there from the first frame, the icons going into it */
        w->hop_at = w->now + .2;
    }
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

    if (w->view == VIEW_FLAPPY) {
        const int n = (int)ceilf(dt / GAME_STEP);
        for (int i = 0; i < n; i++) flappy_step(w, dt / (float)n);
    }
    apps_step(w, dt);
    if (w->view != VIEW_HOME) {
        step_bits(w, dt);
        return;
    }

    if (w->hop_at > 0 && w->now >= w->hop_at) {
        w->hop_at = 0;
        if (!w->b.held && !w->b.free) {
            w->b.vy -= 260;
            w->b.qv += 2.5f;
        }
    }

    const int n = (int)ceilf(dt / MAX_STEP);
    for (int i = 0; i < n; i++) physics(w, dt / (float)n);

    brick_body_t *b = &w->b;
    const float now = (float)fmod(w->now, 3600.0 * 24);
    if (w->dozing) {
        /* Asleep, the screen is redrawn in turns, to send less: the Zs every second frame, and the
           breathing, which moves the whole Brick, every fourth. At its pace that is under a pixel a
           step, which the eye does not see. */
        w->doze_dt += dt;
        w->doze_beat = (uint8_t)((w->doze_beat + 1) % 4);
        if (w->doze_beat % 2) {
            look_t unused = { .face = FACE_BLINK };
            fun_react(w, w->doze_dt, &unused);
            step_bits(w, w->doze_dt);
            w->doze_dt = 0;
        }
        if (w->doze_beat) return;
    }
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
    look_t look = { .face = face, .blink = blink, .lean = lean };
    if (!w->dozing) fun_react(w, dt, &look);
    face = look.face;
    blink = look.blink && (face == FACE_REST || face == FACE_OPEN || face == FACE_WAIT);
    lean = look.lean;

    if (world_low_battery(w) && face == FACE_REST) face = FACE_HEAVY;
    /* the cable went in: look down at it, then be pleased. A touch or a shake comes first. */
    const float since = (float)(w->now - w->power.react_at);
    if (since < REACT_S && !w->p.on && !b->held && !b->free && w->dizzy <= 0 && b->pet <= .4f && b->tk <= .5f
        && w->now - w->fun.poke_at > 1.3) {
        if (since < .4f) {
            face = FACE_OPEN;
            dx = 0;
            dy = 2;
        } else {
            face = FACE_HAPPY;
            blink = false;
        }
    }
    if (blink) face = FACE_BLINK;

    if (w->dozing) {
        face = FACE_BLINK;
        dx = dy = lean = 0;
        look.squash = .045f * sinf(now * 1.6f);       /* the slow breathing */
    }

    const float breathe = 1 + .012f * sinf(now * 1.7f);
    w->pose.face = face;
    w->pose.x = b->x + look.side;
    w->pose.y = b->y - look.hop;
    w->pose.turn = look.turn;
    w->pose.blush = look.blush;
    w->pose.shadow = fmaxf(30, 74 - look.hop * .3f);
    w->pose.q = b->q + look.squash - (breathe - 1);
    w->pose.lean = lean;
    w->pose.dx = (int)floorf(dx + .5f);
    w->pose.dy = (int)floorf(dy + .5f);

    if (!w->dozing) step_bits(w, dt);
}

void world_touch_down(world_t *w, float x, float y, double t)
{
    w->power.react_at = -100;       /* a touch is answered as always */
    w->p = (brick_pointer_t){ .on = true, .x = x, .y = y, .sx = x, .sy = y, .t_down = t, .t_move = t };
    w->link.pressed_rev = w->link.v.confirm_rev;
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

/* A swipe that did not start on the Brick: up opens the ring, down the controls, sideways changes Brick. */
static void swipe(world_t *w, float x, float y)
{
    if (y < -60 && fabsf(y) > fabsf(x)) world_go(w, VIEW_APPS, SCREEN_C, 440);
    else if (y > 60 && fabsf(y) > fabsf(x)) world_go(w, VIEW_CONTROLS, SCREEN_C, 20);
    else if (fabsf(x) > 70) linkview_swipe(w, x < 0 ? 1 : -1);     /* linked: the other Bricks */
}

void world_touch_up(world_t *w, double t)
{
    brick_pointer_t *p = &w->p;
    brick_body_t *b = &w->b;
    if (!p->on) return;
    p->on = false;
    p->t_up = t;

    if (w->view == VIEW_APPS) {
        const int s = ring_near(p->x, p->y);
        /* a screen being gone to clears the choice itself, after noting which icon stood a size up */
        if (s == SEL_HOME) {
            world_go(w, VIEW_HOME, SCREEN_C, SCREEN_C);
        } else if (s >= 0) {
            float sx, sy;
            world_app_spot(s, &sx, &sy);
            world_go(w, (view_t)(VIEW_FIRST_APP + s), sx, sy);
        } else {
            w->sel = SEL_NONE;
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
        fun_let_go(w);
        const float k = t - p->t_move > .09 ? 0.0f : 1.0f;    /* held still before letting go: no fling */
        b->vx = clampf(p->vx * k, -1700, 1700);
        b->vy = clampf(p->vy * k, -1700, 1700);
        return;
    }
    if (!b->grab && !tap) {
        swipe(w, p->x - p->sx, p->y - p->sy);
        return;
    }
    if (tap && b->grab) fun_poke(w, p->x, p->y);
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
    if (w->view == VIEW_BALANCE || w->view == VIEW_DRAW || w->view == VIEW_FLAPPY || w->view == VIEW_SETUP
        || w->view == VIEW_LINK)
        return;
    world_go(w, VIEW_HOME, SCREEN_C, SCREEN_C);
    w->dizzy = 2.8f;
    fun_shaken(w);
}

void world_set_gravity(world_t *w, float x, float y, float z, bool in_hand)
{
    if (!isfinite(x) || !isfinite(y) || !isfinite(z)) return;
    w->gravity[0] = clampf(x, -2, 2);
    w->gravity[1] = clampf(y, -2, 2);
    w->gravity[2] = clampf(z, -2, 2);
    w->in_hand = in_hand;
}

/* the Brick notices the cable: a glance down, a happy moment, a few sparks and two notes */
static void greet_cable(world_t *w)
{
    w->power.react_at = w->now;
    w->power.in_at = w->now;
    if (w->view == VIEW_HOME)
        for (int i = 0; i < 8 && w->nbits < MAX_BITS; i++)
            w->bits[w->nbits++] = (brick_bit_t){ SCREEN_C - 60 + rnd(w) * 120, 430, rnd(w) * 80 - 40,
                                                 -(220 + rnd(w) * 160), .6f + rnd(w) * .3f, 7, 1 };
    sound_note(660, .12f, WAVE_SINE, .22f, 0, 0);
    sound_note(990, .2f, WAVE_SINE, .22f, .13f, 0);
}

bool world_low_battery(const world_t *w)
{
    const int percent = w->app.ctl.battery;
    return percent >= 0 && percent <= LOW_PERCENT && !(w->power.flags & (CHARGE_CHARGING | CHARGE_FULL));
}

void world_set_charge(world_t *w, int percent, unsigned flags)
{
    w->app.ctl.battery = percent;
    const unsigned was = w->power.flags;
    w->power.flags = (uint8_t)flags;
    if (!w->power.known) {      /* plugged in since before we looked: nothing to react to */
        w->power.known = true;
        w->power.full_at = -100;
    } else {
        if ((flags & CHARGE_CABLE) && !(was & CHARGE_CABLE)) {
            if (w->dozing) w->power.asleep_in = w->clock;
            else greet_cable(w);
        }
        if ((flags & CHARGE_FULL) && !(was & CHARGE_FULL)) {
            w->power.full_at = w->now;
            if (!w->dozing && w->view == VIEW_HOME) w->hop_at = w->now;     /* one happy hop */
        }
    }
    if ((flags & CHARGE_CABLE) || percent > EMPTY_PERCENT + 2) w->power.warned = false;
    else if (!w->dozing && !w->power.warned && percent >= 0 && percent <= EMPTY_PERCENT && world_low_battery(w)) {
        w->power.warned = true;
        sound_note(330, .22f, WAVE_TRIANGLE, .2f, 0, 247);
    }
}

void world_doze(world_t *w)
{
    w->resume = w->view >= VIEW_FIRST_APP && w->view < VIEW_FIRST_APP + APP_COUNT ? w->view : VIEW_HOME;
    /* put out while a link is being made: it is not given up, and waking comes back to it */
    if (linkview_busy(w)) {
        w->resume = VIEW_LINK;
        w->link.resting = true;
    }
    if (w->view != VIEW_HOME) show(w, VIEW_HOME, SCREEN_C, SCREEN_C);
    w->icons.mode = ICONS_GONE;
    w->hop_at = 0;
    w->p.on = false;
    w->b.held = w->b.grab = false;
    w->dozing = true;
    w->dizzy = 0;
    w->b.pet = w->b.tk = 0;
    fun_clear(w);
}

void world_wake(world_t *w)
{
    if (!w->dozing) return;
    w->dozing = false;
    w->link.resting = false;
    fun_clear(w);       /* the Zs */
    w->blink_t = 2.0f;
    w->b.qv += 5;
    /* the sleep squares go; the timer's confetti, if it is what woke us, stays */
    int kept = 0;
    for (int i = 0; i < w->nbits; i++)
        if (w->bits[i].color != BIT_SLEEP) w->bits[kept++] = w->bits[i];
    if (w->resume != VIEW_HOME) show(w, w->resume, SCREEN_C, SCREEN_C);     /* as it was left */
    w->nbits = kept;
    w->resume = VIEW_HOME;
    /* the cable that woke us: greeted now that there is light to see it by */
    if (w->power.asleep_in > 0 && w->clock - w->power.asleep_in < 3) greet_cable(w);
    w->power.asleep_in = 0;
}
