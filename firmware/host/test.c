/* Host tests for movement, gestures, the game, the motion filter and what gets redrawn. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "motion.h"
#include "pc.h"
#include "render_int.h"
#include "sound.h"
#include "screen.h"
#include "world.h"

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
        world_init(&w, SCENE_SUNSET, 0, 1 + k);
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
    world_init(&w, SCENE_SUNSET, 0, 7);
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
    world_init(&w, SCENE_RAIN, 3, 9);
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
    world_init(&w, SCENE_SUNSET, 0, 3);
    world_touch_down(&w, 250, 260, 1.0);
    world_step(&w, .016f);
    world_touch_up(&w, 1.1);
    CHECK(w.b.qv > 5 && w.b.vx < 0, "poke: qv %.1f vx %.1f", w.b.qv, w.b.vx);
    CHECK(!w.b.held && !w.b.free, "poke picked it up");

    /* slow stroke: petting, hearts, not picked up */
    world_init(&w, SCENE_SUNSET, 0, 3);
    world_touch_down(&w, 180, 240, 0);
    t = 0;
    for (int i = 0; i < 4; i++) {
        t = drag(&w, 180, 240, 285, 240, .35f, t);
        t = drag(&w, 285, 240, 180, 240, .35f, t);
    }
    CHECK(w.b.pet > .4f && w.pose.face == FACE_HAPPY, "stroke: pet %.2f face %d", w.b.pet, w.pose.face);
    CHECK(w.b.tk < .5f && !w.b.held, "stroke read as tickle or pick up (tk %.2f)", w.b.tk);

    /* fast back and forth: tickle */
    world_init(&w, SCENE_SUNSET, 0, 3);
    world_touch_down(&w, 190, 240, 0);
    t = 0;
    for (int i = 0; i < 6; i++) {
        t = drag(&w, 190, 240, 275, 240, .08f, t);
        t = drag(&w, 275, 240, 190, 240, .08f, t);
    }
    CHECK(w.b.tk > .5f && w.pose.face == FACE_SQUEEZE, "tickle: tk %.2f face %d", w.b.tk, w.pose.face);
    CHECK(!w.b.held, "tickle picked it up");

    /* drag off itself and let go while moving: fling */
    world_init(&w, SCENE_SUNSET, 0, 3);
    world_touch_down(&w, 233, 260, 0);
    t = drag(&w, 233, 260, 120, 200, .3f, 0);
    CHECK(w.b.held, "not picked up");
    t = drag(&w, 120, 200, 380, 200, .12f, t);
    world_touch_up(&w, t + .016);
    CHECK(!w.b.held && w.b.free && w.b.vx > 500, "fling: free %d vx %.0f", w.b.free, w.b.vx);
    run(&w, 12, .016f);
    CHECK(!w.b.free && fabsf(w.b.x - HOME_X) < 2, "did not come home after a fling");

    /* the waiting face while held */
    world_init(&w, SCENE_SUNSET, 0, 3);
    world_touch_down(&w, 233, 240, 0);
    t = drag(&w, 233, 240, 233, 80, .1f, 0);
    CHECK(w.b.held && w.pose.face == FACE_WAIT, "held face %d", w.pose.face);

    /* held still before letting go: no fling */
    world_init(&w, SCENE_SUNSET, 0, 3);
    world_touch_down(&w, 233, 260, 0);
    t = drag(&w, 233, 260, 330, 120, .3f, 0);
    world_touch_up(&w, t + .3);
    CHECK(w.b.vx == 0 && w.b.vy == 0, "flung although the finger had stopped");

    /* swipes that start beside the Brick */
    world_init(&w, SCENE_SUNSET, 2, 3);
    for (int i = 0; i < SCENE_COUNT; i++) {
        const scene_t before = w.scene;
        world_touch_down(&w, 340, 100, 0);
        t = drag(&w, 340, 100, 120, 110, .2f, 0);
        world_touch_up(&w, t);
        CHECK(w.scene == (before + 1) % SCENE_COUNT, "swipe left: scene %d -> %d", before, w.scene);
    }
    world_touch_down(&w, 120, 100, 0);
    t = drag(&w, 120, 100, 340, 110, .2f, 0);
    world_touch_up(&w, t);
    CHECK(w.scene == SCENE_BLACK, "swipe right goes back one scene, got %d", w.scene);
    world_touch_down(&w, 100, 100, 0);
    t = drag(&w, 100, 100, 110, 340, .2f, 0);
    world_touch_up(&w, t);
    CHECK(w.view == VIEW_CONTROLS && w.scene == SCENE_BLACK && w.color == 2, "swipe down did not open the controls");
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
    CHECK(w.view == VIEW_HOME && w.dizzy > 2, "shake at home did not make it dizzy");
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
    world_init(&w, SCENE_SUNSET, 0, 3);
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
    world_init(w, SCENE_SUNSET, 0, s);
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
static void tipped(float t, float *x, float *y, float *z) { (void)t; *x = -.26f; *y = 0; *z = .97f; }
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
    CHECK(fabsf(m.tilt_x) > .4f, "a 15 degree tip should show: %.2f", m.tilt_x);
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
    else if (r < .17f && w->view == VIEW_HOME) w->scene = (scene_t)(int)frand(0, SCENE_COUNT - .01f);
    else if (r < .19f && w->view == VIEW_APPS) { float x, y; world_app_spot(VIEW_FLAPPY - VIEW_FIRST_APP, &x, &y); world_touch_down(w, x, y, *t); world_touch_up(w, *t + .05); }
    if (w->p.on) world_touch_move(w, w->p.x + frand(-40, 40), w->p.y + frand(-40, 40), *t);
    if (w->view == VIEW_FLAPPY) autoplay(w);
    /* now and then, straight to any screen, and the things only time or the board bring */
    if (frand(0, 1) < .006f) world_go(w, (view_t)(int)frand(0, VIEW_COUNT - .01f), frand(20, 446), frand(20, 446));
    if (frand(0, 1) < .003f) { if (music_playing()) music_pause(); else music_play((int)frand(0, 2.99f)); }
    if (frand(0, 1) < .003f) w->app.ctl.battery = (int)frand(-1, 100.9f);
    if (w->view == VIEW_BALANCE) world_set_level(w, frand(-.3f, .3f), frand(-.3f, .3f));
    world_background(w, *t, .03f);
}

/* What is redrawn piece by piece must be exactly what drawing it all again would give. */
static void test_incremental_matches_full(void)
{
    static uint16_t fb[2][SCREEN_PX * SCREEN_PX], bg[2][SCREEN_PX * SCREEN_PX];
    static render_t part, full;
    render_init(&part, fb[0], bg[0], pc_load_scene);
    render_init(&full, fb[1], bg[1], pc_load_scene);
    world_t w;
    world_init(&w, SCENE_SUNSET, 0, 99);
    static uint8_t ink[INK_PX * INK_PX];
    memset(ink, 0, sizeof ink);
    world_set_ink(&w, ink);
    double t = 0;
    world_button(&w, false, t);
    int bad = 0, seen[VIEW_COUNT] = { 0 }, most_rects = 0, most_ops = 0;
    double area[VIEW_COUNT] = { 0 };
    for (int i = 0; i < 40000; i++) {
        poke_about(&w, &t);
        const float dt = frand(.012f, .05f);
        world_step(&w, dt);
        t += dt;
        render_frame(&part, &w);
        if (part.nrects > most_rects) most_rects = part.nrects;
        if (part.nops[part.cur] > most_ops) most_ops = part.nops[part.cur];
        seen[w.view]++;
        for (int k = 0; k < part.nrects; k++)
            area[w.view] += (double)(part.rects[k].x1 - part.rects[k].x0 + 1) * (part.rects[k].y1 - part.rects[k].y0 + 1);
        if (i % 7 == 0) {
            render_reset(&full);
            render_frame(&full, &w);
            if (memcmp(fb[0], fb[1], sizeof fb[0]) && ++bad < 4) {
                int n = 0, at = 0;
                for (int p = 0; p < SCREEN_PX * SCREEN_PX; p++)
                    if (fb[0][p] != fb[1][p]) { n++; at = p; }
                printf("  differs at frame %d view %d scene %d: %d px, last at %d,%d\n", i, w.view, w.scene, n,
                       at % SCREEN_PX, at / SCREEN_PX);
            }
        }
    }
    CHECK(!bad, "%d frames differ from a full redraw", bad);
    CHECK(most_rects <= MAX_RECTS, "too many rectangles %d", most_rects);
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
    static const char *const name[] = { "home, sunset", "home, night", "home, rain", "home, black", "game" };
    for (int k = 0; k < 5; k++) {
        world_t w;
        if (k < 4) world_init(&w, (scene_t)k, 0, 4);
        else open_game(&w, 21);
        render_init(&r, fb, bg, pc_load_scene);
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

/* The board's own screen code, on LVGL, with a finger: what lands on the glass is the picture. */
static void test_on_lvgl(void)
{
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
    static render_t r;
    static screen_t s;
    static world_t w;
    pc_display_start();
    world_init(&w, SCENE_SUNSET, 0, 8);
    render_init(&r, fb, bg, pc_load_scene);
    screen_start(&s, lv_screen_active(), &w, &r, NULL);
    pc_run(200);
    CHECK(!memcmp(pc_panel, fb, sizeof fb), "first picture did not reach the glass");

    pc_finger(233, 260, true);   pc_run(80);
    pc_finger(233, 260, false);  pc_run(40);
    CHECK(fabsf(w.b.q) > .005f, "a tap did not reach the Brick");
    pc_run(600);
    CHECK(!memcmp(pc_panel, fb, sizeof fb), "glass differs after a poke");

    for (int i = 0; i <= 10; i++) { pc_finger(380 - i * 26, 100, true); pc_run(17); }
    pc_finger(120, 100, false);  pc_run(200);
    CHECK(w.scene == SCENE_NIGHT, "swipe did not change the scene (%d)", w.scene);
    CHECK(!memcmp(pc_panel, fb, sizeof fb), "glass differs on Night");

    for (int i = 0; i <= 10; i++) { pc_finger(233, 420 - i * 26, true); pc_run(17); }
    pc_finger(233, 160, false);  pc_run(120);
    CHECK(w.view == VIEW_APPS, "swipe up did not open the ring");
    pc_run(500);
    CHECK(!memcmp(pc_panel, fb, sizeof fb), "glass differs on the ring");

    pc_finger(65, 233, true);    pc_run(80);
    pc_finger(65, 233, false);   pc_run(600);
    CHECK(w.view == VIEW_FLAPPY, "tapping the app did not open it");
    pc_finger(233, 300, true);   pc_run(60);
    pc_finger(233, 300, false);
    CHECK(w.game.run, "tap did not start the game");
    pc_run(2500);
    CHECK(!memcmp(pc_panel, fb, sizeof fb), "glass differs in the game");
    CHECK(s.worst_ms <= 17, "frame timer gap %u ms", (unsigned)s.worst_ms);
    CHECK(pc_odd_windows == 0, "%d windows with odd edges", pc_odd_windows);
    lv_timer_delete(s.timer);
    lv_obj_delete(s.canvas);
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
} board;

static void board_input(screen_in_t *in)
{
    *in = board.in;
    in->seconds = pc_clock() / 1000.0;
    board.in.moved = board.in.shaken = false;      /* these are true once */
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

/* a freshly switched-on device */
static void power_up(uint32_t seed_value)
{
    static const screen_board_t hooks = { board_input, board_light, board_panel };
    if (ps.timer) {
        lv_timer_delete(ps.timer);
        lv_obj_delete(ps.canvas);
    }
    pc_finger(0, 0, false);
    pc_run(100);
    memset(&board, 0, sizeof board);
    board.on = true;
    board.light = POWER_BRIGHT;
    world_init(&pw, SCENE_SUNSET, 0, seed_value);
    render_init(&pr, pfb, pbg, pc_load_scene);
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
            if (pc_panel[y * SCREEN_PX + x] != want) {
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
    int squares = 0;
    for (int i = 0; i < 400; i++) {
        pc_run(16);
        for (int k = 0; k < pw.nbits; k++) squares += pw.bits[k].color == 5;
    }
    CHECK(squares > 0, "no sleep squares");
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
    check_woke("swipe up");
    CHECK(pw.view == VIEW_HOME, "the waking swipe opened the ring");
    to_sleep();
    for (int i = 0; i <= 25; i++) { pc_finger(380 - i * 11, 100, true); pc_run(17); }
    pc_finger(105, 100, false);
    pc_run(600);
    check_woke("swipe sideways");
    CHECK(pw.scene == SCENE_SUNSET, "the waking swipe changed the scene");

    /* a finger that stays down on the Brick after waking does nothing until it lifts */
    to_sleep();
    pc_finger(233, 260, true);
    pc_run(1500);
    for (int i = 0; i < 30; i++) { pc_finger(233 + (i % 2) * 70, 260, true); pc_run(40); }
    CHECK(!pw.b.held && pw.b.tk == 0 && pw.b.pet == 0, "the waking finger petted, tickled or lifted it");
    pc_finger(233, 260, false);
    pc_run(100);
    check_woke("held finger");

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
    check_woke("picked up");
    CHECK(board.on_at - board.out_at >= 130 && board.lit_at >= board.on_at, "waited %u ms",
          (unsigned)(board.on_at - board.out_at));

    /* a shake that wakes it does not make it dizzy */
    to_sleep();
    board.in.shaken = true;
    pc_run(600);
    check_woke("shaken");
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
    pc_finger(120, 120, true);      /* the chip still says "down", somewhere else: someone is there */
    pc_run(600);
    check_woke("new place under a stuck finger");
    CHECK(!pw.b.held && pw.view == VIEW_HOME, "it did something");
    pc_finger(120, 120, false);
    pc_run(100);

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
    board.in.moved = true;
    pc_run(600);
    check_woke("after the wrap");

    CHECK(pc_odd_windows == 0, "%d windows with odd edges", pc_odd_windows);
    lv_timer_delete(ps.timer);
    lv_obj_delete(ps.canvas);
    ps.timer = NULL;
}

#include "test_apps.inc"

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
    check_woke("turned back");

    /* a screen chip that fails a wake command is asked again, and the light stays off until it answers */
    power_up(46);
    pc_run(31000);
    CHECK(ps.power.state == POWER_ASLEEP, "not asleep (%s)", power_name(&ps.power));
    board.refuse_out = 2;
    board.refuse_on = 3;
    board.in.moved = true;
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

    /* the timer ends just as the screen goes to sleep, and only then is it turned over */
    power_up(48);
    pw.app.ctl.up_votes = FACE_VOTES_NEEDED;
    for (int i = 0; i < 4000 && ps.power.state != POWER_ASLEEP; i++) pc_run(16);
    CHECK(ps.power.state == POWER_ASLEEP, "not asleep (%s)", power_name(&ps.power));
    pw.app.focus.left = pw.app.focus.total = 60;
    pw.app.focus.run = true;
    pw.app.focus.end_at = 0;
    pc_run(60);        /* one frame of the sleeping screen, still inside the chip's settle time */
    CHECK(!pw.app.focus.run && ps.power.state == POWER_ASLEEP, "run %d, %s", pw.app.focus.run, power_name(&ps.power));
    ps.power.down_ms = FACE_DOWN_AFTER_MS - 1;
    board.in.face_z = -1;
    pc_run(600);
    CHECK(ps.power.face_down && ps.power.state == POWER_AWAKE, "turning it over lost the alarm (%s)",
          power_name(&ps.power));
    CHECK(!ps.alarm_due, "the alarm is still due after the wake");
    check_woke("a timer, then face down");

    /* the chosen light, and the battery */
    power_up(44);
    pw.app.ctl.bright = 40;
    board.in.battery = 57;
    board.in.has_battery = true;
    pc_run(200);
    CHECK(board.light == 40 && pw.app.ctl.battery == 57, "light %d battery %d", board.light, pw.app.ctl.battery);

    /* a ball rolling in Balance holds the screen on */
    power_up(45);
    world_go(&pw, VIEW_BALANCE, SCREEN_C, SCREEN_C);
    for (int i = 0; i < 40; i++) {
        board.in.level_x = i % 2 ? .4f : -.4f;
        pc_run(1000);
    }
    CHECK(ps.power.state == POWER_AWAKE, "dimmed while the ball was rolling");
    board.in.level_x = 0;
    pc_run(45000);
    CHECK(ps.power.state == POWER_ASLEEP, "a resting ball kept it awake (%s)", power_name(&ps.power));
}

int main(void)
{
    test_returns_home();
    test_stays_in_circle();
    test_odd_frame_times();
    test_gestures();
    test_button();
    test_game();
    test_motion();
    test_ring();
    test_calc();
    test_focus();
    test_balance();
    test_draw();
    test_bubbles_pet_controls();
    test_face_and_light();
    test_incremental_matches_full();
    test_on_lvgl();
    test_power_rules();
    test_movement();
    test_power_on_lvgl();   /* after test_on_lvgl, which starts the pretend screen */
    test_apps_on_lvgl();
    printf("redraw in ordinary use:\n");
    report_redraw();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
