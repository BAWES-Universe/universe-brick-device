#include "world.h"
#include "life.h"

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

void world_init(world_t *w, int color, uint32_t seed)
{
    memset(w, 0, sizeof *w);
    w->b.x = SCREEN_C;
    w->b.y = HOME_Y;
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
    /* until the board says otherwise the time is not known: the small town at sunset */
    world_set_outside(w, &(outside_t){ 0 });
}

bool world_on_brick(const world_t *w, float x, float y)
{
    return fabsf(x - w->b.x) < 94 && y > w->b.y - 150 && y < w->b.y + 18;
}

/*
 * How the Brick moves. A finger flicks, drags or drops it, and a tilt rolls it, always: nothing has
 * to be switched on. Once it has stayed put for a moment it glides back to its place.
 */
#define TILT_FROM 0.2f          /* of full tilt: nothing under about 5 degrees from how it is held */
#define ROLL_PULL 1000.0f       /* px/s2 at full tilt */
#define ROLL_DRAG 1.5f
#define ROLL_STOP_DRAG 4.0f     /* level again it soon comes to rest */
#define ROLL_TOP 700.0f         /* px/s from tilt alone */
#define STEPS_S .15f            /* a tilt is felt averaged over this long, so that walking mostly cancels out */
#define LOOSEN_S .4f            /* a tilt has to last to set it rolling: this long to its full pull */
#define LOOSEN_FROM .33f        /* (longer for a pull weaker than this), */
#define LEAVES_AT .5f           /* and halfway there it leaves its place, */
#define STIFFEN_S .9f           /* and after this long without a tilt it starts gently again */
#define HELD_FIRM_S .2f
#define THROW_FRICTION 1.5f
#define THROW_FROM 200.0f       /* px/s: slower than this when let go, it is only put down */
#define THROW_TOP 1500.0f
#define THROW_OVER 45.0f
#define FLICK_FROM 450.0f       /* px/s: a short touch that leaves the Brick this fast flicks it, */
#define FLICK_SHORT_S .25       /* short being less than this since it set off; */
#define FLICK_LATE_FROM 700.0f  /* a longer one, which may have been petting, has to be this fast */
#define FLICK_PX 20.0f          /* and it has to have gone this far */
#define STARS_FROM 350.0f       /* px/s into the rim: a softer throw only knocks */
#define NOTE_FROM 250.0f        /* a quiet note for a roll into the rim harder than this, */
#define NOTE_APART_S .5         /* no more often than this */
#define SETTLED_PX 15.0f        /* settled: stayed this close */
#define SETTLED_S 2.0f          /* for this long */
#define NEAR_PX 45.0f           /* this near its place it does not wait that long */
#define NEAR_S .6f

#define FACE_HOLD_S .35f        /* an expression lasts at least this */
#define FACE_BACK_S .35f        /* a finger this long without moving has stopped */

static bool caught(const world_t *w) { return w->p.on && w->b.grab && !w->b.held; }

static float from_home(const brick_body_t *b) { return hypotf(b->x - HOME_X, b->y - HOME_Y); }

/* how hard the tilt pulls, 0 to 1: from nothing at TILT_FROM, with no step */
static float tilt_pull(const world_t *w)
{
    if (w->dozing) return 0;
    const float u = clampf((hypotf(w->b.tilt_x, w->b.tilt_y) - TILT_FROM) / (1 - TILT_FROM), 0, 1);
    return u * (1.7f - .7f * u);        /* a small tilt already does something */
}

static void settle(world_t *w, float dt)
{
    brick_body_t *b = &w->b;
    if (!b->away) return;
    if (caught(w) || b->held || b->free || hypotf(b->x - b->rest_x, b->y - b->rest_y) >= SETTLED_PX) {
        b->rest_x = b->x;
        b->rest_y = b->y;
        b->rest_s = 0;
        return;
    }
    b->rest_s += dt;
    if (w->dozing || (tilt_pull(w) <= 0 && b->rest_s >= (from_home(b) < NEAR_PX ? NEAR_S : SETTLED_S))) {
        b->away = false;
        b->gliding = true;
    }
}

/* off its place: from here it moves freely, until it has settled */
static void leave_place(brick_body_t *b)
{
    b->gliding = false;
    if (b->away) return;
    b->away = true;
    b->rest_x = b->x;
    b->rest_y = b->y;
    b->rest_s = 0;
}

static void physics(world_t *w, float dt)
{
    brick_body_t *b = &w->b;
    b->tilt_x += (w->tilt_x - b->tilt_x) * fminf(1, dt / STEPS_S);
    b->tilt_y += (w->tilt_y - b->tilt_y) * fminf(1, dt / STEPS_S);
    const float tilt = hypotf(b->tilt_x, b->tilt_y);
    const bool stopped_by_finger = caught(w);
    float u = stopped_by_finger ? 0 : tilt_pull(w);
    b->loose = clampf(b->loose + (u > 0 ? fminf(1, u / LOOSEN_FROM) * dt / LOOSEN_S : -dt / STIFFEN_S), 0, 1);
    const float pull = u > 0 ? ROLL_PULL * u * b->loose / tilt : 0;

    if (b->held) {
        /* it comes along softly at first, and then sticks to the finger */
        b->held_s += dt;
        const float k = 420 * clampf(b->held_s / HELD_FIRM_S, .15f, 1);
        b->vx += ((w->p.x - b->x) * k - b->vx * 32) * dt;
        b->vy += ((w->p.y + BRICK_MID - b->y) * k - b->vy * 32) * dt;
    } else {
        if (u > 0 && b->loose >= LEAVES_AT) leave_place(b);
        if (b->away) {
            const float drag = stopped_by_finger ? 12 : b->free ? THROW_FRICTION : ROLL_STOP_DRAG + (ROLL_DRAG - ROLL_STOP_DRAG) * fminf(1, u * 4);
            const float before = hypotf(b->vx, b->vy), f = expf(-drag * dt);
            b->vx = (b->vx + b->tilt_x * pull * dt) * f;
            b->vy = (b->vy + b->tilt_y * pull * dt) * f;
            /* a throw may be faster than a tilt can make it, but a tilt never speeds it up past that */
            const float v = hypotf(b->vx, b->vy), top = fmaxf(ROLL_TOP, before);
            if (v > top) b->vx *= top / v, b->vy *= top / v;
            b->thrown *= f;
            if (b->free && (b->thrown < THROW_OVER || v < THROW_OVER)) {
                b->free = false;
                fun_settled(w);
            }
        } else {
            /* at its place on a spring; coming back from further away it glides there, not past it */
            const float k = (b->gliding ? 70 : 130) * fmaxf(0, 1 - b->loose / LEAVES_AT), drag = b->gliding ? 17 : 14;
            b->vx += ((HOME_X - b->x) * k + b->tilt_x * pull - b->vx * drag) * dt;
            b->vy += ((HOME_Y - b->y) * k + b->tilt_y * pull - b->vy * drag) * dt;
            if (b->gliding && from_home(b) < 2) b->gliding = false;
        }
    }
    b->x += b->vx * dt;
    b->y += b->vy * dt;
    /* the round edge of the glass */
    const float cx = b->x - SCREEN_C, cy = b->y - BRICK_MID - SCREEN_C, d = hypotf(cx, cy);
    if (d > BOUNCE_R) {
        const float nx = cx / d, ny = cy / d, v = b->vx * nx + b->vy * ny;
        b->x -= nx * (d - BOUNCE_R);
        b->y -= ny * (d - BOUNCE_R);
        if (v > 0) {
            /* A thrown one springs back, one that has rolled there only a little. What a tilt adds
               to a throw does not count towards stars. */
            const float hit = b->free ? fminf(v, b->thrown) : 0;
            const float back = b->free || b->held ? 1.65f : 1.3f;
            b->vx -= back * v * nx;
            b->vy -= back * v * ny;
            b->thrown *= .65f;
            if (hit > STARS_FROM) {
                b->qv += fminf(9, v / 90);
                sound_note(150 + v / 6, .07f, WAVE_TRIANGLE, .3f, 0, 0);
                w->blink_t = .1f;
                fun_bounce(w, nx, ny, hit);
            } else if (!b->held && v > 60) {
                b->qv += fminf(3, v / 180);
                if (v > NOTE_FROM && w->now - b->knock_at >= NOTE_APART_S) {
                    b->knock_at = w->now;
                    sound_note(150 + v / 6, .05f, WAVE_TRIANGLE, .12f, 0, 0);
                }
            }
        }
    }
    b->qv += (-b->q * 380 - b->qv * 11) * dt;
    b->q = clampf(b->q + b->qv * dt, -.28f, .32f);
    /* when the finger stops, what it set off dies down quickly */
    const bool stopped = w->p.still > FACE_BACK_S;
    b->pet = fmaxf(0, b->pet - dt * (stopped ? 2.5f : .8f));
    b->tk = fmaxf(0, b->tk - dt * (stopped ? 3.0f : 1.2f));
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

static bool in_app(const world_t *w) { return w->view >= VIEW_FIRST_APP && w->view < VIEW_FIRST_APP + APP_COUNT; }

/* a finger in an app when a talk screen comes up: ended as if lifted, so the app is as it was */
static void touch_end(world_t *w, double t)
{
    if (!w->p.on || w->p.talk) return;
    const bool apps_has_it = in_app(w) && !w->p.edge;     /* one at the bottom edge it never heard of */
    w->p.edge = EDGE_NONE;
    w->p.t_up = t;
    if (apps_has_it) apps_up(w, false);
    w->p.on = false;
    w->b.held = w->b.grab = false;
    w->sel = SEL_NONE;
}

void world_button(world_t *w, bool pressed, double t)
{
    if (!pressed) {
        /* held since start-up does not count: it has to be seen up first */
        if (w->button_down) {
            if (w->talk.held) {
                talkui_release(w, t);
            } else if (t - w->button_since < TALKUI_HOLD_S && !w->button_woke) {
                if (!world_talking(w) || !talkui_press(w)) {
                    const view_t to = w->view == VIEW_HOME || in_app(w) ? VIEW_APPS : VIEW_HOME;
                    world_go(w, to, SCREEN_C, SCREEN_C);
                }
            }
        }
        w->button_seen_up = true;
        w->button_down = w->button_woke = false;
        w->talk.held = false;
    } else if (w->button_seen_up && !w->button_down) {
        w->button_down = true;
        w->button_since = t;
    } else if (w->button_down && !w->talk.held && t - w->button_since >= TALKUI_HOLD_S) {
        touch_end(w, t);
        talkui_hold(w, w->button_since);
    }
}

void world_button_forget(world_t *w)
{
    w->button_down = w->button_woke = false;
    w->talk.held = false;
}

void world_button_woke(world_t *w, double since)
{
    if (w->button_down || !w->button_seen_up) return;
    w->button_down = w->button_woke = true;
    w->button_since = since;
}

/*
 * A swipe up from the bottom edge leaves an app, as the button does. The app does not hear of a
 * touch there until it is clear that it is not that swipe, so leaving draws, sets and presses nothing.
 */
#define EDGE_RIM_PX 38.0f       /* a touch that comes down this near the glass's edge, */
#define EDGE_SIDE_PX 110.0f     /* and no further to the side of its bottom, may be one */
#define EDGE_WAIT_S .35f        /* a finger that has not set off by then is the app's */
#define EDGE_WAIT_PX 14.0f      /* and this far on, its direction tells */
#define EDGE_LEAVE_PX 120.0f    /* so far up, the app is left; */
#define EDGE_FLICK_PX 70.0f     /* or on lifting from a quick one, already here */
#define EDGE_FLICK 500.0f       /* px/s */
#define EDGE_PLAY_PX 170.0f     /* in the middle of a game only this far, and no quick one */

static bool at_bottom_edge(float x, float y)
{
    return y > SCREEN_C && fabsf(x - SCREEN_C) <= EDGE_SIDE_PX
           && hypotf(x - SCREEN_C, y - SCREEN_C) >= SCREEN_C - EDGE_RIM_PX;
}

static bool playing(const world_t *w) { return w->view == VIEW_FLAPPY && w->game.run && !w->game.dead; }

static void edge_give(world_t *w)
{
    w->p.edge = EDGE_NONE;
    if (w->view != VIEW_FLAPPY) apps_down(w, w->p.sx, w->p.sy);
}

/* true while the finger is not the app's */
static bool edge_move(world_t *w)
{
    brick_pointer_t *p = &w->p;
    const float up = p->sy - p->y, across = fabsf(p->x - p->sx);
    if (p->edge == EDGE_WAIT && hypotf(up, across) >= EDGE_WAIT_PX) {
        if (up > across * 1.5f) p->edge = EDGE_SWIPE;
        else edge_give(w);
    }
    if (p->edge == EDGE_SWIPE && up >= (playing(w) ? EDGE_PLAY_PX : EDGE_LEAVE_PX)) world_go(w, VIEW_APPS, SCREEN_C, SCREEN_C);
    return p->edge != EDGE_NONE;
}

/* true when the lifted finger was never the app's */
static bool edge_up(world_t *w)
{
    const brick_pointer_t *p = &w->p;
    if (p->edge == EDGE_WAIT) edge_give(w);         /* a tap */
    if (p->edge != EDGE_SWIPE) return false;
    if (!playing(w) && p->sy - p->y >= EDGE_FLICK_PX && p->t_up - p->t_move <= .09 && p->vy < -EDGE_FLICK) world_go(w, VIEW_APPS, SCREEN_C, SCREEN_C);
    return true;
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
    w->p.still += dt;
    w->dizzy = fmaxf(0, w->dizzy - dt);

    const float ease = fminf(1, dt * 12);
    w->tilt_x += (w->tilt_tx - w->tilt_x) * ease;
    w->tilt_y += (w->tilt_ty - w->tilt_y) * ease;
    life_step(w, dt);
    if (world_talking(w)) {         /* what is behind the talk screen waits */
        life_wake(w);
        return;
    }

    if (w->view == VIEW_FLAPPY) {
        const int n = (int)ceilf(dt / GAME_STEP);
        for (int i = 0; i < n; i++) flappy_step(w, dt / (float)n);
    }
    if (w->p.on && w->p.edge == EDGE_WAIT && (w->p.edge_s += dt) >= EDGE_WAIT_S) edge_give(w);
    apps_step(w, dt);
    if (w->view != VIEW_HOME) {
        if (w->b.away || w->b.held || w->b.gliding) {   /* coming back, it stands in its place */
            w->b.away = w->b.gliding = w->b.free = w->b.held = false;
            w->b.loose = w->b.thrown = 0;
            w->b.x = HOME_X;
            w->b.y = HOME_Y;
            w->b.vx = w->b.vy = 0;
        }
        step_bits(w, dt);
        return;
    }

    if (w->hop_at > 0 && w->now >= w->hop_at) {
        w->hop_at = 0;
        if (!w->b.held && !w->b.away) {
            w->b.vy -= 260;
            w->b.qv += 2.5f;
        }
    }

    const int n = (int)ceilf(dt / MAX_STEP);
    for (int i = 0; i < n; i++) physics(w, dt / (float)n);
    settle(w, dt);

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

    /* An expression holds a moment, so that two never flicker. A poke's squeeze comes at once, and
       so does the plain face when the finger has stopped. */
    w->expression_s += dt;
    const bool at_once = face == FACE_SQUEEZE || (w->p.still > FACE_BACK_S && face == (b->held ? FACE_WAIT : FACE_REST));
    if (face != w->expression && (at_once || w->expression_s >= FACE_HOLD_S)) {
        w->expression = face;
        w->expression_s = 0;
    }
    face = w->expression;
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
    life_wake(w);
    w->power.react_at = -100;       /* a touch is answered as always */
    w->p = (brick_pointer_t){ .on = true, .x = x, .y = y, .sx = x, .sy = y, .t_down = t, .t_move = t, .ax = x, .ay = y,
                              .go_x = x, .go_y = y, .go_at = t, .there_at = t };
    w->link.pressed_rev = w->link.v.confirm_rev;
    w->b.grab = false;
    if (world_talking(w)) {         /* a talk screen is all there is to touch */
        w->p.talk = true;
        talkui_down(w);
        return;
    }
    if (w->view == VIEW_HOME) {
        w->b.grab = world_on_brick(w, x, y);
        if (!w->b.grab && !w->dozing && y >= 48 && y <= 150 && fabsf(x - SCREEN_C) <= 110)
            w->p.reach_ms = 1;
    } else if (w->view == VIEW_APPS) ring_point(w, x, y);
    else {
        if (in_app(w) && at_bottom_edge(x, y)) w->p.edge = EDGE_WAIT;
        if (w->view == VIEW_FLAPPY) flappy_tap(w);      /* at once: the game cannot wait */
        else if (!w->p.edge) apps_down(w, x, y);
    }
}

#define STRETCH_PX 10.0f    /* directions are judged over stretches this long */
#define FAST 450.0f         /* px/s: a stroke this fast is part of a tickle, a slower one pets */
#define REST_S .3           /* a finger that has gone nowhere for this long has rested */
#define TICKLE_S .6         /* a tickle goes on this long after its last turn */
#define WAVE_S .3           /* turning back this soon after it was picked up, */
#define WAVE_PX 60.0f       /* and no further off than this, was a wide tickle and no pick-up */
#define PET_PX 40.0f        /* a petting finger may wander this far off without picking it up */

/* how far a finger is off the Brick when it stands at bx, by: 0 while on it */
static float off_brick(float bx, float by, float x, float y)
{
    return fmaxf(0, fmaxf(fabsf(x - bx) - 94, fmaxf(by - 150 - y, y - by - 18)));
}

static bool tickling(const brick_pointer_t *p, double t) { return p->turned && t - p->turned_at < TICKLE_S; }

/*
 * A finger that came down on the Brick has moved. Strokes on it pet or tickle, and off its side the
 * Brick comes along at once, unless it is being tickled.
 */
static void touch_on_brick(world_t *w, float d, double t)
{
    brick_pointer_t *p = &w->p;
    brick_body_t *b = &w->b;
    const float x = p->x, y = p->y, speed = hypotf(p->vx, p->vy);
    const float gx = x - p->ax, gy = y - p->ay;
    if (gx * gx + gy * gy >= STRETCH_PX * STRETCH_PX) {
        if (t - p->there_at > REST_S) {         /* it had rested: a new movement, whatever it did before */
            p->bent = p->turned = false;
            p->gx = p->gy = p->fx = p->fy = 0;
            p->go_x = p->ax;
            p->go_y = p->ay;
            p->go_at = fmax(p->there_at, t - .05);
        }
        p->there_at = t;
        if (gx * p->gx + gy * p->gy < 0) p->bent = true;
        p->gx = gx;
        p->gy = gy;
        p->ax = x;
        p->ay = y;
    }
    if (speed > FAST) {
        /* Only fast strokes set the direction, because a finger slows down as it turns and that
           must not swallow the turn. */
        const bool back = p->vx * p->fx + p->vy * p->fy < 0;
        if (back && (!b->held || (t - p->held_at < WAVE_S && off_brick(p->hx, p->hy, x, y) <= WAVE_PX))) {
            p->turned = true;
            p->turned_at = t;
            if (b->held) {          /* it was a tickle after all: it stays where it was */
                b->held = false;
                b->away = p->was_away;
                b->gliding = !b->away;
                b->vx *= .3f;
                b->vy *= .3f;
            }
        }
        if (!b->held && (back || (!p->fx && !p->fy))) b->tk = fminf(1.4f, b->tk + .24f);
        p->fx = p->vx;
        p->fy = p->vy;
    }
    if (b->held) return;
    const float off = off_brick(b->x, b->y, x, y);
    if (off > (p->bent ? PET_PX : 0) && !tickling(p, t)) {
        p->held_at = t;
        p->hx = b->x;
        p->hy = b->y;
        p->was_away = b->away;
        b->held = true;
        b->held_s = 0;
        b->free = false;
        leave_place(b);
    } else if (off <= 0 && speed <= FAST) {
        b->pet = fminf(1.2f, b->pet + d * .009f);       /* slow stroke: pet */
    }
}

/*
 * How fast the finger was going as it left, in vx and vy. A flick can be so short that the smoothed
 * speed has not caught up, so a quick straight one also counts as its whole way over its whole time.
 */
static float lift_speed(const brick_pointer_t *p, double t, float *vx, float *vy)
{
    *vx = *vy = 0;
    if (t - p->t_move > .09) return 0;                  /* held still before letting go */
    *vx = p->vx;
    *vy = p->vy;
    const float took = (float)(p->t_move - p->go_at);
    if (!p->bent && took > .012f && took < .16f) {
        const float ax = (p->x - p->go_x) / took, ay = (p->y - p->go_y) / took;
        if (hypotf(ax, ay) > hypotf(*vx, *vy)) *vx = ax, *vy = ay;
    }
    return hypotf(*vx, *vy);
}

static void throw_it(world_t *w, float vx, float vy, float v)
{
    brick_body_t *b = &w->b;
    const float k = v > THROW_TOP ? THROW_TOP / v : 1;
    b->vx = vx * k;
    b->vy = vy * k;
    b->free = v > THROW_FROM;
    b->thrown = v * k;
    b->loose = 1;
    leave_place(b);
    b->rest_x = b->x;
    b->rest_y = b->y;
    b->rest_s = 0;
    fun_let_go(w);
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
    if (p->reach_ms && (fabsf(x - p->sx) > 12 || fabsf(y - p->sy) > 12)) p->missed = true;
    p->t_move = t;
    p->still = 0;
    if (p->talk) return;

    if (w->view == VIEW_APPS) ring_point(w, x, y);
    else if (w->view != VIEW_HOME && !edge_move(w)) apps_move(w, x, y);
    if (w->view == VIEW_HOME && b->grab) touch_on_brick(w, d, t);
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
    if (p->talk) {
        talkui_up(w, p->moved < 16 && t - p->t_down < .6);
        return;
    }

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
        if (!edge_up(w)) apps_up(w, tap);
        return;
    }

    float vx, vy;
    const float v = lift_speed(p, t, &vx, &vy);
    if (b->held) {
        b->held = false;
        throw_it(w, vx, vy, v);
        return;
    }
    /* a flick: the finger went off fast, however short the way, and was not tickling */
    if (b->grab && !tickling(p, t) && v > (!p->bent && t - p->go_at < FLICK_SHORT_S ? FLICK_FROM : FLICK_LATE_FROM)
        && hypotf(p->x - p->go_x, p->y - p->go_y) >= FLICK_PX) {
        b->tk = 0;
        throw_it(w, vx, vy, v);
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
    life_wake(w);
    if (world_talking(w)) return;
    /* in these, hard movement is part of using them, or would lose something */
    if (w->view == VIEW_BALANCE || w->view == VIEW_DRAW || w->view == VIEW_FLAPPY || w->view == VIEW_SETUP
        || w->view == VIEW_LINK)
        return;
    world_go(w, VIEW_HOME, SCREEN_C, SCREEN_C);
    w->dizzy = 2.0f;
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
    talkui_doze(w);
    w->button_down = false;         /* a release in the dark would not be seen */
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
    w->b.held = w->b.grab = w->b.free = false;
    w->b.loose = w->b.thrown = 0;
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
