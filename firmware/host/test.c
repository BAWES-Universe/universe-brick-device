/* Host tests for movement, gestures, the game, the motion filter and what gets redrawn. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "motion.h"
#include "pc.h"
#include "render_int.h"
#include "sound.h"
#include "screen.h"
#include "keep.h"
#include "touch_latch.h"
#include "world.h"
#include "carry.h"
#include "city.h"
#include "restarts.h"
#include "setup.h"
#include "weather.h"
#include "life.h"

/* Skies for the tests: 0 the time not known, 1 a Kuwait night, 2 rain in London, 3 snow in New York. */
static void sky_of(world_t *w, int k)
{
    outside_t o = { .time_known = k > 0, .utc = 1798147800, .offset_min = 180,
                    .place = { 29.38f, 47.99f, LAND_KUWAIT, GROUND_SEA, 1 }, .weather_known = true, .temp = 17 };
    if (k == 2) o.utc = 1798124400, o.offset_min = 0, o.place = (place_t){ 51.5f, -.13f, LAND_LONDON, GROUND_GRASS, 0 }, o.weather = WX_RAIN, o.temp = 8;
    if (k == 3) o.utc = 1798146000, o.offset_min = -300, o.place = (place_t){ 40.71f, -74.0f, LAND_NEWYORK, GROUND_SEA, 0 }, o.weather = WX_SNOW, o.temp = -3;
    world_set_outside(w, &o);
}

/* any of those skies, at any hour, with any weather */
static void some_sky(world_t *w)
{
    sky_of(w, rand() % 4);
    if (!w->living.outside.time_known) return;
    outside_t o = w->living.outside;
    o.utc += rand() % 90000;
    o.weather = (uint8_t)(rand() % 6);
    o.temp = (int8_t)(rand() % 60 - 10);
    world_set_outside(w, &o);
}

static int failures, checks;
#define CHECK(cond, ...)                                    \
    do {                                                    \
        checks++;                                           \
        if (!(cond)) {                                      \
            failures++;                                     \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);     \
            printf(__VA_ARGS__);                            \
            printf("\n");                                   \
        }                                                   \
    } while (0)

static uint32_t seed = 12345;
static float frand(float lo, float hi)
{
    seed = seed * 1103515245u + 12345u;
    return lo + (hi - lo) * (float)((seed >> 8) & 0xFFFF) / 65535.0f;
}

static void run(world_t *w, float seconds, float dt)
{
    for (float t = 0; t < seconds; t += dt) world_step(w, dt);
}

static bool finite_world(const world_t *w)
{
    return isfinite(w->b.x) && isfinite(w->b.y) && isfinite(w->b.vx) && isfinite(w->b.vy) && isfinite(w->b.q)
        && isfinite(w->b.qv) && isfinite(w->pose.q) && isfinite(w->pose.lean) && isfinite(w->tilt_x)
        && isfinite(w->now) && isfinite(w->game.y) && isfinite(w->game.v);
}

static float from_centre(const world_t *w) { return hypotf(w->b.x - SCREEN_C, w->b.y - BRICK_MID - SCREEN_C); }

/* drags the finger in a straight line, one reading every 16 ms */
static double drag(world_t *w, float x0, float y0, float x1, float y1, float seconds, double t)
{
    const int n = (int)(seconds / .016f) + 1;
    for (int i = 1; i <= n; i++) {
        t += .016;
        world_touch_move(w, x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n, t);
        world_step(w, .016f);
    }
    return t;
}

static void press(world_t *w, double *t, double held);
static void test_returns_home(void)
{
    for (int k = 0; k < 200; k++) {
        world_t w;
        world_init(&w, 0, 1 + k);
        w.b.x = frand(150, 320);
        w.b.y = frand(230, 360);
        w.b.vx = frand(-1700, 1700);
        w.b.vy = frand(-1700, 1700);
        w.b.free = k & 1;
        run(&w, 12, frand(.008f, .06f));
        CHECK(fabsf(w.b.x - HOME_X) < 2 && fabsf(w.b.y - HOME_Y) < 2, "did not return home: %.1f %.1f", w.b.x, w.b.y);
        CHECK(fabsf(w.b.q) < .02f, "still squashed %.3f", w.b.q);
    }
}

static void test_stays_in_circle(void)
{
    world_t w;
    world_init(&w, 0, 7);
    float worst = 0;
    double t = 0;
    for (int i = 0; i < 40000; i++) {
        if (i % 97 == 0) world_set_tilt(&w, frand(-1, 1), frand(-1, 1));
        if (i % 61 == 0) {
            if (w.p.on) world_touch_up(&w, t);
            else world_touch_down(&w, w.b.x, w.b.y - 60, t);
        }
        if (w.p.on) world_touch_move(&w, frand(-50, 520), frand(-50, 520), t);
        if (i % 500 == 0) world_shake(&w);
        const float dt = frand(.001f, .1f);
        world_step(&w, dt);
        t += dt;
        if (w.view != VIEW_HOME) {             /* a random swipe can open the ring */
            world_shake(&w);
            continue;
        }
        if (from_centre(&w) > worst) worst = from_centre(&w);
        if (!finite_world(&w)) break;
    }
    CHECK(finite_world(&w), "not finite");
    CHECK(worst <= BOUNCE_R + .05f, "left the circle: %.3f", worst);
}

static void test_odd_frame_times(void)
{
    const float dts[] = { 0, -1, 1e-9f, 1.0f, 30.0f, INFINITY, NAN, .016f };
    world_t w;
    world_init(&w, 3, 9);
    w.b.vx = 1500;
    w.b.free = true;
    for (int i = 0; i < 4000; i++) world_step(&w, dts[i % 8]);
    CHECK(finite_world(&w), "not finite after odd frame times");
    CHECK(from_centre(&w) <= BOUNCE_R + .05f, "outside after odd frame times");
    world_set_tilt(&w, NAN, INFINITY);
    world_step(&w, .016f);
    CHECK(finite_world(&w), "bad tilt got through");
}

static void test_gestures(void)
{
    world_t w;
    double t;

    /* tap: a poke */
    world_init(&w, 0, 3);
    world_touch_down(&w, 250, 260, 1.0);
    world_step(&w, .016f);
    world_touch_up(&w, 1.1);
    CHECK(w.b.qv > 5 && w.b.vx < 0, "poke: qv %.1f vx %.1f", w.b.qv, w.b.vx);
    CHECK(!w.b.held && !w.b.free, "poke picked it up");

    /* slow stroke: petting, hearts, not picked up */
    world_init(&w, 0, 3);
    world_touch_down(&w, 180, 240, 0);
    t = 0;
    for (int i = 0; i < 4; i++) {
        t = drag(&w, 180, 240, 285, 240, .35f, t);
        t = drag(&w, 285, 240, 180, 240, .35f, t);
    }
    CHECK(w.b.pet > .4f && (w.pose.face == FACE_JOY || w.pose.face == FACE_LOVE), "stroke: pet %.2f face %d", w.b.pet, w.pose.face);
    CHECK(w.b.tk < .5f && !w.b.held, "stroke read as tickle or pick up (tk %.2f)", w.b.tk);

    /* fast back and forth: tickle */
    world_init(&w, 0, 3);
    world_touch_down(&w, 190, 240, 0);
    t = 0;
    for (int i = 0; i < 6; i++) {
        t = drag(&w, 190, 240, 275, 240, .08f, t);
        t = drag(&w, 275, 240, 190, 240, .08f, t);
    }
    CHECK(w.b.tk > .5f && (w.pose.face == FACE_JOY || w.pose.face == FACE_LAUGH), "tickle: tk %.2f face %d", w.b.tk, w.pose.face);
    CHECK(!w.b.held, "tickle picked it up");

    /* one straight drag off itself picks it up; let go while moving fast: fling */
    world_init(&w, 0, 3);
    world_touch_down(&w, 233, 260, 0);
    t = drag(&w, 233, 260, 40, 180, .6f, 0);
    CHECK(w.b.held, "not picked up");
    t = drag(&w, 40, 180, 380, 180, .2f, t);
    world_touch_up(&w, t + .016);
    CHECK(!w.b.held && w.b.free && w.b.vx > 500, "fling: free %d vx %.0f", w.b.free, w.b.vx);
    run(&w, 12, .016f);
    CHECK(!w.b.free && fabsf(w.b.x - HOME_X) < 2, "did not come home after a fling");

    /* the waiting face while held */
    world_init(&w, 0, 3);
    world_touch_down(&w, 233, 240, 0);
    t = drag(&w, 233, 240, 233, 80, .1f, 0);
    run(&w, .4f, .016f);        /* an expression lasts a moment before the next */
    CHECK(w.b.held && w.pose.face == FACE_WAIT, "held face %d", w.pose.face);

    /* held still before letting go: no fling */
    world_init(&w, 0, 3);
    world_touch_down(&w, 233, 260, 0);
    t = drag(&w, 233, 260, 330, 40, .5f, 0);
    CHECK(w.b.held, "not picked up");
    world_touch_up(&w, t + .3);
    CHECK(!w.b.free && w.b.vx == 0 && w.b.vy == 0, "flung although the finger had stopped");

    /* swipes that start beside the Brick: with no link, sideways changes nothing */
    world_init(&w, 2, 3);
    world_touch_down(&w, 340, 100, 0);
    t = drag(&w, 340, 100, 120, 110, .2f, 0);
    world_touch_up(&w, t);
    CHECK(w.color == 2 && w.view == VIEW_HOME, "swipe left with no link");
    /* linked, it brings the next Brick, round and round */
    linkview_t three = { .linked = true, .online = true, .n = 3 };
    three.brick[0].color = 5, three.brick[1].color = 8, three.brick[2].color = 1;
    world_set_link(&w, &three);
    CHECK(w.color == 5, "the Brick in front dresses home: %d", w.color);
    static const int after[4] = { 8, 1, 5, 8 };
    unsigned front = 0;
    for (int i = 0; i < 4; i++) {
        world_touch_down(&w, 340, 100, 0);
        t = drag(&w, 340, 100, 120, 110, .2f, 0);
        world_touch_up(&w, t);
        CHECK(w.color == after[i] && w.view == VIEW_HOME, "swipe left %d: colour %d", i, w.color);
        world_set_link(&w, &three);     /* what the board said before it heard of the swipe */
        CHECK(w.color == after[i], "an old word from the board undid the swipe");
        CHECK(world_take_link_request(&w, &front) == (LINKREQ_FRONT | LINKREQ_SEEN(three.bricks_rev))
              && front == (unsigned)((i + 1) % 3), "front %u", front);
        three.front = (uint8_t)front;
        world_set_link(&w, &three);
    }
    world_touch_down(&w, 120, 100, 0);
    t = drag(&w, 120, 100, 340, 110, .2f, 0);
    world_touch_up(&w, t);
    /* the list changes before the board has taken that swipe: it is not carried over */
    three.bricks_rev++;
    three.front = 0;
    world_set_link(&w, &three);
    CHECK(!(world_take_link_request(&w, &front) & LINKREQ_FRONT) && front == 0, "an old swipe over a new list %u", front);
    CHECK(w.color == 5, "swipe right goes back one, got %d", w.color);
    const linkview_t none = { .lost_rev = 1 };
    world_set_link(&w, &none);
    CHECK(w.color == 2, "with the link gone the device's own colour is back: %d", w.color);
    world_touch_down(&w, 100, 100, 0);
    t = drag(&w, 100, 100, 110, 340, .2f, 0);
    world_touch_up(&w, t);
    CHECK(w.view == VIEW_CONTROLS && w.color == 2, "swipe down did not open the controls");
    world_go(&w, VIEW_HOME, SCREEN_C, SCREEN_C);
    world_touch_down(&w, 90, 380, 0);
    t = drag(&w, 90, 380, 100, 150, .2f, 0);
    world_touch_up(&w, t);
    CHECK(w.view == VIEW_APPS, "swipe up did not open the ring");

    /* the ring: the app opens the game, the middle goes home */
    float x, y;
    world_app_spot(VIEW_FLAPPY - VIEW_FIRST_APP, &x, &y);
    world_touch_down(&w, x, y, 1);
    CHECK(w.sel == VIEW_FLAPPY - VIEW_FIRST_APP, "app not picked");
    world_touch_up(&w, 1.1);
    CHECK(w.view == VIEW_FLAPPY, "app did not open");
    world_shake(&w);
    CHECK(w.view == VIEW_FLAPPY, "a shake threw the game away");
    double bt = 1.5;
    world_button(&w, false, bt);
    press(&w, &bt, .1);
    press(&w, &bt, .1);
    CHECK(w.view == VIEW_HOME, "button: game -> ring -> home");
    world_shake(&w);
    CHECK(w.view == VIEW_HOME && w.dizzy > 1.5f, "shake at home did not make it dizzy");
    w.dizzy = 0;
    world_touch_down(&w, 90, 380, 0);
    t = drag(&w, 90, 380, 100, 150, .2f, 0);
    world_touch_up(&w, t);
    world_touch_down(&w, SCREEN_C, SCREEN_C, 2);
    world_touch_up(&w, 2.1);
    CHECK(w.view == VIEW_HOME, "middle of the ring did not go home");
    world_touch_down(&w, 30, 233, 3);     /* empty spot on the home screen: nothing */
    world_touch_up(&w, 3.1);
    CHECK(w.view == VIEW_HOME && w.b.qv < 5, "tap beside the Brick acted");
}

static void press(world_t *w, double *t, double held)
{
    world_button(w, true, *t);
    *t += held;
    world_button(w, true, *t);
    world_button(w, false, *t);
}

static void test_button(void)
{
    world_t w;
    world_init(&w, 0, 3);
    double t = 0;
    press(&w, &t, .1);           /* already down at start-up: ignored */
    CHECK(w.view == VIEW_HOME, "a button held from start-up acted");
    press(&w, &t, .1);
    CHECK(w.view == VIEW_APPS, "home -> ring");
    press(&w, &t, .1);
    CHECK(w.view == VIEW_HOME, "ring -> home");
    press(&w, &t, 2.0);
    CHECK(w.view == VIEW_HOME, "a long press is not a short one");
    press(&w, &t, .1);
    float x, y;
    world_app_spot(VIEW_FLAPPY - VIEW_FIRST_APP, &x, &y);
    world_touch_down(&w, x, y, t);
    world_touch_up(&w, t + .1);
    press(&w, &t, .1);
    CHECK(w.view == VIEW_APPS, "game -> ring");
}

static void open_game(world_t *w, uint32_t s)
{
    world_init(w, 0, s);
    double t = 0;
    world_button(w, false, t);
    press(w, &t, .1);
    float x, y;
    world_app_spot(VIEW_FLAPPY - VIEW_FIRST_APP, &x, &y);
    world_touch_down(w, x, y, t);
    world_touch_up(w, t + .1);
}

static void flap(world_t *w)
{
    world_touch_down(w, 233, 200, w->now);
    world_touch_up(w, w->now);
}

/* flaps when it has fallen below the middle of the next gap */
static void autoplay(world_t *w)
{
    float ahead = 1e9f, gap = 233;
    for (int i = 0; i < WALLS; i++) {
        const float x = w->game.wall[i].x;
        if (x > FLAPPY_X - 56 && x < ahead) {
            ahead = x;
            gap = w->game.wall[i].gap;
        }
    }
    if (w->game.y > gap + 25 && w->game.v > 0) flap(w);
}

static void test_game(void)
{
    world_t w;
    open_game(&w, 5);
    CHECK(w.view == VIEW_FLAPPY && !w.game.run && !w.game.dead, "game not ready");
    run(&w, 1, .016f);
    CHECK(w.game.y == 210 && w.game.wall[0].x == 430, "moved before the first tap");

    /* floor */
    flap(&w);
    run(&w, 3, .016f);
    CHECK(w.game.dead && !w.game.run && w.game.y > 400, "did not hit the floor: y %.0f", w.game.y);
    CHECK(w.nbits == 0 || w.nbits <= 18, "bits %d", w.nbits);
    open_game(&w, 5);
    flap(&w);
    run(&w, 3, .016f);
    const float resting = w.game.y;
    run(&w, 1, .016f);
    CHECK(w.game.y == resting, "kept falling after the hit");

    /* restart: not straight away, then from the beginning */
    const double hit = w.game.dead_at;
    w.now = hit + .2;
    flap(&w);
    CHECK(w.game.dead, "restarted within half a second");
    w.now = hit + .7;
    flap(&w);
    CHECK(!w.game.dead && w.game.run && w.game.score == 0 && w.game.wall[0].x == 430, "did not restart");

    /* ceiling */
    for (int i = 0; i < 200 && !w.game.dead; i++) {
        if (i % 4 == 0) flap(&w);
        w.game.wall[0].x = w.game.wall[1].x = w.game.wall[2].x = 600;
        world_step(&w, .016f);
    }
    CHECK(w.game.dead && w.game.y < 10, "did not hit the ceiling: y %.0f", w.game.y);

    /* wall */
    open_game(&w, 5);
    flap(&w);
    w.game.wall[0].x = 230;
    w.game.wall[0].gap = 340;
    for (int i = 0; i < 100 && !w.game.dead; i++) {
        if (w.game.v > 0 && w.game.y > 200) flap(&w);
        world_step(&w, .016f);
    }
    CHECK(w.game.dead && w.game.wall[0].x < FLAPPY_X + 57 && w.game.score == 0, "flew through a wall");

    /* scoring: one point as a wall goes by */
    open_game(&w, 5);
    flap(&w);
    w.game.wall[0].x = FLAPPY_X + .5f;
    w.game.wall[0].gap = w.game.y;
    world_step(&w, .01f);
    CHECK(w.game.score == 1 && w.game.best == 1, "score %d best %d", w.game.score, w.game.best);
    world_step(&w, .01f);
    CHECK(w.game.score == 1, "counted twice");

    /* same play at 30 and 60 frames a second: flaps at the same moments */
    world_t a, b;
    open_game(&a, 11);
    open_game(&b, 11);
    flap(&a);
    flap(&b);
    for (int i = 0; i < 45; i++) {                     /* 1.5 seconds in 1/30 s slices */
        if (i && i % 17 == 0) {
            flap(&a);
            flap(&b);
        }
        world_step(&a, 1.0f / 30);
        world_step(&b, 1.0f / 60);
        world_step(&b, 1.0f / 60);
    }
    CHECK(fabsf(a.game.y - b.game.y) < 3 && fabsf(a.game.wall[0].x - b.game.wall[0].x) < 1,
          "30 vs 60: y %.1f %.1f wall %.1f %.1f", a.game.y, b.game.y, a.game.wall[0].x, b.game.wall[0].x);
    CHECK(a.game.dead == b.game.dead, "30 vs 60 ended differently");

    /* an automatic player gets past several walls, at either frame rate */
    const float rates[] = { 1.0f / 30, 1.0f / 60, 1.0f / 45 };
    for (int k = 0; k < 3; k++) {
        open_game(&w, 21);
        flap(&w);
        for (int i = 0; i < 3000 && !w.game.dead && w.game.score < 12; i++) {
            autoplay(&w);
            world_step(&w, rates[k]);
        }
        CHECK(w.game.score >= 8, "automatic player only passed %d at %.0f fps", w.game.score, 1 / rates[k]);
    }

    /* leaving ends the round and keeps the best */
    const int best = w.game.best;
    double t = w.now;
    press(&w, &t, .1);
    CHECK(w.view == VIEW_APPS && !w.game.run && w.game.best == best, "best lost on leaving");
}

/* m feeds for some seconds; returns how many shakes were seen */
static int feed(motion_t *m, float seconds, void (*at)(float t, float *x, float *y, float *z), float *clock)
{
    int shakes = 0;
    for (float s = 0; s < seconds; s += .01f) {
        float x, y, z;
        *clock += .01f;
        at(*clock, &x, &y, &z);
        shakes += motion_feed(m, x, y, z, .01f);
    }
    return shakes;
}

static void flat(float t, float *x, float *y, float *z) { (void)t; *x = 0; *y = 0; *z = 1; }
static void upright(float t, float *x, float *y, float *z) { (void)t; *x = 0; *y = 1; *z = 0; }
static void tipped(float t, float *x, float *y, float *z) { (void)t; *x = 0; *y = -.26f; *z = .97f; }
/* lying on a table: the sensor's own noise, a couple of thousandths of g */
static void on_table(float t, float *x, float *y, float *z) { *x = .002f * sinf(t * 913); *y = .002f * sinf(t * 577 + 1); *z = 1 + .002f * sinf(t * 761 + 2); }
/* held in a hand, as still as a person can: a slow sway of under a degree and a fine tremble */
static void in_a_hand(float t, float *x, float *y, float *z) { *x = .012f * sinf(t * 5.1f) + .004f * sinf(t * 55); *y = .25f + .012f * sinf(t * 3.7f + 1); *z = .968f; }
static void shaking(float t, float *x, float *y, float *z) { *x = 1.8f * sinf(t * 6.2832f * 4); *y = 0; *z = 1; }
static void walking(float t, float *x, float *y, float *z) { *x = .1f * sinf(t * 6.28f); *y = .2f * sinf(t * 12.6f); *z = 1 + .3f * sinf(t * 12.6f); }

static void test_motion(void)
{
    motion_t m;
    float t = 0;
    motion_init(&m);
    CHECK(feed(&m, 3, upright, &t) == 0 && fabsf(m.tilt_x) < .05f && fabsf(m.tilt_y) < .05f,
          "held upright and still should be level: %.2f %.2f", m.tilt_x, m.tilt_y);
    motion_init(&m);
    feed(&m, 3, flat, &t);
    CHECK(feed(&m, .4f, tipped, &t) == 0, "a tip read as a shake");
    CHECK(fabsf(m.tilt_x) < .2f, "lifted off a table quickly, that is no tilt: %.2f", m.tilt_x);
    feed(&m, 5, in_a_hand, &t);
    const float level = m.tilt_x;
    feed(&m, .4f, tipped, &t);
    CHECK(fabsf(m.tilt_x - level) > .3f, "a tip in the hand should show: %.2f, then %.2f", level, m.tilt_x);
    feed(&m, 40, tipped, &t);
    CHECK(fabsf(m.tilt_x) < .05f, "the new way of holding it should become level: %.2f", m.tilt_x);
    motion_init(&m);
    feed(&m, 2, flat, &t);
    CHECK(feed(&m, 10, walking, &t) == 0, "walking read as a shake");
    CHECK(feed(&m, 1.5f, shaking, &t) == 1, "a shake should be seen once");
    /* jolts a second apart, as after missed sensor readings, are not one shake */
    motion_init(&m);
    motion_feed(&m, 0, 0, 1, .01f);
    bool slow = false;
    for (int i = 0; i < 6; i++) slow |= motion_feed(&m, i % 2 ? -1.0f : 1.0f, 0, 1, 1.0f);
    CHECK(!slow, "jolts a second apart read as a shake");
    CHECK(!motion_feed(&m, NAN, 0, 1, .01f) && isfinite(m.tilt_x), "bad reading got through");
    CHECK(!motion_feed(&m, 0, 0, 1, 0) && !motion_feed(&m, 0, 0, 1, NAN), "bad time got through");

    /* Waveshare's mapping: screen x is the chip's y, screen y the chip's x */
    motion_init(&m);
    motion_feed(&m, .3f, -.1f, .9f, .01f);
    feed(&m, .1f, flat, &t);
    motion_init(&m);
    for (int i = 0; i < 100; i++) motion_feed(&m, .3f, -.1f, .95f, .01f);
    CHECK(fabsf(m.gravity_x + .1f) < .001f && fabsf(m.gravity_y - .3f) < .001f && fabsf(m.face_z - .95f) < .001f,
          "gravity on the screen: %.3f %.3f %.3f", m.gravity_x, m.gravity_y, m.face_z);

    /* in a hand or on a table */
    motion_init(&m);
    feed(&m, 6, on_table, &t);
    CHECK(!m.in_hand, "a table read as a hand (%.4f)", m.wander);
    feed(&m, 3, in_a_hand, &t);
    CHECK(m.in_hand, "a still hand read as a table (%.4f)", m.wander);
    feed(&m, 8, on_table, &t);
    CHECK(!m.in_hand, "still held after being put down (%.4f)", m.wander);
}

/* some word from the board about linking, as odd as it can be */
static void any_link(world_t *w)
{
    static const char *const NAME[4] = { "Pip", "", "A name of exactly forty letters, or so..", "Recipe Brick" };
    linkview_t v = w->link.v;
    v.stage = (uint8_t)frand(0, LINKV_FAILED + .99f);
    v.linked = frand(0, 1) < .5f;
    v.online = v.linked && frand(0, 1) < .7f;
    v.update = frand(0, 1) < .1f;
    v.n = (uint8_t)(frand(0, 1) < .2f ? LINK_MAX_SEATS : frand(0, 5.99f));
    v.more = (uint8_t)(frand(0, 1) < .2f ? frand(1, 40) : 0);
    v.front = v.n ? (uint8_t)frand(0, v.n - .01f) : 0;
    for (int i = 0; i < v.n; i++) {
        strcpy(v.brick[i].name, NAME[(int)frand(0, 3.99f)]);
        v.brick[i].color = (uint8_t)frand(0, BRICK_COLORS - .01f);
    }
    strcpy(v.code, "482915");
    strcpy(v.owner, NAME[(int)frand(0, 3.99f)]);
    strcpy(v.url, "https://play.example.test/device#code=abcdefghijklmnopqrstuvwxyz012345");
    for (size_t i = strlen(v.url), end = (size_t)frand(0, sizeof v.url - 1); i < end; i++) v.url[i] = 'a' + (char)(i % 26), v.url[i + 1] = 0;
    if (frand(0, 1) < .1f) v.linked_rev++;
    if (frand(0, 1) < .1f) v.lost_rev++;
    world_set_link(w, &v);
    w->net.v.link = frand(0, 1) < .7f ? LINK_ON : LINK_OFF;
}

/* something random happens, as a person might do it */
static void poke_about(world_t *w, double *t)
{
    const float r = frand(0, 1);
    if (r < .02f) world_shake(w);
    else if (r < .05f) { world_button(w, true, *t); world_button(w, false, *t + .05); }
    else if (r < .12f) {
        if (w->p.on) world_touch_up(w, *t);
        else world_touch_down(w, frand(20, 446), frand(20, 446), *t);
    } else if (r < .14f) world_set_tilt(w, frand(-1, 1), frand(-1, 1));
    else if (r < .16f && w->view == VIEW_HOME) w->color = (int)frand(0, BRICK_COLORS - .01f);
    else if (r < .17f && w->view == VIEW_HOME) some_sky(w);
    else if (r < .19f && w->view == VIEW_APPS) { float x, y; world_app_spot(VIEW_FLAPPY - VIEW_FIRST_APP, &x, &y); world_touch_down(w, x, y, *t); world_touch_up(w, *t + .05); }
    if (w->p.on) world_touch_move(w, w->p.x + frand(-40, 40), w->p.y + frand(-40, 40), *t);
    if (w->view == VIEW_FLAPPY) autoplay(w);
    /* now and then, straight to any screen, and the things only time or the board bring */
    if (frand(0, 1) < .006f) {
        const view_t to = (view_t)(int)frand(0, VIEW_COUNT - .01f);
        if (to == VIEW_LINK) {
            any_link(w);
            w->link.page = (uint8_t)frand(0, LINKPAGE_GONE + .99f);
            w->link.since = w->now;
        }
        world_go(w, to, frand(20, 446), frand(20, 446));
    }
    if (frand(0, 1) < .004f) any_link(w);
    if (frand(0, 1) < .003f) { if (music_playing()) music_pause(); else music_play((int)frand(0, 2.99f)); }
    if (frand(0, 1) < .003f) w->app.ctl.battery = (int)frand(-1, 100.9f);
    if (w->view == VIEW_BALANCE) world_set_gravity(w, frand(-.3f, .3f), frand(-.3f, .3f), .93f, frand(0, 1) < .9f);
    world_background(w, *t, .03f);
}

/* What is redrawn piece by piece must be exactly what drawing it all again would give. */
static void test_incremental_matches_full(void)
{
    static uint16_t fb[2][SCREEN_PX * SCREEN_PX], bg[2][SCREEN_PX * SCREEN_PX];
    static render_t part, full;
    render_init(&part, fb[0], bg[0]);
    render_init(&full, fb[1], bg[1]);
    world_t w;
    world_init(&w, 0, 99);
    static uint8_t ink[INK_PX * INK_PX];
    memset(ink, 0, sizeof ink);
    world_set_ink(&w, ink);
    double t = 0;
    world_button(&w, false, t);
    int bad = 0, seen[VIEW_COUNT] = { 0 }, most_rects = 0, most_ops = 0, overlapping = 0;
    double area[VIEW_COUNT] = { 0 };
    for (int i = 0; i < 40000; i++) {
        poke_about(&w, &t);
        const float dt = frand(.012f, .05f);
        world_step(&w, dt);
        t += dt;
        render_frame(&part, &w);
        if (part.nrects > most_rects) most_rects = part.nrects;
        for (int a = 0; a < part.nrects; a++)       /* and no pixel is handed to the screen twice */
            for (int b = a + 1; b < part.nrects; b++)
                if (part.rects[a].x0 <= part.rects[b].x1 && part.rects[b].x0 <= part.rects[a].x1
                    && part.rects[a].y0 <= part.rects[b].y1 && part.rects[b].y0 <= part.rects[a].y1)
                    overlapping++;
        if (part.nops[part.cur] > most_ops) most_ops = part.nops[part.cur];
        seen[w.view]++;
        for (int k = 0; k < part.nrects; k++)
            area[w.view] += (double)(part.rects[k].x1 - part.rects[k].x0 + 1) * (part.rects[k].y1 - part.rects[k].y0 + 1);
        /* (a new sky is painted a part at a time, which test_picture_bands checks) */
        if (i % 7 == 0 && (w.view != VIEW_HOME || (part.made < 0 && part.have_picture == w.living.picture))) {
            render_reset(&full);
            render_frame(&full, &w);
            /* inside the round glass only: what lies outside it is never drawn again */
            int n = 0, at = 0;
            for (int p = 0; p < SCREEN_PX * SCREEN_PX; p++) {
                const float dx = p % SCREEN_PX + .5f - SCREEN_C, dy = p / SCREEN_PX + .5f - SCREEN_C;
                if (fb[0][p] != fb[1][p] && dx * dx + dy * dy <= 235.8f * 235.8f) { n++; at = p; }
            }
            if (n && ++bad < 4) {
                printf("  differs at frame %d view %d sky %d: %d px, last at %d,%d\n", i, w.view, w.living.sky.land, n,
                       at % SCREEN_PX, at / SCREEN_PX);
            }
        }
    }
    CHECK(!bad, "%d frames differ from a full redraw", bad);
    CHECK(most_rects <= MAX_RECTS, "too many rectangles %d", most_rects);
    CHECK(!overlapping, "%d pairs of rectangles overlap", overlapping);
    for (int v = 0; v < VIEW_COUNT; v++) CHECK(seen[v] > 100, "view %d only seen for %d frames", v, seen[v]);
    CHECK(most_ops < MAX_OPS, "the list of things to draw filled up: %d", most_ops);
    printf("  most things drawn at once: %d\n", most_ops);
    for (int v = 0; v < VIEW_COUNT; v++)
        printf("  view %d: %d frames, on average %.0f%% of the screen redrawn\n", v, seen[v],
               100 * area[v] / seen[v] / (SCREEN_PX * SCREEN_PX));
}

/* How much is sent to the glass in ordinary use, which sets the frame rate. */
static void report_redraw(void)
{
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
    static render_t r;
    static const char *const name[] = { "home, no time", "home, night", "home, rain", "home, snow", "game" };
    for (int k = 0; k < 5; k++) {
        world_t w;
        if (k < 4) {
            world_init(&w, 0, 4);
            sky_of(&w, k);
        }
        else open_game(&w, 21);
        render_init(&r, fb, bg);
        if (k == 4) {
            run(&w, .5f, .025f);
            flap(&w);
        }
        render_frame(&r, &w);
        double px = 0, most = 0;
        int n = 0;
        for (int i = 0; i < 400; i++) {
            if (k == 4) {
                if (w.game.dead) break;
                autoplay(&w);
            }
            world_step(&w, .025f);
            render_frame(&r, &w);
            double a = 0;
            for (int j = 0; j < r.nrects; j++)
                a += (double)(r.rects[j].x1 - r.rects[j].x0 + 1) * (r.rects[j].y1 - r.rects[j].y0 + 1);
            px += a;
            if (a > most) most = a;
            n++;
        }
        /* 40 MHz on four wires = 20 million bytes a second */
        printf("  %-13s average %5.1f KB a frame (%4.1f ms on the wire), most %5.1f KB (%4.1f ms)\n", name[k],
               px / n * 2 / 1024, px / n * 2 / 20000, most * 2 / 1024, most * 2 / 20000);
    }
}

/* The glass is round: its corners are never seen, and the picture there is not kept up to date. */
static bool on_glass(int x, int y)
{
    const int dx = x - SCREEN_C, dy = y - SCREEN_C;
    return dx * dx + dy * dy <= SCREEN_C * SCREEN_C;
}

static bool glass_is(const uint16_t *picture)
{
    for (int y = 0; y < SCREEN_PX; y++)
        for (int x = 0; x < SCREEN_PX; x++)
            if (on_glass(x, y) && pc_panel[y * SCREEN_PX + x] != picture[y * SCREEN_PX + x]) {
                printf("  glass at %d,%d is %04x, wanted %04x\n", x, y, pc_panel[y * SCREEN_PX + x], picture[y * SCREEN_PX + x]);
                return false;
            }
    return true;
}

/* The board's own screen code, on LVGL, with a finger: what lands on the glass is the picture. */
static void test_on_lvgl(void)
{
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
    static render_t r;
    static screen_t s;
    static world_t w;
    pc_display_start();
    world_init(&w, 0, 8);
    render_init(&r, fb, bg);
    static const screen_board_t glass = { .strip = pc_strip, .send = pc_send };
    screen_start(&s, lv_screen_active(), &w, &r, &glass);
    pc_run(200);
    CHECK(glass_is(fb), "first picture did not reach the glass");

    pc_finger(233, 260, true);   pc_run(80);
    pc_finger(233, 260, false);  pc_run(40);
    CHECK(fabsf(w.b.q) > .005f, "a tap did not reach the Brick");
    pc_run(600);
    CHECK(glass_is(fb), "glass differs after a poke");

    linkview_t two = { .linked = true, .online = true, .n = 2 };
    strcpy(two.brick[0].name, "Pip");
    strcpy(two.brick[1].name, "Recipe");
    two.brick[1].color = 5;
    world_set_link(&w, &two);
    pc_run(200);
    CHECK(glass_is(fb), "glass differs with a Brick's name");
    for (int i = 0; i <= 10; i++) { pc_finger(380 - i * 26, 100, true); pc_run(17); }
    pc_finger(120, 100, false);  pc_run(200);
    CHECK(w.color == 5 && w.view == VIEW_HOME, "swipe did not change the Brick (%d)", w.color);
    CHECK(glass_is(fb), "glass differs after changing Brick");
    sky_of(&w, 1);
    pc_run(200);
    CHECK(glass_is(fb), "glass differs at night");

    /* a piece that does not go out, or no strip to paint in: it all goes again */
    pc_sends_to_fail = 3;
    sky_of(&w, 2);
    pc_run(300);
    CHECK(pc_sends_to_fail == 0 && glass_is(fb), "glass differs after pieces did not go out");
    pc_strips_to_fail = 3;
    sky_of(&w, 1);
    pc_run(300);
    CHECK(pc_strips_to_fail == 0 && glass_is(fb), "glass differs after no strip came free");

    for (int i = 0; i <= 10; i++) { pc_finger(233, 420 - i * 26, true); pc_run(17); }
    pc_finger(233, 160, false);  pc_run(120);
    CHECK(w.view == VIEW_APPS, "swipe up did not open the ring");
    pc_run(500);
    CHECK(glass_is(fb), "glass differs on the ring");

    pc_finger(65, 233, true);    pc_run(80);
    pc_finger(65, 233, false);   pc_run(600);
    CHECK(w.view == VIEW_FLAPPY, "tapping the app did not open it");
    pc_finger(233, 300, true);   pc_run(60);
    pc_finger(233, 300, false);
    CHECK(w.game.run, "tap did not start the game");
    pc_run(2500);
    CHECK(glass_is(fb), "glass differs in the game");
    CHECK(s.worst_ms <= 17, "frame timer gap %u ms", (unsigned)s.worst_ms);
    CHECK(pc_odd_windows == 0, "%d windows with odd edges", pc_odd_windows);
    lv_timer_delete(s.timer);
    lv_obj_delete(s.touch);
}

/* ------------------------------------------------------------ dimming and sleep: the rules alone */

/* runs power.c in frames of `gap` ms for `ms`, noting the first panel command */
static panel_cmd_t idle_for(power_t *p, uint32_t ms, uint32_t gap)
{
    panel_cmd_t seen = PANEL_NONE;
    for (uint32_t t = 0; t < ms; t += gap) {
        const panel_cmd_t c = power_step(p, gap, false);
        if (c != PANEL_NONE && seen == PANEL_NONE) seen = c;
    }
    return seen;
}

static void test_power_rules(void)
{
    power_t p;
    power_init(&p);
    CHECK(p.state == POWER_AWAKE && p.brightness == POWER_BRIGHT, "does not start lit");
    idle_for(&p, 19984, 16);
    CHECK(p.state == POWER_AWAKE, "dimmed early");
    idle_for(&p, 16, 16);
    CHECK(p.state == POWER_DIMMED, "not dimmed at 20 s (%s)", power_name(&p));
    idle_for(&p, 256, 16);
    CHECK(p.brightness < POWER_BRIGHT && p.brightness > POWER_DIM, "no fade, %d", p.brightness);
    idle_for(&p, 256, 16);
    CHECK(p.brightness == POWER_DIM, "dim level %d", p.brightness);
    idle_for(&p, 9440, 16);
    CHECK(p.state == POWER_DIMMED, "slept early (%s)", power_name(&p));
    idle_for(&p, 48, 16);
    CHECK(p.state == POWER_FADING, "not going to sleep at 30 s (%s)", power_name(&p));
    CHECK(idle_for(&p, 520, 16) == PANEL_SLEEP, "screen not told to sleep");
    CHECK(p.state == POWER_ASLEEP && p.brightness == 0, "not asleep and dark");
    CHECK(idle_for(&p, 3600 * 1000, 1000) == PANEL_NONE && p.state == POWER_ASLEEP, "did not stay asleep");

    /* waking: one command, a wait, the other, and a touch that came and went is enough */
    CHECK(power_step(&p, 50, true) == PANEL_SLEEP_OUT, "no sleep out");
    CHECK(p.brightness == 0 && !power_draws(&p), "lit or drawing before the screen chip is ready");
    CHECK(idle_for(&p, 112, 16) == PANEL_NONE, "display on too soon");
    CHECK(power_step(&p, 30, false) == PANEL_ON && p.state == POWER_AWAKE && p.brightness == POWER_BRIGHT,
          "did not come on");

    /* woken before the screen chip has settled from going to sleep: waits, then wakes */
    power_init(&p);
    power_step(&p, 25000, false);
    power_step(&p, 12000, false);
    CHECK(power_step(&p, 600, false) == PANEL_SLEEP, "setup");
    CHECK(power_step(&p, 16, true) == PANEL_NONE, "sleep out too soon after sleep in");
    CHECK(power_step(&p, 50, false) == PANEL_NONE, "sleep out too soon after sleep in");
    CHECK(power_step(&p, 80, false) == PANEL_SLEEP_OUT, "the early touch was forgotten");

    /* activity while dimmed or fading wakes at once, with no screen command */
    power_init(&p);
    idle_for(&p, 21000, 16);
    CHECK(power_step(&p, 16, true) == PANEL_NONE && p.state == POWER_AWAKE && p.brightness == POWER_BRIGHT,
          "dim did not wake");
    idle_for(&p, 30200, 16);
    CHECK(p.state == POWER_FADING, "setup fading (%s)", power_name(&p));
    CHECK(power_step(&p, 16, true) == PANEL_NONE && p.state == POWER_AWAKE, "fade did not wake");

    /* long stalls take one step at a time, and huge gaps do not wrap the counters round */
    power_init(&p);
    CHECK(power_step(&p, UINT32_MAX, false) == PANEL_NONE && p.state == POWER_DIMMED, "stall 1");
    CHECK(power_step(&p, UINT32_MAX, false) == PANEL_NONE && p.state == POWER_FADING, "stall 2");
    CHECK(power_step(&p, UINT32_MAX, false) == PANEL_SLEEP && p.state == POWER_ASLEEP, "stall 3");
    CHECK(power_step(&p, UINT32_MAX, false) == PANEL_NONE && p.t_ms == UINT32_MAX, "stall 4");
    power_init(&p);
    p.idle_ms = UINT32_MAX - 5;
    power_step(&p, 100, false);
    CHECK(p.state == POWER_DIMMED && p.idle_ms == UINT32_MAX, "idle count wrapped");
}

/* ------------------------------------------------------------ real movement, and not a buzzing desk */

typedef void (*reading_fn)(float t, float *x, float *y, float *z);

/* seconds of "moving" seen, reading every `ms` */
static float moving_for(reading_fn at, float seconds, int ms, float *first, float *last)
{
    motion_t m;
    motion_init(&m);
    float total = 0;
    if (first) *first = -1;
    if (last) *last = -1;
    for (int i = 0; i * ms < seconds * 1000; i++) {
        const float t = i * ms / 1000.0f;
        float x, y, z;
        at(t, &x, &y, &z);
        motion_feed(&m, x, y, z, ms / 1000.0f);
        if (m.moving) {
            total += ms / 1000.0f;
            if (first && *first < 0) *first = t;
            if (last) *last = t;
        }
    }
    return total;
}

static float buzz_hz, buzz_g;
static void buzzing(float t, float *x, float *y, float *z)
{
    const float a = buzz_g * sinf(t * 6.2831853f * buzz_hz);
    *x = a * .6f + frand(-.01f, .01f);
    *y = a * .5f + frand(-.01f, .01f);
    *z = 1 + a + frand(-.01f, .01f);
}
static void typing(float t, float *x, float *y, float *z)
{
    *x = *y = 0;
    *z = fmodf(t + .12f, .23f) < .005f ? 1.35f : 1 + frand(-.015f, .015f);    /* not the very first reading */
}
/* lifted off the table at 2 s, tipped towards the face, then held still */
static void picked_up(float t, float *x, float *y, float *z)
{
    const float u = t < 2 ? 0 : t > 2.7f ? 1 : (t - 2) / .7f;
    *x = 0;
    *y = sinf(u * .7f);
    *z = cosf(u * .7f) + (t > 2 && t < 2.3f ? .15f : 0);
}
/* turned slowly in the hand: 30 degrees over two seconds */
static void turned(float t, float *x, float *y, float *z)
{
    const float u = t < 2 ? 0 : t > 4 ? 1 : (t - 2) / 2;
    *x = sinf(u * .52f);
    *y = 0;
    *z = cosf(u * .52f);
}

static void test_movement(void)
{
    const int reads[] = { MOTION_READ_AWAKE_MS, MOTION_READ_ASLEEP_MS };
    const float hz[] = { 13, 30, 47, 50, 60, 120, 173 }, g[] = { .03f, .08f, .12f };
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < 7; i++)
            for (int j = 0; j < 3; j++) {
                buzz_hz = hz[i];
                buzz_g = g[j];
                const float s = moving_for(buzzing, 60, reads[k], NULL, NULL);
                CHECK(s == 0, "desk buzz %g Hz %g g counted as movement for %.2f s (every %d ms)",
                      buzz_hz, buzz_g, s, reads[k]);
            }
        CHECK(moving_for(typing, 60, reads[k], NULL, NULL) == 0, "typing counted as movement (%d ms)", reads[k]);

        float first, last;
        moving_for(picked_up, 20, reads[k], &first, &last);
        CHECK(first >= 2 && first < 2.4f, "pick-up noticed at %.2f s (every %d ms)", first, reads[k]);
        CHECK(last < 8, "still 'moving' at %.2f s after being picked up (%d ms)", last, reads[k]);
        moving_for(turned, 20, reads[k], &first, &last);
        CHECK(first >= 2 && first < 3.2f, "slow turn noticed at %.2f s (every %d ms)", first, reads[k]);
        CHECK(last < 9, "still 'moving' at %.2f s after a slow turn (%d ms)", last, reads[k]);
    }
}

/* ------------------------------------------------------------ dimming and sleep on the board's screen code */

static struct {
    screen_in_t in;
    int light;              /* last brightness sent */
    bool on, sleeping;      /* what the screen chip has been told */
    int sleeps, wakes, on_count;
    uint32_t slept_at, out_at, on_at, lit_at;
    int flushes_at_on, flushes_at_lit;
    bool bad_order;
    int refuse_out, refuse_on;      /* this many wake commands fail first */
    uint32_t saves, save_ms;        /* writes to flash to be told of */
} board;

static void board_saves(uint32_t *count, uint32_t *longest_ms)
{
    *count = board.saves;
    *longest_ms = board.save_ms;
    board.saves = board.save_ms = 0;
}

static void rig_feed(void);

static void board_input(screen_in_t *in)
{
    rig_feed();
    *in = board.in;
    in->seconds = pc_clock() / 1000.0;
    board.in.moved = board.in.shaken = false;      /* these are true once */
    board.in.lift = 0;
}

static void board_light(int percent)
{
    if (percent > 0 && (board.sleeping || !board.on)) board.bad_order = true;
    if (percent > 0 && board.light == 0) {
        board.lit_at = pc_clock();
        board.flushes_at_lit = pc_flushes;
    }
    board.light = percent;
}

static struct { int stuck, menus, visits, woke; char last[80], visit[256], wake[80]; } said;

static int64_t board_micros(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static void board_note(const char *line)
{
    if (!strncmp(line, "left ", 5)) {
        said.visits++;
        snprintf(said.visit, sizeof said.visit, "%s", line);
    }
    said.stuck += !strncmp(line, "power button", 12);
    if (!strncmp(line, "woke by ", 8)) {
        said.woke++;
        snprintf(said.wake, sizeof said.wake, "%s", line);
    }
    if (!strncmp(line, "menu opened", 11)) {
        said.menus++;
        snprintf(said.last, sizeof said.last, "%s", line);
    }
}

static bool board_panel(panel_cmd_t cmd)
{
    if (board.light != 0) board.bad_order = true;          /* only ever in the dark */
    if (cmd == PANEL_SLEEP_OUT && board.refuse_out > 0) { board.refuse_out--; return false; }
    if (cmd == PANEL_ON && board.refuse_on > 0) { board.refuse_on--; return false; }
    if (cmd == PANEL_SLEEP) {
        board.on = false;
        board.sleeping = true;
        board.sleeps++;
        board.slept_at = pc_clock();
    } else if (cmd == PANEL_SLEEP_OUT) {
        if (!board.sleeping || pc_clock() - board.slept_at < 120) board.bad_order = true;
        board.sleeping = false;
        board.wakes++;
        board.out_at = pc_clock();
    } else if (cmd == PANEL_ON) {
        if (board.sleeping || pc_clock() - board.out_at < 120) board.bad_order = true;
        board.on = true;
        board.on_count++;
        board.on_at = pc_clock();
        board.flushes_at_on = pc_flushes;
    }
    return true;
}

static screen_t ps;
static world_t pw;
static uint16_t pfb[SCREEN_PX * SCREEN_PX], pbg[SCREEN_PX * SCREEN_PX];
static render_t pr;

/* what the screens ask of the board's voice */
static struct {
    talkask_t last;
    int quiet, drop, stop, done, listen, send, play;
    talkview_t view;
} voice;

static void board_talk(const talkask_t *ask)
{
    voice.last = *ask;
    voice.quiet += !!(ask->bits & TALKDO_QUIET);
    voice.drop += !!(ask->bits & TALKDO_DROP);
    voice.stop += !!(ask->bits & TALKDO_STOP);
    voice.done += !!(ask->bits & TALKDO_DONE);
    voice.listen += !!(ask->bits & TALKDO_LISTEN);
    voice.send += !!(ask->bits & TALKDO_SEND);
    voice.play += !!(ask->bits & TALKDO_PLAY);
}

/* as the Brick asks while it may sleep; 0 while it may not, which is every test but its own */
static uint32_t s_dark_wait, s_dark_calls;
static uint32_t board_dark(void)
{
    s_dark_calls++;
    return s_dark_wait;
}

/* a freshly switched-on device */
static void power_up(uint32_t seed_value)
{
    static const screen_board_t hooks = { board_input, board_light, board_panel, board_note, board_micros, pc_strip,
                                          pc_send, board_saves, NULL, NULL, board_talk, board_dark };
    if (ps.timer) {
        lv_timer_delete(ps.timer);
        lv_obj_delete(ps.touch);
    }
    pc_finger(0, 0, false);
    pc_run(100);
    memset(&board, 0, sizeof board);
    memset(&voice, 0, sizeof voice);
    board.in.talk.view = &voice.view;
    board.on = true;
    board.light = POWER_BRIGHT;
    world_init(&pw, 0, seed_value);
    render_init(&pr, pfb, pbg);
    screen_start(&ps, lv_screen_active(), &pw, &pr, &hooks);
    pc_run(200);
}

/* what is on the glass is the picture, wherever the nudge has put it */
static bool glass_matches(void)
{
    static const int place[4][2] = { { 0, 0 }, { NUDGE_PX, 0 }, { NUDGE_PX, NUDGE_PX }, { 0, NUDGE_PX } };
    const int ox = place[ps.nudge][0], oy = place[ps.nudge][1];
    for (int y = 0; y < SCREEN_PX; y++)
        for (int x = 0; x < SCREEN_PX; x++) {
            const uint16_t want = x < ox || y < oy ? 0 : pfb[(y - oy) * SCREEN_PX + x - ox];
            if (on_glass(x, y) && pc_panel[y * SCREEN_PX + x] != want) {
                printf("  glass at %d,%d is %04x, wanted %04x (place %d)\n", x, y, pc_panel[y * SCREEN_PX + x], want, ps.nudge);
                return false;
            }
        }
    return true;
}

static void to_sleep(void)
{
    pc_run(32000);
    CHECK(ps.power.state == POWER_ASLEEP && board.sleeping && board.light == 0, "did not get to sleep (%s)",
          power_name(&ps.power));
}

/* picked up to look at: the glass ends up facing the person */
static void lift_it(void)
{
    pw.app.ctl.up_votes = FACE_VOTES_MAX;       /* it knows which way is up */
    board.in.face_z = 1;
    board.in.moved = true;
    board.in.lift = 1;
}

static void glass_tap(int x, int y)
{
    pc_finger(x, y, true);
    pc_run(80);
    pc_finger(x, y, false);
}

/* the screen came on properly: waited, drew, then lit */
static void check_woke(const char *how)
{
    CHECK(ps.power.state == POWER_AWAKE && board.on && !board.sleeping && board.light == POWER_BRIGHT,
          "%s: not awake (%s, light %d)", how, power_name(&ps.power), board.light);
    CHECK(board.flushes_at_lit > board.flushes_at_on, "%s: lit before the new picture was sent", how);
    CHECK(!board.bad_order, "%s: screen chip commands in the wrong order or too soon", how);
    CHECK(!pw.dozing, "%s: eyes still shut", how);
    CHECK(glass_matches(), "%s: glass differs from the picture", how);
}

static void test_power_on_lvgl(void)
{
    /* idle: dim at 20 s with eyes shut, asleep at about 30.5 s, then nothing is sent at all */
    power_up(31);
    pc_run(19500);
    CHECK(ps.power.state == POWER_AWAKE && board.light == POWER_BRIGHT, "dimmed early");
    pc_run(1200);
    CHECK(ps.power.state == POWER_DIMMED && board.light == POWER_DIM, "not dim (%s %d)", power_name(&ps.power), board.light);
    CHECK(pw.dozing && pw.pose.face == FACE_BLINK, "eyes not shut");
    int zs = 0;
    for (int i = 0; i < 400; i++) {
        pc_run(16);
        zs += pw.fun.nfx > 0;
    }
    CHECK(zs > 0, "no Zs while it dozes");
    CHECK(glass_matches(), "glass differs while dozing");
    pc_run(2000);
    CHECK(ps.power.state == POWER_DIMMED, "slept early");
    pc_run(8000);
    CHECK(ps.power.state == POWER_ASLEEP && board.sleeps == 1 && board.light == 0, "not asleep");
    const int sent = pc_flushes;
    pc_run(60000);
    CHECK(pc_flushes == sent, "%d pieces sent while asleep", pc_flushes - sent);
    CHECK(board.wakes == 0, "woke by itself");

    /* a tap on the sleeping Brick: wakes, and does not poke it */
    pc_finger(200, 260, true);
    pc_run(60);
    pc_finger(200, 260, false);
    pc_run(600);
    check_woke("tap");
    CHECK(fabsf(pw.b.vx) < .01f && fabsf(pw.b.x - HOME_X) < .01f, "the waking tap poked it (vx %.2f)", pw.b.vx);
    CHECK(pw.view == VIEW_HOME, "view %d", pw.view);
    pc_finger(200, 260, true);
    pc_run(60);
    pc_finger(200, 260, false);
    pc_run(40);
    CHECK(fabsf(pw.b.vx) > 1, "the next tap did not poke it");

    /* a swipe that wakes it opens nothing and changes nothing */
    to_sleep();
    for (int i = 0; i <= 25; i++) { pc_finger(233, 420 - i * 10, true); pc_run(17); }
    pc_finger(233, 170, false);
    pc_run(600);
    CHECK(ps.power.state == POWER_ASLEEP && board.light == 0, "a swipe over the dark glass lit it");
    glass_tap(233, 260);
    pc_run(600);
    check_woke("tap after a swipe");
    CHECK(pw.view == VIEW_HOME, "the swipe in the dark opened the ring");
    to_sleep();
    for (int i = 0; i <= 25; i++) { pc_finger(380 - i * 11, 100, true); pc_run(17); }
    pc_finger(105, 100, false);
    pc_run(600);
    CHECK(ps.power.state == POWER_ASLEEP, "a swipe sideways lit it");
    glass_tap(233, 260);
    pc_run(600);
    check_woke("tap after a swipe sideways");
    CHECK(pw.view == VIEW_HOME, "the swipe in the dark went somewhere");

    /* a finger that stays down on the Brick after waking does nothing until it lifts */
    to_sleep();
    pc_finger(233, 260, true);
    pc_run(1500);
    for (int i = 0; i < 30; i++) { pc_finger(233 + (i % 2) * 70, 260, true); pc_run(40); }
    CHECK(ps.power.state == POWER_ASLEEP, "a finger resting and sliding lit it");
    pc_finger(233, 260, false);
    pc_run(600);
    CHECK(ps.power.state == POWER_ASLEEP, "lifting a long-held finger lit it");

    /* BOOT: the press that wakes does not open the ring; the next one does */
    to_sleep();
    board.in.button = true;
    pc_run(400);
    board.in.button = false;
    pc_run(600);
    check_woke("BOOT");
    CHECK(pw.view == VIEW_HOME, "the waking press opened the ring");
    board.in.button = true;
    pc_run(100);
    board.in.button = false;
    pc_run(400);
    CHECK(pw.view == VIEW_APPS, "the next press did not open the ring");
    /* a very short press, shorter than the wake itself */
    to_sleep();
    CHECK(pw.view == VIEW_HOME, "did not go home to sleep from the ring");
    board.in.button = true;
    pc_run(60);
    board.in.button = false;
    pc_run(600);
    check_woke("short BOOT");
    CHECK(pw.view == VIEW_HOME, "the short waking press opened the ring");

    /* picking it up */
    to_sleep();
    board.in.moved = true;
    pc_run(600);
    CHECK(ps.power.state == POWER_ASLEEP, "movement alone lit it");
    lift_it();
    pc_run(600);
    check_woke("picked up");
    CHECK(board.on_at - board.out_at >= 130 && board.lit_at >= board.on_at, "waited %u ms",
          (unsigned)(board.on_at - board.out_at));

    /* a shake that wakes it does not make it dizzy */
    to_sleep();
    board.in.shaken = true;
    pc_run(600);
    CHECK(ps.power.state == POWER_ASLEEP, "a shake alone lit it");
    lift_it();
    board.in.shaken = true;
    pc_run(600);
    check_woke("shaken and lifted");
    CHECK(pw.dizzy == 0, "woke up dizzy");

    /* movement keeps it awake; the picture shifts now and then */
    const int place_before = ps.nudge;
    for (int i = 0; i < 700; i++) { board.in.moved = true; pc_run(100); }
    CHECK(ps.power.state == POWER_AWAKE && board.sleeps >= 1, "slept while being moved");
    CHECK(ps.nudge != place_before, "the picture never shifted");
    pc_run(200);
    CHECK(glass_matches(), "glass differs after a shift");

    /* a finger the chip never reports as lifted does not hold the screen on for ever */
    power_up(38);
    pc_finger(233, 260, true);
    pc_run(59000);
    CHECK(ps.power.state == POWER_AWAKE, "a resting finger let it dim early");
    pc_run(33000);
    CHECK(ps.power.state == POWER_ASLEEP, "a stuck finger kept it on (%s)", power_name(&ps.power));
    pc_finger(120, 120, true);      /* the chip still says "down", somewhere else: not a tap */
    pc_run(600);
    CHECK(ps.power.state == POWER_ASLEEP, "a sliding finger lit it");
    pc_finger(120, 120, false);
    pc_run(100);
    glass_tap(233, 260);
    pc_run(600);
    check_woke("tap after a stuck finger");
    CHECK(!pw.b.held && pw.view == VIEW_HOME, "it did something");

    /* wake while dimmed: no screen command, and the touch does nothing else */
    power_up(32);
    pc_run(23000);
    for (int i = 0; i <= 25; i++) { pc_finger(233, 420 - i * 10, true); pc_run(17); }
    pc_finger(233, 170, false);
    pc_run(300);
    CHECK(ps.power.state == POWER_AWAKE && board.light == POWER_BRIGHT && board.sleeps == 0 && !pw.dozing, "dim wake");
    CHECK(pw.view == VIEW_HOME, "a swipe on the dim screen opened the ring");

    /* wake while fading out */
    power_up(33);
    for (int i = 0; i < 40000 && ps.power.state != POWER_FADING; i += 5) pc_run(5);
    board.in.face_z = 1;        /* in a hand, the glass up */
    board.in.moved = true;
    pc_run(100);
    CHECK(ps.power.state == POWER_AWAKE && board.light == POWER_BRIGHT && board.sleeps == 0, "fade wake");

    /* a game left alone: the round ends by itself and the screen sleeps */
    power_up(34);
    board.in.button = true; pc_run(100); board.in.button = false; pc_run(600);
    pc_finger(65, 233, true); pc_run(80); pc_finger(65, 233, false); pc_run(600);
    pc_finger(233, 300, true); pc_run(60); pc_finger(233, 300, false); pc_run(100);
    CHECK(pw.view == VIEW_FLAPPY && pw.game.run, "setup game");
    pc_run(5000);
    CHECK(pw.game.dead && !pw.game.run, "abandoned round did not end");
    pc_run(27000);
    CHECK(ps.power.state == POWER_ASLEEP, "abandoned game kept it awake (%s)", power_name(&ps.power));

    /* a game being played stays awake */
    power_up(35);
    board.in.button = true; pc_run(100); board.in.button = false; pc_run(600);
    pc_finger(65, 233, true); pc_run(80); pc_finger(65, 233, false); pc_run(600);
    for (int i = 0; i < 100; i++) { pc_finger(233, 300, true); pc_run(60); pc_finger(233, 300, false); pc_run(390); }
    CHECK(ps.power.state == POWER_AWAKE && pw.view == VIEW_FLAPPY && board.sleeps == 0, "dimmed during play");

    /* a long stall takes one step, not the whole way to sleep */
    power_up(36);
    pc_jump(10 * 60 * 1000);
    pc_run(40);
    CHECK(ps.power.state == POWER_DIMMED && board.sleeps == 0, "stall went to %s", power_name(&ps.power));

    /* the millisecond clock wrapping round, 10 s into being idle */
    power_up(37);
    pc_jump(UINT32_MAX - 10000 - pc_clock());
    board.in.face_z = 1;        /* in a hand */
    board.in.moved = true;
    pc_run(100);
    board.in.moved = true;
    pc_run(100);
    CHECK(ps.power.state == POWER_AWAKE, "setup wrap (%s)", power_name(&ps.power));
    pc_run(19000);
    CHECK(pc_clock() < 20000 && ps.power.state == POWER_AWAKE, "wrap: dimmed early or clock did not wrap (%u %s)",
          (unsigned)pc_clock(), power_name(&ps.power));
    pc_run(1500);
    CHECK(ps.power.state == POWER_DIMMED, "wrap: did not dim on time (%s)", power_name(&ps.power));
    to_sleep();
    lift_it();
    pc_run(600);
    check_woke("after the wrap");

    CHECK(pc_odd_windows == 0, "%d windows with odd edges", pc_odd_windows);
    lv_timer_delete(ps.timer);
    lv_obj_delete(ps.touch);
    ps.timer = NULL;
}

#include "test_apps.inc"

static void press_power(uint32_t ms)
{
    board.in.power_button = true;
    pc_run(ms);
    board.in.power_button = false;
}

/* as the Brick asks while it may sleep: frames far apart, close again the moment something is on */
static void test_dark_pace(void)
{
    power_up(1);
    s_dark_wait = 200;
    to_sleep();
    pc_run(1000);
    uint32_t n = s_dark_calls;
    pc_run(2000);
    n = s_dark_calls - n;
    CHECK(n >= 9 && n <= 11, "%u frames in 2 s of dark", (unsigned)n);

    board.in.button = true;         /* held: followed closely */
    pc_run(250);
    n = s_dark_calls;
    board.in.button = false;
    board.in.power_button = false;
    CHECK(ps.power.state != POWER_ASLEEP, "a button did not wake it");

    power_up(2);
    to_sleep();
    pc_run(1000);
    /* a press that was caught for one frame only, as a level call catches a very short one */
    n = s_dark_calls;
    board.in.power_button = true;
    while (s_dark_calls == n) pc_run(1);
    pc_run(2);
    board.in.power_button = false;
    pc_run(800);
    check_woke("a press seen in one frame");

    power_up(3);
    to_sleep();
    pc_run(1000);
    glass_tap(233, 233);
    pc_run(900);
    check_woke("a tap between far frames");
    s_dark_wait = 0;
}

/* the key on its own: what counts as a press */
static void test_power_key(void)
{
    power_key_t k = { 0 };
    power_key(&k, 16, false);
    CHECK(power_key(&k, 16, true) == KEY_NOTHING, "acted on the way down");
    for (int i = 0; i < 60; i++) CHECK(power_key(&k, 16, true) == KEY_NOTHING, "acted while held");
    CHECK(power_key(&k, 16, false) == KEY_SHORT, "a press of just under 1 s did nothing");
    CHECK(power_key(&k, 16, false) == KEY_NOTHING, "one press counted twice");

    power_key(&k, 16, true);
    for (int i = 0; i < 70; i++) power_key(&k, 16, true);
    CHECK(power_key(&k, 16, false) == KEY_NOTHING, "a press over 1 s acted");

    /* held since start-up, however shortly */
    k = (power_key_t){ 0 };
    power_key(&k, 16, true);
    power_key(&k, 300, true);
    CHECK(power_key(&k, 16, false) == KEY_NOTHING, "the press that switched it on acted");
    power_key(&k, 16, true);
    CHECK(power_key(&k, 80, false) == KEY_SHORT, "the next press did nothing");

    /* stuck: said once, then deaf, even if it lets go */
    k = (power_key_t){ 0 };
    int stuck = 0, other = 0;
    for (int i = 0; i < 2000; i++) {
        const key_event_t e = power_key(&k, 16, true);
        stuck += e == KEY_STUCK;
        other += e == KEY_SHORT;
    }
    CHECK(stuck == 1 && !other, "stuck said %d times", stuck);
    power_key(&k, 16, false);
    power_key(&k, 16, true);
    CHECK(power_key(&k, 16, false) == KEY_NOTHING, "a stuck pin was listened to again");
}

/* ------------------------------------------------------------ hold to talk */

static void linked_brick(uint32_t seed_value)
{
    power_up(seed_value);
    pw.net.v.saved = true;
    pw.link.v.linked = true;
    board.in.face_z = 1;
}

static void boot(bool down, uint32_t ms)
{
    board.in.button = down;
    pc_run(ms);
}

/* a hold of this long, the microphones answering as the board's do */
static void say_something(uint32_t ms)
{
    boot(true, 500);
    board.in.talk.take = voice.last.take;
    board.in.talk.mic = TALKMIC_ON;
    board.in.talk.level = 200;
    boot(true, ms - 500);
    boot(false, 100);
}

/* the board took the recording as turn `id`, and the link says where it has got to */
static void turn_is(uint16_t id, int stage)
{
    board.in.talk.take = voice.last.take;
    board.in.talk.taken = TALKTAKE_SENT;
    board.in.talk.turn = id;
    voice.view.id = id;
    voice.view.stage = (uint8_t)stage;
    voice.view.rev++;
}

static void answer_with(const char *caption, bool sound)
{
    voice.view.stage = TALKV_ANSWER;
    voice.view.caption_shown = true;
    snprintf(voice.view.caption, sizeof voice.view.caption, "%s", caption);
    voice.view.sound_wanted = voice.view.sound_ready = sound;
    voice.view.rev++;
}

static void short_press(void)
{
    boot(true, 100);
    boot(false, 500);
}

/* some of the picture is not black */
static bool something_shown(int y0, int y1)
{
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < SCREEN_PX; x++)
            if (pfb[y * SCREEN_PX + x]) return true;
    return false;
}

/* what had not reached the board yet is not started once it has been called off */
static void test_talk_calls_off(void)
{
    static world_t w;
    talkask_t ask;
    world_init(&w, 0, 7);
    w.net.v.saved = w.link.v.linked = true;

    w.talk.stage = TALKUI_WAIT;
    w.talk.ask = TALKDO_SEND;
    world_talk_off(&w);
    world_take_talk(&w, &ask);
    CHECK(ask.bits == (TALKDO_DROP | TALKDO_STOP), "called off as it was sent: %d", ask.bits);

    w.talk.stage = TALKUI_ANSWER;
    w.talk.ask = TALKDO_PLAY;
    world_talk_off(&w);
    world_take_talk(&w, &ask);
    CHECK(ask.bits == (TALKDO_QUIET | TALKDO_DONE), "called off as it was to play: %d", ask.bits);

    w.talk.stage = TALKUI_OFF;
    w.talk.take = UINT16_MAX;
    talkui_hold(&w, 0);
    CHECK(w.talk.take == 1, "a hold numbered %d", w.talk.take);
    world_take_talk(&w, &ask);

    /* the answer is taken away, as when the link is ended from a phone: the voice stops with it */
    w.talk.stage = TALKUI_ANSWER;
    const talkin_t gone = { 0 };
    world_set_talk(&w, &gone);
    world_take_talk(&w, &ask);
    CHECK(w.talk.stage == TALKUI_OFF && (ask.bits & TALKDO_QUIET), "the voice went on: %d", ask.bits);

    /* and an answer never said to have played out is quieted as the screen gives up on it */
    static const talkview_t heard = { .id = 5, .stage = TALKV_ANSWER, .sound_ready = true };
    w.talk.stage = TALKUI_ANSWER;
    w.talk.turn = 5;
    w.talk.played_asked = true;
    w.talk.began = w.now - 101;
    const talkin_t still = { .view = &heard };
    world_set_talk(&w, &still);
    world_take_talk(&w, &ask);
    CHECK((ask.bits & (TALKDO_QUIET | TALKDO_DONE)) == (TALKDO_QUIET | TALKDO_DONE), "left playing: %d", ask.bits);
}

/* a caption far longer than a screen keeps to its width to the very end */
static void test_long_caption(void)
{
    static char wide[TALK_CAPTION_ROOM];
    memset(wide, 'W', sizeof wide - 1);
    linked_brick(73);
    say_something(1500);
    turn_is(3, TALKV_THINKING);
    pc_run(300);
    answer_with(wide, true);
    board.in.talk.progress = 1000;
    pc_run(600);
    int outside = 0, inside = 0;
    for (int y = 214; y < 330; y++)
        for (int x = 0; x < SCREEN_PX; x++) {
            if (!pfb[y * SCREEN_PX + x]) continue;
            if (x < 50 || x >= SCREEN_PX - 50) outside++;
            else inside++;
        }
    CHECK(pw.talk.stage == TALKUI_ANSWER && inside && !outside, "the last page: %d inside, %d outside", inside, outside);
}

static void test_talk_screens(void)
{
    /* no Wi-Fi saved: it says so at once, and the microphones stay off */
    power_up(61);
    boot(true, 200);
    CHECK(pw.talk.stage == TALKUI_OFF, "listened after 0.2 s");
    boot(true, 400);
    CHECK(pw.talk.stage == TALKUI_SAID && pw.talk.said == SAID_NO_WIFI && !voice.listen, "no Wi-Fi: %d %d", pw.talk.stage,
          pw.talk.said);
    boot(false, 200);
    CHECK(pw.view == VIEW_HOME, "letting go of the hold opened the ring");
    CHECK(something_shown(270, 310) && glass_matches(), "the notice is not on the glass");
    short_press();              /* a short press gets rid of the notice and does what it always does */
    CHECK(pw.talk.stage == TALKUI_OFF && pw.view == VIEW_APPS, "press on a notice: %d, view %d", pw.talk.stage, pw.view);

    power_up(61);
    pw.net.v.saved = true;
    boot(true, 600);
    boot(false, 100);
    CHECK(pw.talk.stage == TALKUI_SAID && pw.talk.said == SAID_NOT_LINKED && !voice.listen, "not linked: %d", pw.talk.said);
    pc_run(6000);
    CHECK(pw.talk.stage == TALKUI_OFF, "the notice stayed");

    /* too short to have said anything */
    linked_brick(62);
    boot(true, 500);
    CHECK(pw.talk.stage == TALKUI_LISTEN && voice.listen == 1 && voice.last.take == 1 && voice.last.open, "not listening");
    boot(false, 100);
    CHECK(voice.drop == 1 && !voice.send && pw.talk.said == SAID_HOLD, "a half-second hold was sent");

    /* say something, hear the answer, and be back */
    linked_brick(63);
    boot(true, 600);
    board.in.talk.take = voice.last.take;
    board.in.talk.mic = TALKMIC_ON;
    board.in.talk.level = 200;
    boot(true, 900);
    CHECK(pw.talk.bars[TALKUI_BARS - 1] == 200, "the bars do not move");
    CHECK(something_shown(320, 380) && glass_matches(), "Listening is not on the glass");
    boot(false, 100);
    CHECK(pw.talk.stage == TALKUI_WAIT && voice.send == 1 && !voice.drop && voice.last.open, "not sent");
    turn_is(7, TALKV_CONNECTING);
    pc_run(500);
    CHECK(pw.talk.stage == TALKUI_WAIT, "connecting left the screen");
    turn_is(7, TALKV_WORKING);
    pc_run(9000);
    CHECK(pw.talk.stage == TALKUI_WAIT && ps.power.state == POWER_AWAKE && glass_matches(), "stopped waiting");
    answer_with("Kuwait City is warm today, and clear all evening.", true);
    pc_run(200);
    CHECK(pw.talk.stage == TALKUI_ANSWER && voice.play == 1, "no answer: %d", pw.talk.stage);
    board.in.talk.progress = 400;
    board.in.talk.voice = 180;
    pc_run(40000);
    CHECK(pw.talk.stage == TALKUI_ANSWER && ps.power.state == POWER_AWAKE, "a long answer dimmed or ended");
    CHECK(something_shown(210, 250), "no caption");
    board.in.talk.played = 7;
    pc_run(300);
    CHECK(pw.talk.stage == TALKUI_OFF && voice.done == 1 && !voice.quiet && pw.view == VIEW_HOME, "after playing: %d",
          pw.talk.stage);
    CHECK(!voice.last.open && glass_matches(), "still open, or home not redrawn");

    /* without a sound the caption stays long enough to read; something made is said after it */
    linked_brick(64);
    say_something(1500);
    turn_is(3, TALKV_THINKING);
    pc_run(300);
    voice.view.made = TALK_MADE_PAGE;
    answer_with("Here is your page.", false);
    pc_run(3000);
    CHECK(pw.talk.stage == TALKUI_ANSWER && !voice.play, "gone before it could be read");
    pc_run(2000);
    CHECK(pw.talk.stage == TALKUI_SAID && pw.talk.said == SAID_PAGE && voice.done == 1, "no 'Page ready': %d %d",
          pw.talk.stage, pw.talk.said);
    pc_run(9000);
    CHECK(pw.talk.stage == TALKUI_OFF, "'Page ready' stayed");

    /* a tap stops an answer the moment the finger lands, and does not poke the Brick */
    linked_brick(65);
    say_something(1500);
    turn_is(3, TALKV_THINKING);
    pc_run(300);
    answer_with("A long story.", true);
    pc_run(300);
    pc_finger(233, 260, true);
    pc_run(60);
    CHECK(voice.quiet == 1 && voice.done == 1 && pw.talk.stage == TALKUI_OFF, "the touch did not stop it");
    pc_finger(233, 260, false);
    pc_run(300);
    CHECK(fabsf(pw.b.vx) < 1 && pw.view == VIEW_HOME, "the stopping tap went on to the Brick");

    /* a tap, or a short press, gives up a turn being waited for */
    linked_brick(66);
    say_something(1500);
    turn_is(3, TALKV_THINKING);
    pc_run(300);
    pc_finger(233, 260, true);
    pc_run(60);
    pc_finger(233, 260, false);
    pc_run(200);
    CHECK(voice.stop == 1 && pw.talk.stage == TALKUI_OFF && !voice.last.open, "tap while waiting");
    say_something(1500);
    board.in.talk.taken = TALKTAKE_WAIT;
    short_press();
    CHECK(voice.stop == 2 && pw.talk.stage == TALKUI_OFF && pw.view == VIEW_HOME, "press while waiting: view %d", pw.view);

    /* a new hold while it answers: it hushes and listens again */
    linked_brick(67);
    say_something(1500);
    turn_is(3, TALKV_THINKING);
    pc_run(300);
    answer_with("Once upon a time.", true);
    pc_run(300);
    boot(true, 600);
    CHECK(voice.quiet == 1 && voice.done == 1 && voice.listen == 2 && voice.last.take == 2 && pw.talk.stage == TALKUI_LISTEN,
          "hold over an answer: %d", pw.talk.stage);
    boot(false, 100);

    /* what can go wrong says one line */
    static const struct { int reason, said; } WRONG[] = {
        { TALK_LIMIT, SAID_LIMIT }, { TALK_NO_HEARING, SAID_NOT_HEARD }, { TALK_OFFLINE, SAID_OFFLINE },
        { TALK_TOO_LONG, SAID_TOO_LONG }, { TALK_TIMEOUT, SAID_NO_ANSWER },
    };
    for (int i = 0; i < 5; i++) {
        linked_brick(68);
        say_something(1500);
        turn_is(4, TALKV_THINKING);
        pc_run(300);
        voice.view.reason = (uint8_t)WRONG[i].reason;
        turn_is(4, TALKV_FAILED);
        pc_run(300);
        CHECK(pw.talk.stage == TALKUI_SAID && pw.talk.said == WRONG[i].said && voice.done == 1, "reason %d: %d %d",
              WRONG[i].reason, pw.talk.stage, pw.talk.said);
    }
    linked_brick(69);
    say_something(1500);
    board.in.talk.take = voice.last.take;
    board.in.talk.taken = TALKTAKE_NOTHING;
    pc_run(200);
    CHECK(pw.talk.said == SAID_NOT_HEARD, "nothing recorded: %d", pw.talk.said);
    linked_brick(69);
    say_something(1500);
    pc_run(11000);
    CHECK(pw.talk.stage == TALKUI_SAID && pw.talk.said == SAID_FAILED, "a board that never answers: %d", pw.talk.stage);
    linked_brick(69);
    boot(true, 600);
    board.in.talk.take = voice.last.take;
    board.in.talk.mic = TALKMIC_FAILED;
    boot(true, 200);
    CHECK(pw.talk.said == SAID_MIC && voice.drop == 1, "microphone failed: %d", pw.talk.said);
    boot(false, 200);
    CHECK(!voice.send, "sent after the microphone failed");

    /* as long as it gets, then it goes by itself */
    linked_brick(70);
    boot(true, 500);                /* (a short one first, so that take is not 1) */
    boot(false, 100);
    pc_run(3000);
    boot(true, 500);
    board.in.talk.take = voice.last.take;
    board.in.talk.mic = TALKMIC_ON;
    boot(true, (uint32_t)(TALKUI_MOST_S * 1000) - 1000);
    CHECK(pw.talk.stage == TALKUI_LISTEN && ps.power.state == POWER_AWAKE, "stopped early, or dimmed");
    boot(true, 1500);
    CHECK(pw.talk.stage == TALKUI_WAIT && voice.send == 1, "did not send at the limit: %d", pw.talk.stage);
    boot(false, 500);
    CHECK(voice.send == 1 && voice.listen == 2 && pw.view == VIEW_HOME, "letting go after the limit did something");

    /* in an app the hold talks and the app waits; a short press still belongs to the ring */
    linked_brick(71);
    short_press();
    world_go(&pw, VIEW_CALC, SCREEN_C, SCREEN_C);
    pc_run(600);
    say_something(1500);
    CHECK(pw.view == VIEW_CALC && pw.talk.stage == TALKUI_WAIT, "the hold left the app: view %d", pw.view);
    turn_is(5, TALKV_THINKING);
    pc_run(300);
    answer_with("Done.", false);
    pc_run(6000);
    CHECK(pw.talk.stage == TALKUI_OFF && pw.view == VIEW_CALC && glass_matches(), "not back in the app: view %d", pw.view);

    /* asleep: the press that wakes it is already the hold */
    linked_brick(72);
    to_sleep();
    boot(true, 700);
    CHECK(ps.power.state == POWER_AWAKE && pw.talk.stage == TALKUI_LISTEN && voice.listen == 1, "asleep hold: %d %d",
          ps.power.state, pw.talk.stage);
    boot(true, 500);
    boot(false, 100);
    CHECK(voice.send == 1 && pw.view == VIEW_HOME, "asleep hold not sent");

    /* the screen may sleep while it works: the turn stays open, and the answer lights it */
    turn_is(1, TALKV_WORKING);
    pc_run(32000);
    CHECK(ps.power.state == POWER_ASLEEP && pw.talk.stage == TALKUI_WAIT && voice.last.open && !voice.stop,
          "asleep while working: %s, stage %d, open %d", power_name(&ps.power), pw.talk.stage, voice.last.open);
    answer_with("Finished.", true);
    pc_run(1500);
    CHECK(ps.power.state == POWER_AWAKE && board.light == POWER_BRIGHT && pw.talk.stage == TALKUI_ANSWER && voice.play == 1,
          "the answer did not light it: %s, stage %d", power_name(&ps.power), pw.talk.stage);
    CHECK(!board.bad_order && glass_matches(), "woke wrongly");
    board.in.talk.played = 1;
    pc_run(300);

    /* the power button means off: the turn too */
    linked_brick(73);
    say_something(1500);
    turn_is(3, TALKV_WORKING);
    pc_run(300);
    board.in.power_button = true;
    pc_run(100);
    board.in.power_button = false;
    pc_run(1500);
    CHECK(voice.stop == 1 && pw.talk.stage == TALKUI_OFF && !voice.last.open && ps.power.state == POWER_ASLEEP,
          "power off while working: %d %s", pw.talk.stage, power_name(&ps.power));
    linked_brick(73);
    boot(true, 600);
    board.in.power_button = true;
    pc_run(100);
    board.in.power_button = false;
    pc_run(1500);
    CHECK(voice.drop == 1 && !voice.send && ps.power.state == POWER_ASLEEP, "power off while listening: %d %d %s, stage %d",
          voice.drop, voice.send, power_name(&ps.power), pw.talk.stage);
    boot(false, 600);
    CHECK(ps.power.state == POWER_ASLEEP && !voice.send && voice.listen == 1, "letting go of BOOT: %d %d %s", voice.send,
          voice.listen, power_name(&ps.power));
}

static void test_power_button(void)
{
    /* awake: a short press puts it to sleep, on release, by the same fade as turning it over */
    power_up(51);
    board.in.power_button = true;
    pc_run(300);
    CHECK(ps.power.state == POWER_AWAKE, "acted before release");
    board.in.power_button = false;
    pc_run(100);
    CHECK(ps.power.state == POWER_FADING, "did not start going to sleep (%s)", power_name(&ps.power));
    /* the hand is still on it: movement for 2 s does not count */
    for (int i = 0; i < 18; i++) { board.in.moved = true; board.in.shaken = true; pc_run(100); }
    CHECK(ps.power.state == POWER_ASLEEP && board.light == 0 && board.sleeps == 1, "movement woke it at once (%s)",
          power_name(&ps.power));
    pc_run(400);
    board.in.moved = true;
    pc_run(600);
    CHECK(ps.power.state == POWER_ASLEEP && board.wakes == 0, "moving woke what the button put off");
    press_power(100);
    pc_run(600);
    check_woke("button, after moving it");

    /* asleep: a short press wakes it and does nothing else */
    world_go(&pw, VIEW_CALC, SCREEN_C, SCREEN_C);
    pc_run(500);
    press_power(100);
    pc_run(1500);
    CHECK(ps.power.state == POWER_ASLEEP, "no sleep from an app");
    press_power(100);
    pc_run(600);
    check_woke("power button");
    CHECK(pw.view == VIEW_CALC, "waking changed where it was (view %d)", pw.view);
    /* and straight after, inside the 2 s, it works again both ways */
    press_power(100);
    pc_run(800);
    CHECK(ps.power.state == POWER_ASLEEP, "second sleep");
    press_power(100);
    pc_run(600);
    check_woke("power button again");

    /* pressed while asleep, and moved awake before it is let go: it stays awake */
    press_power(100);
    pc_run(3000);
    CHECK(ps.power.state == POWER_ASLEEP, "no sleep before the held press");
    board.in.power_button = true;
    pc_run(100);
    board.in.moved = true;
    pc_run(300);
    board.in.power_button = false;
    pc_run(600);
    check_woke("moved while the button was still down");

    /* woken by something else first (put off by the button, movement does not), the power button
       pressed while the panel is still starting */
    press_power(100);
    pc_run(3000);
    CHECK(ps.power.state == POWER_ASLEEP, "no sleep before the second held press");
    board.in.button = true;
    pc_run(20);
    CHECK(ps.power.state == POWER_WAKING, "not on its way up: %d", (int)ps.power.state);
    board.in.button = false;
    press_power(300);
    pc_run(600);
    check_woke("pressed while already on the way up");

    /* BOOT and a new touch wake it inside the quiet 2 s */
    press_power(100);
    pc_run(800);
    board.in.button = true;
    pc_run(100);
    board.in.button = false;
    pc_run(500);
    check_woke("BOOT just after");
    press_power(100);
    pc_run(800);
    glass_tap(233, 260);
    pc_run(500);
    CHECK(ps.power.state == POWER_ASLEEP, "a tap lit what the button put off");
    press_power(100);
    pc_run(600);
    check_woke("button after a tap");

    /* a finger already resting on the glass does not wake it, lifting and touching again does */
    power_up(52);
    pc_finger(233, 260, true);
    pc_run(200);
    press_power(100);
    pc_run(300);
    pc_finger(250, 280, true);      /* and a slipping thumb is still the same finger */
    pc_run(1500);
    CHECK(ps.power.state == POWER_ASLEEP, "the resting finger woke it (%s)", power_name(&ps.power));
    pc_finger(250, 280, false);
    pc_run(100);
    glass_tap(233, 260);
    pc_run(600);
    CHECK(ps.power.state == POWER_ASLEEP, "touching again lit what the button put off");
    press_power(100);
    pc_run(600);
    check_woke("button, with the finger gone");

    /* dim: a short press sleeps; during the fade a second press wakes */
    power_up(53);
    pc_run(23000);
    CHECK(ps.power.state == POWER_DIMMED, "setup dim");
    press_power(100);
    pc_run(100);
    CHECK(ps.power.state == POWER_FADING, "dim press: %s", power_name(&ps.power));
    press_power(60);
    pc_run(100);
    CHECK(ps.power.state == POWER_AWAKE && board.sleeps == 0 && board.light == POWER_BRIGHT, "press during fade: %s",
          power_name(&ps.power));

    /* busy (a spinner going) does not stop it, and it stays awake by itself while spinning */
    power_up(54);
    world_go(&pw, VIEW_SPINNER, SCREEN_C, SCREEN_C);
    pc_run(400);
    pw.app.spin.v = 20;
    pc_run(32000);
    CHECK(ps.power.state == POWER_AWAKE && world_busy(&pw), "dimmed while spinning (%s)", power_name(&ps.power));
    press_power(100);
    pc_run(1200);
    CHECK(ps.power.state == POWER_ASLEEP, "a spinner kept it on (%s)", power_name(&ps.power));

    /* the timer wakes it, inside the quiet 2 s too */
    power_up(55);
    pw.app.focus.left = pw.app.focus.total = 60;
    pw.app.focus.run = true;
    pw.app.focus.end_at = pc_clock() / 1000.0 + 2;
    world_go(&pw, VIEW_FOCUS, SCREEN_C, SCREEN_C);
    pc_run(1000);
    press_power(100);
    pc_run(2000);
    CHECK(ps.power.state == POWER_AWAKE, "the timer did not wake it (%s)", power_name(&ps.power));

    /* a press over 1 s does nothing, awake or asleep */
    power_up(56);
    press_power(3000);
    pc_run(600);
    CHECK(ps.power.state == POWER_AWAKE && board.sleeps == 0, "a long press put it to sleep");
    pc_run(32000);
    CHECK(ps.power.state == POWER_ASLEEP, "setup asleep");
    press_power(3000);
    pc_run(600);
    CHECK(ps.power.state == POWER_ASLEEP, "a long press woke it");

    /* still held from switching it on */
    board.in.power_button = true;
    power_up(57);       /* clears board, so set it again at once */
    board.in.power_button = false;
    memset(&said, 0, sizeof said);

    /* reads pressed all the time: it sleeps and wakes as if there were no button, one line in the log */
    board.in.power_button = true;
    pc_run(32000);
    CHECK(ps.power.state == POWER_ASLEEP, "a stuck pin kept it awake (%s)", power_name(&ps.power));
    CHECK(said.stuck == 1, "stuck line written %d times", said.stuck);
    lift_it();
    pc_run(600);
    check_woke("lifted, with a stuck pin");
    board.in.power_button = false;
    pc_run(200);
    press_power(100);
    pc_run(800);
    CHECK(ps.power.state == POWER_AWAKE, "a stuck pin was listened to again");
}

/* ten minutes in a bag or a hand: shaken, walked with, turned on its face and back */
static void carried_about(void)
{
    const int wakes = board.wakes;
    for (int i = 0; i < 600; i++) {
        board.in.moved = true;
        board.in.shaken = i % 3 == 0;
        board.in.in_hand = i % 40 < 20;
        board.in.face_z = i % 50 >= 45 ? -1.0f : 1.0f;      /* five seconds on its face, now and then */
        pc_run(1000);
        if (ps.power.state != POWER_ASLEEP) break;
    }
    board.in.moved = board.in.shaken = board.in.in_hand = false;
    board.in.face_z = 1;
    pc_run(3000);
    CHECK(ps.power.state == POWER_ASLEEP && board.wakes == wakes && board.light == 0, "lit by being carried (%s)",
          power_name(&ps.power));
}

static void put_off(uint32_t seed_value)
{
    power_up(seed_value);
    board.in.face_z = 1;
    board.in.has_battery = true;
    board.in.battery = 80;
    board.in.charge = 0;
    pw.app.ctl.up_votes = FACE_VOTES_MAX;       /* it knows which way is up */
    pc_run(200);
    press_power(100);       /* the first press since it was switched on */
    pc_run(1500);
    CHECK(ps.power.state == POWER_ASLEEP, "not put off (%s)", power_name(&ps.power));
}

/* put off by the power button, it stays off until it is asked for */
static void test_put_off(void)
{
    put_off(61);
    carried_about();
    press_power(100);
    pc_run(600);
    check_woke("power button after ten minutes");

    put_off(62);
    carried_about();
    board.in.button = true;
    pc_run(100);
    board.in.button = false;
    pc_run(600);
    check_woke("BOOT after ten minutes");

    /* no tap and no lift while put off; once a button has lit it, it is as ever again */
    put_off(63);
    carried_about();
    glass_tap(233, 260);
    pc_run(600);
    lift_it();
    pc_run(600);
    CHECK(ps.power.state == POWER_ASLEEP && board.wakes == 0, "a tap or a lift lit what the button put off");
    press_power(100);
    pc_run(600);
    check_woke("button");
    pc_run(33000);
    CHECK(ps.power.state == POWER_ASLEEP, "no sleep after the button (%s)", power_name(&ps.power));
    glass_tap(233, 260);
    pc_run(600);
    check_woke("tap, asleep by itself after being put off before");

    put_off(64);
    pw.app.focus.left = pw.app.focus.total = 700;
    pw.app.focus.run = true;
    pw.app.focus.end_at = pc_clock() / 1000.0 + 615;
    carried_about();
    pc_run(15000);
    check_woke("the timer's end");

    put_off(65);
    carried_about();
    board.in.charge = CHARGE_CABLE;
    pc_run(600);
    check_woke("the cable, long after");

    /* on its face the cable does not light it, as before */
    put_off(66);
    board.in.face_z = -1;
    pc_run(3000);
    board.in.charge = CHARGE_CABLE;
    pc_run(1000);
    CHECK(ps.power.state == POWER_ASLEEP, "the cable lit it on its face");
    board.in.face_z = 1;
    pc_run(3000);
    CHECK(ps.power.state == POWER_ASLEEP, "turned back up, it lit though put off");

    /* asleep by itself: a tap or a lift wakes it, movement alone does not */
    power_up(67);
    board.in.face_z = 1;
    pw.app.ctl.up_votes = FACE_VOTES_MAX;
    pc_run(33000);
    CHECK(ps.power.state == POWER_ASLEEP, "setup asleep");
    board.in.moved = board.in.shaken = true;
    pc_run(600);
    CHECK(ps.power.state == POWER_ASLEEP, "movement alone lit it");
    glass_tap(200, 200);
    pc_run(600);
    check_woke("tap, asleep by itself");
    to_sleep();
    lift_it();
    pc_run(600);
    check_woke("lifted");
    board.in.face_z = -1;
    pc_run(3000);
    CHECK(ps.power.state == POWER_ASLEEP, "not asleep on its face");
    board.in.face_z = 1;
    pc_run(1000);
    CHECK(ps.power.state == POWER_ASLEEP, "turned back, it lit without being looked at");
    lift_it();
    pc_run(600);
    check_woke("turned back and lifted");

    /* two fingers, or a finger that moved, are not a tap */
    to_sleep();
    pc_finger(200, 200, true);
    board.in.several = true;
    pc_run(80);
    board.in.several = false;
    pc_finger(200, 200, false);
    pc_run(600);
    CHECK(ps.power.state == POWER_ASLEEP, "a palm lit it");
    pc_finger(200, 200, true);
    pc_run(80);
    pc_finger(220, 200, true);
    pc_run(80);
    pc_finger(220, 200, false);
    pc_run(600);
    CHECK(ps.power.state == POWER_ASLEEP, "a finger that moved 20 px lit it");
    glass_tap(200, 200);
    pc_run(600);
    check_woke("an ordinary tap after those");

    /* lifted twice for nothing: lifting stops lighting it until a tap or a button does */
    power_up(69);
    memset(&said, 0, sizeof said);
    for (int i = 0; i < 2; i++) {
        to_sleep();
        lift_it();
        pc_run(600);
        check_woke("lift");
    }
    to_sleep();
    CHECK(said.woke == 2 && !strcmp(said.wake, "woke by lift: not touched"), "%d lines, %s", said.woke, said.wake);
    lift_it();
    pc_run(600);
    CHECK(ps.power.state == POWER_ASLEEP, "a third idle lift lit it");
    glass_tap(200, 200);
    pc_run(600);
    check_woke("tap after two idle lifts");
    to_sleep();
    CHECK(!strcmp(said.wake, "woke by tap: not touched"), "%s", said.wake);
    lift_it();
    pc_run(600);
    check_woke("lift again after a tap");
    /* used after the wake, a lift does not count against lifting */
    glass_tap(200, 200);
    pc_run(200);
    to_sleep();
    CHECK(!strcmp(said.wake, "woke by lift: then used"), "%s", said.wake);
    CHECK(ps.idle_lifts == 0, "%d idle lifts", ps.idle_lifts);

    /* carried about while lit: after 30 s without a finger, steps do not keep it on */
    power_up(70);
    pw.app.ctl.up_votes = FACE_VOTES_MAX;
    glass_tap(30, 233);
    board.in.face_z = 1;
    for (int i = 0; i < 700; i++) {
        board.in.moved = true;
        board.in.jolted = true;
        pc_run(100);
    }
    CHECK(ps.power.state == POWER_ASLEEP, "steps kept it lit for over a minute (%s)", power_name(&ps.power));
    board.in.jolted = false;
    /* and on its side in a pocket, being moved does not either */
    power_up(71);
    pw.app.ctl.up_votes = FACE_VOTES_MAX;
    board.in.face_z = 0;
    for (int i = 0; i < 700; i++) {
        board.in.moved = true;
        pc_run(100);
    }
    CHECK(ps.power.state == POWER_ASLEEP, "moved upright, it stayed lit (%s)", power_name(&ps.power));

    /* a wake the screen refuses is tried again, and does not leave it stuck off */
    put_off(68);
    carried_about();
    board.refuse_out = 2;
    board.refuse_on = 2;
    press_power(100);
    pc_run(2000);
    check_woke("a refused wake");
    to_sleep();
    lift_it();
    pc_run(600);
    check_woke("lifted, after a refused wake");
}

static void tap_to_wake(void)
{
    glass_tap(233, 260);
    pc_run(600);
    check_woke("tap");
}

#include "test_wake.inc"

/* At night it falls asleep while the screen is still bright; whoever lights the screen wakes it. */
static void night_asleep(uint32_t seed_value, int sky)
{
    power_up(seed_value);
    pw.app.ctl.up_votes = FACE_VOTES_MAX;
    board.in.face_z = 1;
    sky_of(&pw, sky);
}

/* left alone from a wake: awake at first, asleep well before the dimming, and so through the dark */
static void dozes_off(const char *after)
{
    CHECK(!pw.living.asleep, "%s: still asleep", after);
    pc_run(8000);
    CHECK(!pw.living.asleep, "%s: asleep within 8 s", after);
    pc_run(6000);
    CHECK(pw.living.asleep && ps.power.state == POWER_AWAKE && board.light == POWER_BRIGHT,
          "%s: not asleep in full light after 14 s (%s)", after, power_name(&ps.power));
    to_sleep();
    CHECK(pw.living.asleep, "%s: woke in the dark", after);
}

static void test_night_on_screen(void)
{
    night_asleep(73, 1);
    /* when it fell asleep, and when the light went down */
    uint32_t slept = 0, dimmed = 0;
    for (uint32_t t = 0; t < 40000 && !dimmed; t += 100) {
        pc_run(100);
        if (!slept && pw.living.asleep) slept = t;
        if (ps.power.state == POWER_DIMMED) dimmed = t;
    }
    CHECK(slept >= 10000 && slept <= 13000 && dimmed - slept >= 5000, "asleep at %u ms, dimmed at %u",
          (unsigned)slept, (unsigned)dimmed);
    printf("  at night, left alone: asleep at %.1f s, dimmed at %.1f s\n", slept / 1000.0, dimmed / 1000.0);
    to_sleep();

    glass_tap(233, 260);
    pc_run(600);
    check_woke("tap");
    dozes_off("tap");
    board.in.button = true;
    pc_run(100);
    board.in.button = false;
    pc_run(600);
    check_woke("BOOT");
    dozes_off("BOOT");
    press_power(100);
    pc_run(600);
    check_woke("power button");
    dozes_off("power button");
    lift_it();
    pc_run(600);
    check_woke("lift");
    dozes_off("lift");

    /* put off by the button while asleep, and on again */
    glass_tap(233, 260);
    pc_run(14000);
    CHECK(pw.living.asleep && ps.power.state == POWER_AWAKE, "setup put off (%s)", power_name(&ps.power));
    press_power(100);
    pc_run(1500);
    CHECK(pw.living.asleep, "asleep while off");
    press_power(100);
    pc_run(600);
    check_woke("put off, then the button");
    CHECK(!pw.living.asleep, "the button did not wake the Brick");

    /* a touch on the dimmed screen */
    pc_run(23000);
    CHECK(pw.living.asleep && ps.power.state == POWER_DIMMED, "setup dim (%s)", power_name(&ps.power));
    glass_tap(233, 260);
    pc_run(300);
    CHECK(!pw.living.asleep && ps.power.state == POWER_AWAKE, "a tap on the dimmed screen did not wake it");

    /* the cable and the timer light the screen and let it sleep on */
    night_asleep(74, 1);
    board.in.has_battery = true;
    board.in.battery = 80;
    board.in.charge = 0;
    to_sleep();
    board.in.charge = CHARGE_CABLE;
    pc_run(600);
    CHECK(ps.power.state == POWER_AWAKE && pw.living.asleep, "the cable: %s, asleep %d", power_name(&ps.power),
          pw.living.asleep);
    night_asleep(75, 1);
    pw.app.focus.left = pw.app.focus.total = 60;
    pw.app.focus.run = true;
    pw.app.focus.end_at = pc_clock() / 1000.0 + 60;
    pc_run(45000);
    CHECK(ps.power.state == POWER_ASLEEP, "setup timer (%s)", power_name(&ps.power));
    pc_run(16000);
    CHECK(ps.power.state == POWER_AWAKE, "the timer did not light it");

    /* by day, never */
    night_asleep(76, 2);
    for (int i = 0; i < 60; i++) {
        pc_run(1000);
        CHECK(!pw.living.asleep, "asleep by day after %d s", i + 1);
    }
}

/* one line in the log each time the ring opens */
static void test_menu_log(void)
{
    power_up(58);
    memset(&said, 0, sizeof said);
    for (int i = 1; i <= 3; i++) {
        board.in.button = true; pc_run(100); board.in.button = false; pc_run(900);
        CHECK(pw.view == VIEW_APPS && said.menus == i, "opening %d: view %d, %d lines", i, pw.view, said.menus);
        board.in.button = true; pc_run(100); board.in.button = false; pc_run(900);
        CHECK(pw.view == VIEW_HOME && said.menus == i, "going home wrote a line");
    }
    unsigned n = 0, ms = 0;
    CHECK(sscanf(said.last, "menu opened in %u frames, worst %u ms", &n, &ms) == 2 && n > 20 && n < 45 && ms >= 16,
          "%s", said.last);
}

/* one line about speed for each visit to a screen, written on leaving it */
static void test_visit_log(void)
{
    power_up(59);
    memset(&said, 0, sizeof said);
    world_shake(&pw);           /* a still home draws nothing, and a visit like that gets no line */
    pc_run(900);
    world_go(&pw, VIEW_MUSIC, SCREEN_C, SCREEN_C);
    music_play(0);
    pc_run(700);
    board.saves = 2;
    board.save_ms = 31;
    pc_run(400);
    board.saves = 1;
    board.save_ms = 4;
    pc_run(400);
    CHECK(said.visits >= 1 && !strncmp(said.visit, "left home: ", 11), "leaving home: %d lines, %s", said.visits, said.visit);
    said.visits = 0;
    world_go(&pw, VIEW_SPINNER, SCREEN_C, SCREEN_C);
    pc_run(100);
    char name[32] = "";
    unsigned fps = 0, worst = 0, at = 0, a = 0, b = 0, c = 0, d = 0, frames = 0;
    const int got = sscanf(said.visit, "left %31[^:]: %u fps while moving, worst frame %u ms (frame %u), draw %u.%u ms, send %u.%u ms, %u frames",
                           name, &fps, &worst, &at, &a, &b, &c, &d, &frames);
    CHECK(said.visits == 1 && got == 9 && !strcmp(name, "Music") && fps >= 30 && fps <= 70 && worst >= 16
          && frames >= 10 && at >= 1 && at <= frames, "%d lines: %s", said.visits, said.visit);
    printf("  %s\n", said.visit);
    /* the worst frame's parts, which together are no more than it, and the writes while it was up */
    unsigned part[5][2] = {0}, saves = 99, longest = 99;
    const char *tail = strstr(said.visit, "; worst: ");
    const int more = tail ? sscanf(tail, "; worst: list %u.%u, paint %u.%u, turn %u.%u, waits %u.%u, elsewhere %u.%u; %u saves, longest %u ms",
                                   &part[0][0], &part[0][1], &part[1][0], &part[1][1], &part[2][0], &part[2][1],
                                   &part[3][0], &part[3][1], &part[4][0], &part[4][1], &saves, &longest) : 0;
    unsigned sum = 0;
    for (int i = 0; i < 5; i++) sum += part[i][0] * 10 + part[i][1];
    CHECK(more == 12 && sum + 2 >= worst * 10 && sum <= worst * 10 + 10 && saves == 3 && longest == 31, "parts %u of %u ms, %u saves: %s", sum,
          worst, saves, said.visit);
    music_pause();
    /* a screen that stood still says nothing */
    said.visits = 0;
    world_go(&pw, VIEW_BUBBLES, SCREEN_C, SCREEN_C);
    pc_run(1500);
    world_go(&pw, VIEW_HOME, SCREEN_C, SCREEN_C);
    pc_run(100);
    CHECK(said.visits <= 1, "%d lines for a still screen", said.visits);
}

/* the apps through the board's own screen loop */
static void test_apps_on_lvgl(void)
{
    /* every app on the pretend glass: what is sent is the picture */
    power_up(41);
    static uint8_t ink[INK_PX * INK_PX];
    memset(ink, 0, sizeof ink);
    world_set_ink(&pw, ink);
    for (int v = VIEW_APPS; v < VIEW_COUNT; v++) {
        world_go(&pw, (view_t)v, SCREEN_C, SCREEN_C);
        pc_run(900);
        CHECK(glass_matches(), "glass differs in view %d", v);
    }
    world_go(&pw, VIEW_DRAW, SCREEN_C, SCREEN_C);
    pc_run(400);
    CHECK(!ink[290 * INK_PX + 360], "the stroke's end was inked before it was drawn");
    pc_finger(100, 250, true);  pc_run(40);
    pc_finger(360, 290, true);  pc_run(40);
    pc_finger(360, 290, false); pc_run(100);
    CHECK(glass_matches() && ink[290 * INK_PX + 360] == pw.app.draw.color, "a stroke did not reach the glass");

    /* the timer ends while the screen sleeps: it lights up on the timer */
    power_up(42);
    pw.app.focus.left = pw.app.focus.total = 60;
    pw.app.focus.run = true;
    pw.app.focus.end_at = pc_clock() / 1000.0 + 60;
    world_go(&pw, VIEW_FOCUS, SCREEN_C, SCREEN_C);
    pc_run(45000);
    CHECK(ps.power.state == POWER_ASLEEP && pw.app.focus.run, "asleep with the timer running");
    pc_run(17000);
    CHECK(!pw.app.focus.run && pw.view == VIEW_FOCUS, "the timer did not wake it (view %d)", pw.view);
    check_woke("timer");

    /* turned on its face: sleeps at once; a knock does not wake it; turned back: wakes */
    power_up(43);
    board.in.face_z = 1;
    for (int i = 0; i < 2; i++) {
        pc_finger(30, 233, true); pc_run(60); pc_finger(30, 233, false); pc_run(100);
        CHECK(pw.app.ctl.up_votes == i + 1, "touch %d: %d votes", i, pw.app.ctl.up_votes);
    }
    /* one touch from underneath does not turn it round */
    board.in.face_z = -1;
    pc_finger(30, 233, true); pc_run(60); pc_finger(30, 233, false); pc_run(100);
    board.in.face_z = 1;
    pc_finger(30, 233, true); pc_run(60); pc_finger(30, 233, false); pc_run(100);
    board.in.face_z = -1;
    pc_run(2000);
    CHECK(ps.power.state == POWER_ASLEEP && board.light == 0, "face down: %s", power_name(&ps.power));
    board.in.moved = true;
    pc_run(500);
    CHECK(ps.power.state == POWER_ASLEEP, "a knock on the table woke it");
    board.in.face_z = 1;
    pc_run(800);
    CHECK(ps.power.state == POWER_ASLEEP, "turning it back alone woke it");
    lift_it();
    pc_run(600);
    check_woke("turned back and looked at");

    /* a screen chip that fails a wake command is asked again, and the light stays off until it answers */
    power_up(46);
    pc_run(31000);
    CHECK(ps.power.state == POWER_ASLEEP, "not asleep (%s)", power_name(&ps.power));
    board.refuse_out = 2;
    board.refuse_on = 3;
    lift_it();
    pc_run(1500);
    CHECK(!board.refuse_out && !board.refuse_on, "gave up: %d and %d refusals left", board.refuse_out, board.refuse_on);
    check_woke("after refusals");

    /* the timer ends in the very frame the Brick is turned on its face: the screen stays lit for it */
    power_up(47);
    pw.app.ctl.up_votes = FACE_VOTES_NEEDED;
    pw.app.focus.left = pw.app.focus.total = 60;
    pw.app.focus.run = true;
    pw.app.focus.end_at = 0;
    ps.power.down_ms = FACE_DOWN_AFTER_MS - 1;
    board.in.face_z = -1;
    pc_run(200);
    CHECK(!pw.app.focus.run && ps.power.face_down && ps.power.state == POWER_AWAKE, "the alarm was lost (%s)",
          power_name(&ps.power));

    /* turned over just after the screen went to sleep, with the timer's wake still on its way:
       it rings only once, so the screen still lights */
    power_up(48);
    pw.app.ctl.up_votes = FACE_VOTES_NEEDED;
    board.in.face_z = 1;
    pc_run(29000);
    for (int i = 0; i < 400 && ps.power.state != POWER_ASLEEP; i++) pc_run(10);
    CHECK(ps.power.state == POWER_ASLEEP && ps.power.t_ms < POWER_PANEL_WAIT_MS / 2, "not just asleep: %s, %u ms",
          power_name(&ps.power), (unsigned)ps.power.t_ms);
    pw.app.focus.left = pw.app.focus.total = 60;
    pw.app.focus.run = true;
    pw.app.focus.end_at = 0;
    ps.power.down_ms = FACE_DOWN_AFTER_MS - 70;
    board.in.face_z = -1;
    pc_run(600);
    CHECK(!pw.app.focus.run && ps.power.face_down && ps.power.state == POWER_AWAKE, "turned over, the alarm was lost (%s)",
          power_name(&ps.power));
    CHECK(!ps.alarm_due, "the alarm is still due after the wake");
    check_woke("a timer, then face down");

    /* the button switches the screen off in the very frame the timer ends: it stays off */
    power_up(49);
    pc_run(300);
    board.in.power_button = true;
    pc_run(200);
    pw.app.focus.left = pw.app.focus.total = 60;
    pw.app.focus.run = true;
    pw.app.focus.end_at = 0;
    board.in.power_button = false;
    pc_run(3000);
    CHECK(!pw.app.focus.run && ps.power.state == POWER_ASLEEP && !ps.alarm_due, "it lit up again by itself (%s)",
          power_name(&ps.power));

    /* the chosen light, and the battery */
    power_up(44);
    pw.app.ctl.bright = 40;
    board.in.battery = 57;
    board.in.has_battery = true;
    pc_run(200);
    CHECK(board.light == 40 && pw.app.ctl.battery == 57, "light %d battery %d", board.light, pw.app.ctl.battery);

    /* Balance in a hand holds the screen on; put down, it sleeps like anything else */
    power_up(45);
    world_go(&pw, VIEW_BALANCE, SCREEN_C, SCREEN_C);
    board.in.face_z = 1;
    board.in.in_hand = true;
    for (int i = 0; i < 40; i++) {
        board.in.gravity_x = i % 2 ? .2f : -.2f;
        pc_run(1000);
    }
    CHECK(ps.power.state == POWER_AWAKE, "dimmed while held level");
    board.in.in_hand = false;
    board.in.gravity_x = 0;
    pc_run(45000);
    CHECK(ps.power.state == POWER_ASLEEP, "a device put down stayed awake (%s)", power_name(&ps.power));
}

/* ---------------------------------------------------------------- the icons' way out of the menu */

typedef struct { float x, y, size; } spot_t;

static void icon_spots(const world_t *w, spot_t *s)
{
    for (int i = 0; i < APP_COUNT; i++) {
        float x, y, u, size;
        world_app_spot(i, &x, &y);
        world_icon(w, i, &u, &size);
        s[i] = (spot_t){ SCREEN_C + (x - SCREEN_C) * u, SCREEN_C + (y - SCREEN_C) * u, size };
    }
}

/* Steps `frames` at 60 a second, drawing each; every frame is as a full redraw would make it. */
static void watch_icons(world_t *w, render_t *part, int frames, float *furthest, double *most)
{
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
    static render_t full;
    spot_t was[APP_COUNT], now[APP_COUNT];
    icon_spots(w, was);
    for (int f = 0; f < frames; f++) {
        world_step(w, 1.0f / 60);
        render_frame(part, w);
        icon_spots(w, now);
        for (int i = 0; i < APP_COUNT; i++) {
            if (now[i].size < .08f && was[i].size < .08f) continue;      /* not on the glass */
            const float d = hypotf(now[i].x - was[i].x, now[i].y - was[i].y);
            if (d > *furthest) *furthest = d;
        }
        memcpy(was, now, sizeof was);
        double a = 0;
        for (int j = 0; j < part->nrects; j++)
            a += (double)(part->rects[j].x1 - part->rects[j].x0 + 1) * (part->rects[j].y1 - part->rects[j].y0 + 1);
        if (most && f > 0 && a > *most) *most = a;
        render_init(&full, fb, bg);
        render_frame(&full, w);
        int n = 0;
        for (int p = 0; p < SCREEN_PX * SCREEN_PX; p++) {
            const float dx = p % SCREEN_PX + .5f - SCREEN_C, dy = p / SCREEN_PX + .5f - SCREEN_C;
            n += part->fb[p] != full.fb[p] && dx * dx + dy * dy <= 235.8f * 235.8f;
        }
        CHECK(!n, "icons, view %d, frame %d: %d pixels differ from a full redraw", w->view, f, n);
    }
}

static void open_menu(world_t *w, render_t *r)
{
    world_init(w, 0, 7);
    for (int i = 0; i < 30; i++) world_step(w, 1.0f / 60);
    render_frame(r, w);
    world_go(w, VIEW_APPS, SCREEN_C, 440);
    for (int i = 0; i < 60; i++) world_step(w, 1.0f / 60);
    render_frame(r, w);
}

static void test_icons(void)
{
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
    static render_t r;
    static world_t w;
    float furthest = 0;
    double most = 0;
    float u, size;

    /* home: the icons go into the middle, and the Brick hops once */
    render_init(&r, fb, bg);
    open_menu(&w, &r);
    world_go(&w, VIEW_HOME, SCREEN_C, SCREEN_C);
    CHECK(world_icons_leaving(&w), "no icons on the way home");
    CHECK(w.now - w.wipe_at > .3, "home hides behind a circle");
    float highest = 1000;
    watch_icons(&w, &r, 16, &furthest, &most);
    for (int i = 0; i < 24; i++) {
        watch_icons(&w, &r, 1, &furthest, &most);
        if (w.pose.y < highest) highest = w.pose.y;
    }
    CHECK(!world_icons_leaving(&w), "icons still there after 2/3 s");
    CHECK(highest < HOME_Y - 6 && highest > HOME_Y - 60, "the hop went to %.0f", (double)highest);

    /* into each app: the chosen icon stays put, the others leave past the rim */
    for (int i = 0; i < APP_COUNT; i++) {
        render_init(&r, fb, bg);
        open_menu(&w, &r);
        float x, y;
        world_app_spot(i, &x, &y);
        world_go(&w, (view_t)(VIEW_FIRST_APP + i), x, y);
        for (int k = 0; k < APP_COUNT; k++) {
            float u0;
            world_icon(&w, k, &u0, &size);
            CHECK(fabsf(u0 - 1) < .001f, "icon %d jumped as app %d was chosen", k, i);
        }
        watch_icons(&w, &r, 6, &furthest, &most);
        world_icon(&w, i, &u, &size);
        CHECK(fabsf(u - 1) < .001f && size > 1.1f, "app %d: the chosen icon does not swell (%.2f)", i, (double)size);
        world_icon(&w, (i + 4) % APP_COUNT, &u, &size);
        CHECK(u > 1, "app %d: the far icon is not on its way out", i);
        watch_icons(&w, &r, 24, &furthest, &most);
        CHECK(!world_icons_leaving(&w), "app %d: icons still there", i);
    }

    /* changing your mind: they turn round from where they are */
    static const float at[3] = { .3f, .6f, .9f };
    for (int k = 0; k < 3; k++) {
        render_init(&r, fb, bg);
        open_menu(&w, &r);
        world_go(&w, VIEW_HOME, SCREEN_C, SCREEN_C);
        watch_icons(&w, &r, (int)(at[k] * 13 + .5f), &furthest, NULL);
        spot_t before[APP_COUNT], after[APP_COUNT];
        icon_spots(&w, before);
        world_go(&w, VIEW_APPS, SCREEN_C, 440);
        icon_spots(&w, after);
        for (int i = 0; i < APP_COUNT; i++)
            CHECK(before[i].size < .08f || hypotf(after[i].x - before[i].x, after[i].y - before[i].y) < 1,
                  "turned at %.0f%%, icon %d jumped", (double)at[k] * 100, i);
        watch_icons(&w, &r, 45, &furthest, NULL);
        for (int i = 0; i < APP_COUNT; i++) {
            world_icon(&w, i, &u, &size);
            CHECK(fabsf(u - 1) < .001f && fabsf(size - 1) < .001f, "turned at %.0f%%, icon %d not back", (double)at[k] * 100, i);
        }
    }

    /* a touch during the way out goes to the new screen */
    render_init(&r, fb, bg);
    open_menu(&w, &r);
    float x, y;
    world_app_spot(VIEW_BUBBLES - VIEW_FIRST_APP, &x, &y);
    world_go(&w, VIEW_BUBBLES, x, y);
    watch_icons(&w, &r, 3, &furthest, NULL);
    const int bx = w.app.bubbles.b[0].x, by = w.app.bubbles.b[0].y;
    world_touch_down(&w, (float)bx, (float)by, w.now);
    CHECK(w.app.bubbles.b[0].gone, "a touch during the way out did not reach the new screen");
    world_touch_up(&w, w.now + .05);

    /* and dozing off takes them with it */
    render_init(&r, fb, bg);
    open_menu(&w, &r);
    world_doze(&w);
    CHECK(!world_icons_leaving(&w), "icons dance on a sleeping screen");

    CHECK(furthest <= 45, "an icon moved %.0f px between two frames", (double)furthest);
    printf("  icons: furthest %.0f px a frame, at most %.0f%% of the screen in a frame\n", (double)furthest,
           100 * most / (SCREEN_PX * SCREEN_PX));
}

/* Asleep, the breathing and the Zs are redrawn in turns, and both still happen. */
static void test_dozing_cost(void)
{
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
    static render_t r;
    static world_t w;
    world_init(&w, 0, 5);
    world_doze(&w);
    for (int f = 0; f < 180; f++) world_step(&w, 1.0f / 60);    /* past the doze coming on */
    render_init(&r, fb, bg);
    render_frame(&r, &w);
    float low = 9, high = -9;
    int zs = 0;
    double sent = 0;
    for (int f = 0; f < 600; f++) {
        const float q = w.pose.q;
        const float zy = w.fun.nfx ? w.fun.fx[0].y : 0;
        const int n = w.fun.nfx;
        world_step(&w, 1.0f / 60);
        const bool breathed = w.pose.q != q, floated = w.fun.nfx != n || (n && w.fun.fx[0].y != zy);
        CHECK(!(breathed && floated), "breathing and Zs moved in the same frame (%d)", f);
        if (w.pose.q < low) low = w.pose.q;
        if (w.pose.q > high) high = w.pose.q;
        if (w.fun.nfx > zs) zs = w.fun.nfx;
        render_frame(&r, &w);
        for (int i = 0; i < r.nrects; i++)
            sent += (double)(r.rects[i].x1 - r.rects[i].x0 + 1) * (r.rects[i].y1 - r.rects[i].y0 + 1);
    }
    sent = 100 * sent / 600 / (SCREEN_PX * SCREEN_PX);
    CHECK(high - low > .08f, "no slow breathing while dozing (%.3f)", (double)(high - low));
    CHECK(zs >= 2, "no Zs while dozing (%d)", zs);
    CHECK(sent < 8, "dozing sends %.1f%% of the screen a frame", sent);
    printf("  dozing: %.1f%% of the screen a frame\n", sent);
}

#include "test_charge.inc"
#include "test_fun.inc"
#include "test_touch.inc"
#include "test_home.inc"
#include "test_sync.inc"
#include "test_living.inc"
#include "test_city.inc"
#include "test_carry.inc"

int main(void)
{
    test_returns_home();
    test_stays_in_circle();
    test_odd_frame_times();
    test_gestures();
    test_button();
    test_game();
    test_motion();
    test_home_sensor();
    test_home_fingers();
    test_home_rolling();
    test_timer_ring();
    test_flappy_icon();
    test_ring();
    test_calc();
    test_focus();
    test_balance();
    test_level_feel();
    test_draw();
    test_chosen_icon();
    test_bubbles_and_controls();
    test_leave_by_swipe();
    test_face_and_light();
    test_incremental_matches_full();
    test_dozing_cost();
    test_on_lvgl();
    test_sync_line();
    test_bands();
    test_words_on_sky();
    test_living();
    test_city();
    test_carry();
    test_place_without_time();
    test_restarts();
    test_power_rules();
    test_movement();
    test_power_on_lvgl();   /* after test_on_lvgl, which starts the pretend screen */
    test_power_key();
    test_talk_screens();
    test_talk_calls_off();
    test_long_caption();
    test_apps_on_lvgl();
    test_power_button();
    test_put_off();
    test_dark_pace();
    test_wake_tracks();
    test_night_on_screen();
    test_charge_reading();
    test_charge_brick();
    test_charge_in_apps();
    test_charge_signs();
    test_charge_on_lvgl();
    test_fun();
    test_menu_log();
    test_visit_log();
    test_touch_latch();
    test_quick_tap_on_lvgl();
    test_keep();
    test_moving_fast();
    test_icons();
    printf("redraw in ordinary use:\n");
    report_redraw();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
