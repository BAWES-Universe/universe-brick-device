/* Playing with the Brick: what each thing sets off, and that the glass stays right while it does. */

#include "stickers.h"

static uint16_t fun_fb[SCREEN_PX * SCREEN_PX], fun_bg[SCREEN_PX * SCREEN_PX];
static render_t fun_r;
static int fun_stale;

/* one frame, and what was redrawn in parts must be what a full drawing gives */
static void fun_frame(world_t *w, const char *what, int f)
{
    static uint16_t fb2[SCREEN_PX * SCREEN_PX], bg2[SCREEN_PX * SCREEN_PX];
    static render_t full;
    world_step(w, 1.0f / 60);
    render_frame(&fun_r, w);
    CHECK(!fun_r.dropped, "%s %d: the drawing list filled up", what, f);
    CHECK(w->fun.nfx <= FX_MAX, "%s %d: %d stickers", what, f, w->fun.nfx);
    if (f % 3 || fun_stale) return;
    render_init(&full, fb2, bg2);
    render_frame(&full, w);
    int stale = 0;
    for (int y = 0; y < SCREEN_PX; y++)
        for (int x = 0; x < SCREEN_PX; x++) {
            const int dx = x - SCREEN_C, dy = y - SCREEN_C;
            if (dx * dx + dy * dy > SCREEN_C * SCREEN_C) continue;
            stale += fun_fb[y * SCREEN_PX + x] != fb2[y * SCREEN_PX + x];
        }
    fun_stale = stale;
    CHECK(!stale, "%s %d: %d pixels stale", what, f, stale);
}

static world_t fun_world(void)
{
    world_t w;
    world_init(&w, 0, 5);
    run(&w, 1, .016f);
    w.wipe_at = -9;
    render_init(&fun_r, fun_fb, fun_bg);
    render_frame(&fun_r, &w);
    fun_stale = 0;
    return w;
}

static int stickers(const world_t *w, int kind)
{
    int n = 0;
    for (int i = 0; i < w->fun.nfx; i++) n += w->fun.fx[i].kind == kind;
    return n;
}

static void test_reach(void)
{
    for (int sky = 0; sky <= 3; sky++) {
        world_t w = fun_world();
        sky_of(&w, sky);
        render_reset(&fun_r);      /* start this scene with its own sky already painted */
        world_touch_down(&w, 308, 80, w.now);
        int touches = 0;
        bool crouch = false, wink = false;
        float highest = HOME_Y;
        for (int i = 0; i < 130; i++) {
            if (i < 100) world_touch_move(&w, 308 + i % 3, 80 - i % 4, w.now);
            int rings = w.fun.nripple;
            fun_frame(&w, "reach", i);
            crouch |= i < 30 && w.pose.q > .10f;
            wink |= w.pose.face == FACE_WINKY;
            if (w.pose.y < highest) highest = w.pose.y;
            if (rings < w.fun.nripple) {
                touches++;
                CHECK(i >= 42 && i <= 48 && w.pose.x > HOME_X + 40 && stickers(&w, STICK_SPARK) == 2,
                      "contact in sky %d at %d, x %.1f", sky, i, w.pose.x);
            }
        }
        CHECK(touches == 1 && wink && crouch && highest < HOME_Y - 20, "reach %d: %d contacts, wink %d, crouch %d, y %.1f",
              sky, touches, wink, crouch, highest);
        CHECK(!w.b.away && w.pose.y == HOME_Y && w.pose.x == HOME_X && !w.fun.nripple && !w.fun.nfx,
              "did not land cleanly in sky %d", sky);
        world_touch_up(&w, w.now);
    }

    world_t w = fun_world();
    world_touch_down(&w, 233, 84, w.now);
    run(&w, .21, .016f);
    world_touch_up(&w, w.now);
    run(&w, .57, .016f);
    CHECK(w.pose.y == HOME_Y && !w.fun.nripple, "quick tap in sky made it jump");
    world_touch_down(&w, 233, 84, w.now);
    world_touch_move(&w, 250, 84, w.now + .05);
    world_touch_move(&w, 233, 84, w.now + .1);
    run(&w, .78, .016f);
    CHECK(w.pose.y == HOME_Y && !w.fun.nripple, "jump after wandering out and back");
    world_touch_move(&w, 233, 200, w.now);
    world_touch_up(&w, w.now);
    CHECK(w.view == VIEW_CONTROLS, "lost swipe down from sky");

    w = fun_world();
    world_touch_down(&w, 153, 80, w.now);
    run(&w, .65, .032f);
    CHECK(w.pose.y < HOME_Y - 60 && w.pose.x < HOME_X - 20, "no left jump at 31 fps");
    world_touch_up(&w, w.now);
    run(&w, .18, .032f);
    CHECK(w.pose.y < HOME_Y && !w.fun.nripple, "missed touch teleported or rewarded");
    world_doze(&w);
    world_wake(&w);
    run(&w, .8, .016f);
    CHECK(!w.p.reach_ms && !w.fun.nripple && !w.fun.nfx, "reach survived doze");
}

static void test_fun(void)
{
    sound_reset();
    test_reach();
    /* tickled: giggles, then a fit that rolls it with tears, then out of breath */
    world_t w = fun_world();
    int has = 0, drops = 0, turned = 0, phew = 0;
    for (int f = 0; f < 320; f++) {
        const float t = f / 60.0f, x = 233 + 62 * sinf(t * 24), y = 262 + 10 * sinf(t * 5);
        if (f == 0) world_touch_down(&w, x, y, w.now);
        else if (f < 144) world_touch_move(&w, x, y, w.now);
        else if (f == 144) world_touch_up(&w, w.now);
        fun_frame(&w, "tickle", f);
        has |= stickers(&w, STICK_HA) || stickers(&w, STICK_HEE);
        if (f < 45) CHECK(!stickers(&w, STICK_DROP), "tears before the fit at %d", f);
        drops |= f < 144 && stickers(&w, STICK_DROP);
        turned |= fabsf(w.pose.turn) > .2f;
        CHECK(fabsf(w.pose.turn) <= .36f && fabsf(w.pose.x - w.b.x) <= 20.5f, "rolls too far at %d", f);
        phew |= stickers(&w, STICK_PHEW);
    }
    CHECK(has && drops && turned && phew, "tickle: words %d tears %d rolls %d phew %d", has, drops, turned, phew);
    CHECK(w.pose.blush == 0 && w.pose.turn == 0, "still red or turned: %.2f %.2f", (double)w.pose.blush, (double)w.pose.turn);

    /* stroked: blush and hearts, then heart eyes and one huge heart, once */
    w = fun_world();
    int hearts = 0, big = 0, loved = 0;
    for (int f = 0; f < 300; f++) {
        const float u = fmodf(f / 60.0f * .62f, 1), k = u < .5f ? u * 2 : 2 - u * 2;
        const float x = 167 + 132 * k, y = 228 + 8 * sinf(f / 20.0f);
        if (f == 0) world_touch_down(&w, x, y, w.now);
        else if (f < 240) world_touch_move(&w, x, y, w.now);
        else if (f == 240) world_touch_up(&w, w.now);
        const int before = stickers(&w, STICK_BIGHEART);
        fun_frame(&w, "stroke", f);
        big += stickers(&w, STICK_BIGHEART) > before;
        hearts |= stickers(&w, STICK_HEART);
        loved |= w.pose.face == FACE_LOVE;
    }
    CHECK(hearts && loved && big == 1, "stroke: hearts %d heart eyes %d huge hearts %d", hearts, loved, big);

    /* poked four times: a smack, a boing, a cross look, a somersault and a wink */
    w = fun_world();
    int boing = 0, cross = 0, over = 0, wink = 0;
    for (int f = 0; f < 240; f++) {
        static const int hit[4] = { 6, 39, 69, 99 };
        for (int i = 0; i < 4; i++) {
            if (f == hit[i]) world_touch_down(&w, 233 + (i * 70) % 50 - 20, 214, w.now);
            if (f == hit[i] + 4) world_touch_up(&w, w.now);
        }
        fun_frame(&w, "poke", f);
        boing |= stickers(&w, STICK_BOING);
        cross |= w.pose.face == FACE_CROSS;
        over |= w.pose.turn > 3;
        wink |= w.pose.face == FACE_WINKY;
    }
    CHECK(boing && cross && over && wink, "pokes: boing %d cross %d over %d wink %d", boing, cross, over, wink);
    CHECK(w.pose.turn == 0, "did not land level: %.2f", (double)w.pose.turn);

    /* thrown hard: smacks the rim, and two hits leave it dizzy */
    w = fun_world();
    int bam = 0, dizzy = 0;
    for (int f = 0; f < 400; f++) {
        if (f == 0) world_touch_down(&w, 233, 262, w.now);
        else if (f < 15) world_touch_move(&w, 233, 262, w.now);
        else if (f < 22) world_touch_move(&w, 233 + 190 * (f - 15) / 6.0f, 262 - 150 * (f - 15) / 6.0f, w.now);
        else if (f == 22) world_touch_up(&w, w.now);
        fun_frame(&w, "throw", f);
        bam |= stickers(&w, STICK_BAM);
        dizzy |= w.dizzy > 0;
    }
    CHECK(bam && dizzy, "throw: stars at the rim %d, dizzy %d", bam, dizzy);

    /* shaken, and asleep */
    w = fun_world();
    world_shake(&w);
    for (int f = 0; f < 200; f++) fun_frame(&w, "shake", f);
    CHECK(w.dizzy == 0, "still dizzy");
    world_doze(&w);
    int zs = 0;
    for (int f = 0; f < 240; f++) {
        fun_frame(&w, "sleep", f);
        zs |= stickers(&w, STICK_Z);
    }
    CHECK(zs, "no Zs");
    world_wake(&w);
    CHECK(!w.fun.nfx, "the Zs stayed after waking");

    /* leaving home takes the stickers with it */
    w = fun_world();
    world_touch_down(&w, 233, 214, w.now);
    world_touch_up(&w, w.now + .05);
    CHECK(w.fun.nfx, "a poke set nothing off");
    world_go(&w, VIEW_APPS, SCREEN_C, SCREEN_C);
    CHECK(!w.fun.nfx && !w.fun.nripple, "stickers went along to the menu");
}
