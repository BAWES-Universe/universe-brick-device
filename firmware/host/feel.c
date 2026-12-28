/*
 * How the Brick moves, played by made-up fingers and made-up sensor readings, one line each: how far
 * it went from its place, how fast, how many stars it saw. It uses only what 0.6.3 also had, so it
 * can be built against an older version's sources too, and the two compared (tools/feel.sh).
 * With --check it says nothing unless a line is not as it should be, and then fails.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "motion.h"
#include "sound.h"
#include "stickers.h"
#include "world.h"

#define PI_F 3.14159265f
#define ON_Y (HOME_Y - BRICK_MID)

typedef struct { float x, y, z; } g_t;
typedef g_t (*track_t)(float t);

static motion_t s_m;
static world_t s_w;
static double s_now, s_read;
static float s_far, s_fast, s_back;
static int s_stars;
static bool s_dizzy;

/* degrees the screen's low side is turned to, sideways and towards its bottom, and the heave in g */
static g_t held_at(float side, float down, float heave)
{
    const float a = side * PI_F / 180, b = down * PI_F / 180, g = 1 + heave;
    return (g_t){ g * sinf(b), g * sinf(a) * cosf(b), g * cosf(a) * cosf(b) };      /* the chip's x is the screen's y */
}
static float ramp(float t, float from, float took) { return fminf(1, fmaxf(0, (t - from) / took)); }
static float soft(float u) { return u * u * (3 - 2 * u); }
static g_t plus(g_t a, float x, float y, float z) { return (g_t){ a.x + x, a.y + y, a.z + z }; }

static g_t noise(float t, g_t g) { return plus(g, .002f * sinf(t * 913), .002f * sinf(t * 577 + 1), .002f * sinf(t * 761 + 2)); }
/* a hand: a slow sway, a tremble at 9 Hz and a pulse */
static g_t hand(float t, g_t g)
{
    const float shiver = .004f * sinf(t * 56), sway = .012f * sinf(t * 4.1f);
    return noise(t, plus(g, sway + shiver, .012f * sinf(t * 3.3f + 1) + shiver, 0));
}

static g_t table(float t) { return noise(t, held_at(0, 0, 0)); }
static g_t in_hand(float t) { return hand(t, held_at(0, 35, 0)); }
/* everything that happens begins at 6 s */
static g_t picked_up(float t) { const float u = ramp(t, 6, .6f); return u <= 0 ? table(t) : hand(t, held_at(0, 50 * soft(u), .3f * sinf(u * PI_F))); }
static g_t picked_up_fast(float t) { const float u = ramp(t, 6, .3f); return u <= 0 ? table(t) : hand(t, held_at(12 * soft(u), 45 * soft(u), .5f * sinf(u * PI_F))); }
static g_t picked_up_slowly(float t) { const float u = ramp(t, 6, 1.0f); return u <= 0 ? table(t) : hand(t, held_at(0, 45 * soft(u), .15f * sinf(u * PI_F))); }
static float knock(float t, float at, float g) { return t < at ? 0 : g * expf(-(t - at) / .035f) * cosf((t - at) * 6.2832f * 30); }
static g_t put_down(float t)
{
    const float u = ramp(t, 6, .6f);
    g_t g = held_at(0, 45 * (1 - soft(u)), -.15f * sinf(u * PI_F));
    return u < 1 ? hand(t, g) : plus(table(t), 0, 0, knock(t, 6.6f, 1.5f));
}
static g_t put_down_softly(float t)
{
    const float u = ramp(t, 6, 1.0f);
    return u < 1 ? hand(t, held_at(0, 35 * (1 - soft(u)), 0)) : table(t);
}
static g_t walking(float t)
{
    g_t g = held_at(5 * sinf(t * 6.2832f), 35 + 4 * sinf(t * 6.2832f * 2), .3f * sinf(t * 6.2832f * 2));
    return hand(t, g);
}
static g_t tilt_slow_side(float t) { return hand(t, held_at(25 * soft(ramp(t, 6, 1.5f)), 35, 0)); }
static g_t tilt_quick_side(float t) { return hand(t, held_at(25 * soft(ramp(t, 6, .3f)), 35, 0)); }
static g_t tilt_quick_left(float t) { return hand(t, held_at(-25 * soft(ramp(t, 6, .3f)), 35, 0)); }
static g_t tilt_quick_down(float t) { return hand(t, held_at(0, 35 + 30 * soft(ramp(t, 6, .3f)), 0)); }
static g_t tilt_quick_away(float t) { return hand(t, held_at(0, 35 - 30 * soft(ramp(t, 6, .3f)), 0)); }
static g_t tilt_little(float t) { return hand(t, held_at(12 * soft(ramp(t, 6, .4f)), 35, 0)); }
static g_t tilt_to_and_fro(float t) { return hand(t, held_at(t < 6 ? 0 : 25 * sinf((t - 6) * 6.2832f * .5f), 35, 0)); }
static g_t tilt_from_table(float t) { return t < 6 ? table(t) : hand(t, held_at(25 * soft(ramp(t, 6, 1.6f)), 0, 0)); }

static int stars(void)
{
    int n = 0;
    for (int i = 0; i < s_w.fun.nfx; i++) n += s_w.fun.fx[i].kind == STICK_STAR || s_w.fun.fx[i].kind == STICK_BAM;
    return n;
}

static void frame(track_t at)
{
    const double until = s_now + 1.0 / 60;
    for (; s_read < until; s_read += .01) {
        const g_t g = at((float)s_read);
        if (motion_feed(&s_m, g.x, g.y, g.z, .01f)) world_shake(&s_w);
        world_set_tilt(&s_w, s_m.tilt_x, s_m.tilt_y);
        world_set_gravity(&s_w, s_m.gravity_x, s_m.gravity_y, s_m.face_z, s_m.in_hand);
    }
    s_now = until;
    const int before = stars();
    world_step(&s_w, 1.0f / 60);
    int16_t out[267];
    sound_render(out, 267, 16000);
    const float far = hypotf(s_w.b.x - HOME_X, s_w.b.y - HOME_Y), v = hypotf(s_w.b.vx, s_w.b.vy);
    s_far = fmaxf(s_far, far);
    s_fast = fmaxf(s_fast, v);
    if (far > 3) s_back = (float)s_now;
    if (stars() > before) s_stars += stars() - before;
    if (s_w.dizzy > 0) s_dizzy = true;
}
static void frames(float seconds, track_t at) { for (int i = 0; i < (int)(seconds * 60 + .5f); i++) frame(at); }

static void start(void)
{
    motion_init(&s_m);
#ifdef FEEL_SCENES       /* an older tree, from before the scenes went */
    world_init(&s_w, (scene_t)0, 0, 11);
#else
    world_init(&s_w, 0, 11);
#endif
    s_now = s_read = 0;
}
static void mark(void) { s_far = s_fast = s_back = 0, s_stars = 0, s_dizzy = false; }

/* what a line has to show */
typedef enum {
    THROWN,     /* to the rim, fast */
    MOVES,      /* well off its place, with no stars and no dizziness */
    CALM,       /* never more than a sway: neither stars nor dizziness */
    STILL,      /* not at all */
} want_t;

static bool s_check;
static int s_wrong;

static void say(want_t want, const char *what, float began)
{
    const bool back = hypotf(s_w.b.x - HOME_X, s_w.b.y - HOME_Y) < 1;
    const bool good = want == THROWN ? s_far > 110 && s_fast > 700 && back
                      : want == MOVES ? s_far > 50 && !s_stars && !s_dizzy
                      : want == CALM ? s_far <= 60 && !s_stars && !s_dizzy && back
                      : s_far < 1 && !s_stars && !s_dizzy;
    if (s_check) {
        if (!good) {
            s_wrong++;
            printf("FAIL %s: %.0f px, %.0f px/s, %d stars, dizzy %d, back %d\n", what, (double)s_far, (double)s_fast, s_stars, s_dizzy, back);
        }
        return;
    }
    printf("%s|%.0f|%.0f|%d|%s|%.1f\n", what, (double)s_far, (double)s_fast, s_stars, s_dizzy ? "yes" : "no",
           (double)fmaxf(0, s_back - began));
}

static void tilted(want_t want, const char *what, track_t at)
{
    start();
    frames(6, at);
    mark();
    frames(12, at);
    say(want, what, 6);
}

/* a finger along a straight way, speeding up from rest, read once a frame as on the board */
static void go(float x, float y, float seconds, track_t at)
{
    const float x0 = s_w.p.x, y0 = s_w.p.y;
    const int n = (int)(seconds * 60 + .5f);
    for (int i = 1; i <= n; i++) {
        const float u = (float)i / (float)n, k = u * (.4f + .6f * u);
        world_touch_move(&s_w, x0 + (x - x0) * k, y0 + (y - y0) * k, s_now);
        frame(at);
    }
}
static void down(float x, float y, track_t at) { world_touch_down(&s_w, x, y, s_now); frame(at); }
static void up(track_t at) { world_touch_up(&s_w, s_now); frame(at); }

static void flick(want_t want, const char *what, float x0, float y0, float x, float y, float seconds, track_t at)
{
    start();
    frames(3, at);
    mark();
    down(HOME_X + x0, ON_Y + y0, at);
    go(HOME_X + x, ON_Y + y, seconds, at);
    up(at);
    const float began = (float)s_now;
    frames(14, at);
    say(want, what, began);
}

int main(int argc, char **argv)
{
    s_check = argc > 1 && !strcmp(argv[1], "--check");
    flick(THROWN, "flick right, all on the Brick, 60 ms", -20, 0, 50, 0, .06f, in_hand);
    flick(THROWN, "flick right, all on the Brick, 100 ms", -30, 0, 60, 0, .1f, in_hand);
    flick(THROWN, "flick left, all on the Brick, 100 ms", 30, 0, -60, 0, .1f, in_hand);
    flick(THROWN, "flick up, all on the Brick, 100 ms", 0, 40, 0, -50, .1f, in_hand);
    flick(THROWN, "flick down, all on the Brick, 100 ms", 0, -50, 0, 40, .1f, in_hand);
    flick(THROWN, "flick right, all on the Brick, 150 ms", -50, 0, 70, 0, .15f, in_hand);
    flick(THROWN, "flick right, off its side, 100 ms", 0, 0, 150, 0, .1f, in_hand);
    flick(THROWN, "flick left, off its side, 100 ms", 0, 0, -150, 0, .1f, in_hand);
    flick(THROWN, "flick up, off its top, 150 ms", 0, 0, 0, -170, .15f, in_hand);
    flick(THROWN, "flick slantwise, hard, 100 ms", -40, 30, 180, -160, .1f, in_hand);
    flick(THROWN, "the same on a table", -40, 30, 180, -160, .1f, table);
    flick(CALM, "stroked once along the Brick, .5 s", -60, 0, 60, 0, .5f, in_hand);

    start();
    frames(3, in_hand);
    mark();
    down(HOME_X, ON_Y, in_hand);
    go(HOME_X + 130, ON_Y - 60, .6f, in_hand);
    frames(.5f, in_hand);
    up(in_hand);
    float began = (float)s_now;
    frames(12, in_hand);
    say(MOVES, "dragged aside and put there", began);

    start();
    frames(3, in_hand);
    mark();
    down(HOME_X, ON_Y, in_hand);
    go(HOME_X - 140, ON_Y, .5f, in_hand);
    go(HOME_X + 60, ON_Y - 40, .15f, in_hand);
    up(in_hand);
    began = (float)s_now;
    frames(12, in_hand);
    say(THROWN, "dragged left, then thrown right", began);

    tilted(MOVES, "tilted 25 degrees right, slowly", tilt_slow_side);
    tilted(MOVES, "tilted 25 degrees right, quickly", tilt_quick_side);
    tilted(MOVES, "tilted 25 degrees left, quickly", tilt_quick_left);
    tilted(MOVES, "tilted 30 degrees down, quickly", tilt_quick_down);
    tilted(MOVES, "tilted 30 degrees away, quickly", tilt_quick_away);
    tilted(MOVES, "tilted 12 degrees right", tilt_little);
    tilted(MOVES, "tilted to and fro for 12 s", tilt_to_and_fro);
    tilted(MOVES, "tilted from lying on the table", tilt_from_table);

    start();
    frames(5.9f, tilt_quick_left);
    mark();
    down(HOME_X - 30, ON_Y, tilt_quick_left);
    go(HOME_X + 60, ON_Y, .1f, tilt_quick_left);
    up(tilt_quick_left);
    began = (float)s_now;
    frames(12, tilt_quick_left);
    say(THROWN, "flicked right while tilted left", began);

    tilted(CALM, "device picked up, .6 s", picked_up);
    tilted(CALM, "device picked up fast, .3 s", picked_up_fast);
    tilted(CALM, "device picked up slowly, 1 s", picked_up_slowly);
    tilted(CALM, "device put down with a knock", put_down);
    tilted(CALM, "device put down softly", put_down_softly);
    tilted(CALM, "carried while walking", walking);
    tilted(STILL, "held still in a hand", in_hand);
    tilted(STILL, "lying on a table", table);

    static const char *const TICKLE[4] = { "tickled on the Brick", "tickled wide, off both sides", "tickled wide, lifting mid-stroke",
                                           "petted slowly, past its side" };
    for (int k = 0; k < 4; k++) {
        const float reach = k == 0 ? 70 : k == 3 ? 115 : 145, took = k == 3 ? .6f : .13f;
        start();
        frames(3, in_hand);
        mark();
        down(HOME_X, ON_Y, in_hand);
        for (int i = 0; i < 12; i++) {
            const float side = i & 1 ? -reach : reach;
            world_touch_move(&s_w, s_w.p.x, s_w.p.y, s_now);
            const float x0 = s_w.p.x;
            const int n = (int)(took * 60 + .5f);
            for (int j = 1; j <= n; j++) {
                world_touch_move(&s_w, x0 + (HOME_X + side - x0) * soft((float)j / (float)n), ON_Y + 8 * sinf((float)(i * n + j) * .3f), s_now);
                frame(in_hand);
                if (k == 2 && i == 11 && j == n / 2) break;
            }
        }
        up(in_hand);
        began = (float)s_now;
        frames(8, in_hand);
        say(k == 3 ? MOVES : CALM, TICKLE[k], began);
    }
    if (s_check) printf("%s: how the Brick moves\n", s_wrong ? "FAILED" : "passed");
    return s_wrong ? 1 : 0;
}
