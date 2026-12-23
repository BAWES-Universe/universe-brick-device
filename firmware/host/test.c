/* Host tests for movement, gestures, the game, the motion filter and what gets redrawn. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "motion.h"
#include "pc.h"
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
    CHECK(w.view == VIEW_HOME && w.scene == SCENE_BLACK && w.color == 2, "swipe down did something");
    world_touch_down(&w, 90, 380, 0);
    t = drag(&w, 90, 380, 100, 150, .2f, 0);
    world_touch_up(&w, t);
    CHECK(w.view == VIEW_APPS, "swipe up did not open the ring");

    /* the ring: the app opens the game, the middle goes home */
    float x, y;
    world_app_spot(0, &x, &y);
    world_touch_down(&w, x, y, 1);
    CHECK(w.sel == 0, "app not picked");
    world_touch_up(&w, 1.1);
    CHECK(w.view == VIEW_FLAPPY, "app did not open");
    world_shake(&w);
    CHECK(w.view == VIEW_HOME && w.dizzy > 2, "shake did not go home dizzy");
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
    world_app_spot(0, &x, &y);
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
    world_app_spot(0, &x, &y);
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
    else if (r < .19f && w->view == VIEW_APPS) { float x, y; world_app_spot(0, &x, &y); world_touch_down(w, x, y, *t); world_touch_up(w, *t + .05); }
    if (w->p.on) world_touch_move(w, w->p.x + frand(-40, 40), w->p.y + frand(-40, 40), *t);
    if (w->view == VIEW_FLAPPY) autoplay(w);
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
    double t = 0;
    world_button(&w, false, t);
    int bad = 0, seen[3] = { 0 }, most_rects = 0;
    double area[3] = { 0 };
    for (int i = 0; i < 12000; i++) {
        poke_about(&w, &t);
        const float dt = frand(.012f, .05f);
        world_step(&w, dt);
        t += dt;
        render_frame(&part, &w);
        if (part.nrects > most_rects) most_rects = part.nrects;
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
    CHECK(seen[0] > 100 && seen[1] > 100 && seen[2] > 100, "views not all covered %d %d %d", seen[0], seen[1], seen[2]);
    for (int v = 0; v < 3; v++)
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

    pc_finger(233, 65, true);    pc_run(80);
    pc_finger(233, 65, false);   pc_run(600);
    CHECK(w.view == VIEW_FLAPPY, "tapping the app did not open it");
    pc_finger(233, 300, true);   pc_run(60);
    pc_finger(233, 300, false);
    CHECK(w.game.run, "tap did not start the game");
    pc_run(2500);
    CHECK(!memcmp(pc_panel, fb, sizeof fb), "glass differs in the game");
    CHECK(s.worst_ms <= 17, "frame timer gap %u ms", (unsigned)s.worst_ms);
    CHECK(pc_odd_windows == 0, "%d windows with odd edges", pc_odd_windows);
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
    test_incremental_matches_full();
    test_on_lvgl();
    printf("redraw in ordinary use:\n");
    report_redraw();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
