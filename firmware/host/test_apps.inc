/* Tests of the apps, included by test.c so they share its counting and helpers. */

static void tap(world_t *w, float x, float y)
{
    world_touch_down(w, x, y, w->now);
    world_step(w, .016f);
    world_touch_up(w, w->now);
    world_step(w, .016f);
}

static world_t in_app(view_t v)
{
    world_t w;
    world_init(&w, 0, 7);
    world_go(&w, v, SCREEN_C, SCREEN_C);
    return w;
}

/* presses calculator keys by their labels; / * - stand for the signs */
static const char *keys(world_t *w, const char *s)
{
    static const char order[] = "789/456*123-C0=+";
    for (; *s; s++) {
        const int i = (int)(strchr(order, *s) - order);
        tap(w, SCREEN_C - 114 + (i % 4) * 76, 162 + (i / 4) * 68.0f);
    }
    return w->app.calc.s;
}

static void test_ring(void)
{
    static const char *const names[APP_COUNT] = { "Balance", "Draw", "Music", "Calculator", "Focus", "Spinner",
                                                  "Flappy Brick", "Bubble wrap" };
    for (int i = 0; i < APP_COUNT; i++) {
        CHECK(!strcmp(world_app_name(i), names[i]), "name %d is %s", i, world_app_name(i));
        world_t w = in_app(VIEW_APPS);
        float x, y;
        world_app_spot(i, &x, &y);
        tap(&w, x, y);
        CHECK(w.view == (view_t)(VIEW_FIRST_APP + i), "spot %d opened view %d", i, w.view);
        /* the button goes back to the ring, and again to home */
        double t = 0;
        world_button(&w, false, t);
        press(&w, &t, .1);
        CHECK(w.view == VIEW_APPS, "button in %s went to %d", names[i], w.view);
        press(&w, &t, .1);
        CHECK(w.view == VIEW_HOME, "button on the ring went to %d", w.view);

        world_go(&w, (view_t)(VIEW_FIRST_APP + i), 0, 0);
        world_shake(&w);
        const bool stays = VIEW_FIRST_APP + i == VIEW_BALANCE || VIEW_FIRST_APP + i == VIEW_DRAW
                           || VIEW_FIRST_APP + i == VIEW_FLAPPY;
        CHECK(w.view == (stays ? (view_t)(VIEW_FIRST_APP + i) : VIEW_HOME), "shake in %s: view %d", names[i], w.view);
    }
}

static void test_calc(void)
{
    static const struct { const char *in, *out; } sum[] = {
        { "12+30=", "42" },      { "0=", "0" },          { "2+3*4=", "20" },       /* one after the other */
        { "9-12=", "-3" },       { "7/2=", "3.5" },      { "1/3=", "0.3333333" },
        { "5/0=", "No" },        { "0/0=", "No" },       { "5/0=+3=", "3" },       /* "No" ignores signs */
        { "123456789", "123456789" },                    { "1234567890", "123456789" },
        { "99999*99999=", "9.9998e9" },                  { "999999999*999999999=", "1e18" },
        { "1/999999999=", "1e-9" },                      { "12=5", "5" },
        { "8+=", "8" },          { "8+-2=", "6" },       { "3*3===", "9" },        { "50C7", "7" },
    };
    for (size_t i = 0; i < sizeof sum / sizeof *sum; i++) {
        world_t w = in_app(VIEW_CALC);
        const char *got = keys(&w, sum[i].in);
        CHECK(!strcmp(got, sum[i].out), "%s gave %s, not %s", sum[i].in, got, sum[i].out);
        CHECK(strlen(got) <= CALC_DIGITS, "too long: %s", got);
    }
    /* 0.1 + 0.2 has no point key: make them by division */
    world_t w = in_app(VIEW_CALC);
    keys(&w, "1/10=");
    char tenth[16];
    strcpy(tenth, w.app.calc.s);
    CHECK(!strcmp(tenth, "0.1"), "a tenth is %s", tenth);
    w.app.calc.a = .1;
    w.app.calc.op = CALC_ADD;
    w.app.calc.fresh = false;
    strcpy(w.app.calc.s, "0.2");
    CHECK(!strcmp(keys(&w, "="), "0.3"), "0.1 + 0.2 showed %s", w.app.calc.s);
}

static void test_focus_dial(void)
{
    world_t w = in_app(VIEW_FOCUS);
    const focus_t *f = &w.app.focus;
    world_touch_down(&w, 232, 29, 0);
    CHECK(f->left == 3600, "just left of the top: %.0f", f->left);
    world_touch_move(&w, 233, 29, .02);
    world_touch_move(&w, 240, 29, .04);
    CHECK(f->left == 3600, "crossing the top lost the hour: %.0f", f->left);
    world_touch_move(&w, 211, 30, .06);
    CHECK(f->left == 59 * 60, "back one minute: %.0f", f->left);
    world_touch_up(&w, .08);

    world_touch_down(&w, 233, 29, .1);
    world_touch_move(&w, 232, 29, .12);
    CHECK(f->left == 60, "crossing back gained an hour: %.0f", f->left);
    world_touch_move(&w, 437, 233, .14);
    world_touch_move(&w, 437, 245, .16);   /* just past halfway to 16 */
    CHECK(f->left == 900, "wobble changed 15: %.0f", f->left);
    world_touch_move(&w, 437, 249, .18);
    world_touch_move(&w, 437, 243, .20);
    CHECK(f->left == 960, "wobble changed 16: %.0f", f->left);
    world_touch_move(&w, 233, 240, .22);
    world_touch_up(&w, .24);
    CHECK(f->left == 960 && f->total == 960 && !f->run && !f->rim, "slipped inside: %.0f", f->left);

    for (int i = 1; i <= 60; i++) {
        const float a = TAU_F * i / 60 - TAU_F / 4;
        if (i == 1) world_touch_down(&w, 254, 30, .3);
        else world_touch_move(&w, SCREEN_C + cosf(a) * 204, SCREEN_C + sinf(a) * 204, .3 + i * .016);
        CHECK(f->left == i * 60, "turning to %d gave %.0f", i, f->left);
    }
    world_touch_up(&w, 1.3);

    /* Another whole turn past either stop, then back exactly as far. */
    for (int sign = -1; sign <= 1; sign += 2) {
        const float stop = sign < 0 ? 60 : 3600;
        const double start = sign < 0 ? 2 : 5;
        world_touch_down(&w, sign < 0 ? 233 : 232, 29, start);
        for (int i = 1; i <= 120; i++) {
            const float a = sign * TAU_F * (i <= 60 ? i : 120 - i) / 60 - TAU_F / 4;
            world_touch_move(&w, SCREEN_C + cosf(a) * 204, SCREEN_C + sinf(a) * 204, start + i * .016);
            CHECK(f->left == stop, "past the %.0f s stop at step %d: %.0f", stop, i, f->left);
        }
        world_touch_move(&w, sign < 0 ? 275 : 191, 33, start + 2);
        CHECK(f->left == (sign < 0 ? 120 : 3480), "stuck at %.0f", f->left);
        world_touch_up(&w, start + 2.1);
    }
}

static void test_focus(void)
{
    world_t w = in_app(VIEW_FOCUS);
    focus_t *f = &w.app.focus;
    CHECK(f->left == 1500 && !f->run, "starts at 25 minutes");
    tap(&w, SCREEN_C + 204, SCREEN_C);            /* a quarter round: 15 minutes */
    CHECK(f->left == 900 && f->total == 900 && !f->run, "rim set %.0f", f->left);
    tap(&w, SCREEN_C, SCREEN_C - 204);
    CHECK(f->left == 60, "the top is one minute, not nought: %.0f", f->left);

    world_background(&w, 100, .016f);
    tap(&w, SCREEN_C, 262);
    CHECK(f->run, "tap did not start");
    CHECK(!world_background(&w, 130, 30) && fabsf(f->left - 30) < .01f, "30 s on, %.2f left", f->left);
    tap(&w, SCREEN_C, 262);
    CHECK(!f->run && fabsf(f->left - 30) < .01f, "pause");
    CHECK(!world_background(&w, 500, 1) && fabsf(f->left - 30) < .01f, "a paused timer went on");
    tap(&w, SCREEN_C, 262);
    /* it counts on behind another screen, and while asleep, by the clock and not by frames */
    world_go(&w, VIEW_HOME, 0, 0);
    world_doze(&w);
    CHECK(!world_background(&w, 529, .05f), "early");
    CHECK(world_background(&w, 531, .05f), "did not ask to wake at the end");
    CHECK(!f->run && f->left == 0, "still running");
    CHECK(!world_background(&w, 540, .05f), "rang twice");
    world_wake(&w);
    CHECK(w.view == VIEW_FOCUS && w.nbits > 0, "woke to view %d with %d bits", w.view, w.nbits);
    tap(&w, SCREEN_C, 262);
    CHECK(f->run && fabsf(f->left - 60) < .1f, "tap after the end should start again: %.1f", f->left);
    test_focus_dial();
}

/* the device held at so many degrees: right is to the right, down is towards the bottom edge */
static void hold_at(world_t *w, float right, float down, bool in_hand)
{
    const float x = sinf(right * 3.14159265f / 180), y = sinf(down * 3.14159265f / 180);
    world_set_gravity(w, x, y, sqrtf(1 - x * x - y * y), in_hand);
}

/* ---- from the sensor to the ball: the reading every 10 ms, a frame 60 times a second ---- */

typedef struct { motion_t motion; world_t w; double now, next_read, next_frame; float noise; } rig_t;

/* tilted right by `deg`, run to the next frame; returns where the ball is drawn */
static float rig_frame(rig_t *g, float (*deg)(double), float down)
{
    for (;;) {
        if (g->next_read <= g->next_frame) {
            const float x = sinf(deg(g->next_read) * 3.14159265f / 180), y = sinf(down * 3.14159265f / 180);
            float n[3];     /* near enough to a bell, this many mg either way */
            for (int i = 0; i < 3; i++) n[i] = (frand(-1, 1) + frand(-1, 1) + frand(-1, 1)) * g->noise / 1000;
            /* motion.h: the screen's x is the chip's y */
            motion_feed(&g->motion, y + n[0], x + n[1], sqrtf(1 - x * x - y * y) + n[2], .01f);
            g->next_read += .01;
            continue;
        }
        world_set_gravity(&g->w, g->motion.gravity_x, g->motion.gravity_y, g->motion.face_z, true);
        world_step(&g->w, 1.0f / 60);
        g->next_frame += 1.0 / 60;
        return floorf(g->w.app.bal.x + .5f);
    }
}

static double s_turn;       /* when the tilt begins */
static double s_base;       /* how the device is held, in degrees */

/* A hand held as still as one can: it trembles 8 to 12 times a second by .15 of a degree, and the
   pulse in it rocks it by a quarter of a degree a little more than once a second. */
static float hand_deg(double t)
{
    return (float)(s_base + .15 * sin(t * 6.2832 * (10 + 2 * sin(t))) + .25 * sin(t * 6.2832 * 1.2));
}
static float hand_down(double t) { return (float)(.15 * sin(t * 6.2832 * 9 + 1) + .25 * sin(t * 6.2832 * 1.2 + 2)); }
static float flat_deg(double t) { (void)t; return 0; }
static float held_deg(double t) { (void)t; return 3.3f; }
/* a quick tilt: there in a seventh of a second */
static float swing_deg(double t) { return t < s_turn ? 0 : fminf(10, (float)(t - s_turn) * 70); }
static float lean_deg(double t) { return t < s_turn ? 0 : fminf(8, (float)(t - s_turn)); }

/* like rig_frame, with the other direction moving too */
static void rig_hand(rig_t *g)
{
    for (;;) {
        if (g->next_read <= g->next_frame) {
            const float x = sinf(hand_deg(g->next_read) * 3.14159265f / 180),
                        y = sinf(hand_down(g->next_read) * 3.14159265f / 180);
            float n[3];
            for (int i = 0; i < 3; i++) n[i] = (frand(-1, 1) + frand(-1, 1) + frand(-1, 1)) * g->noise / 1000;
            motion_feed(&g->motion, y + n[0], x + n[1], sqrtf(1 - x * x - y * y) + n[2], .01f);
            g->next_read += .01;
            continue;
        }
        world_set_gravity(&g->w, g->motion.gravity_x, g->motion.gravity_y, g->motion.face_z, true);
        world_step(&g->w, 1.0f / 60);
        g->next_frame += 1.0 / 60;
        return;
    }
}

/* Balance measuring from flat, as if it had been opened lying on a table */
static world_t in_balance(void)
{
    world_t w = in_app(VIEW_BALANCE);
    w.app.bal.starting = false;
    w.app.bal.take = 0;
    return w;
}

static void rig_start(rig_t *g)
{
    memset(g, 0, sizeof *g);
    motion_init(&g->motion);
    g->w = in_balance();
    g->noise = 2.5f;
    g->next_frame = 1.0 / 60;
}

static void test_level_centre(void)
{
    /* Count visible twitches, including a ball that keeps changing by just one pixel. */
    const uint32_t saved = seed;
    const double held = s_base, turn = s_turn;
    static const float angles[] = { .6f, .7f, 2.45f, 8 };
    static rig_t g;
    const balance_t *b = &g.w.app.bal;
    for (int k = 0; k < 4; k++) {
        rig_start(&g);
        seed = 191;
        s_base = angles[k];
        for (int i = 0; i < 180; i++) rig_hand(&g);
        int moved = 0;
        for (int i = 0; i < 900; i++) {
            const float x = floorf(b->x + .5f), y = floorf(b->y + .5f);
            rig_hand(&g);
            moved += x != floorf(b->x + .5f) || y != floorf(b->y + .5f);
        }
        CHECK(moved < 15 && b->shown_tenths > 0, "held at %.2f: %d changes in 15 s, reads %d",
              s_base, moved, b->shown_tenths);
    }
    rig_start(&g);
    seed = 191;
    for (int i = 0; i < 120; i++) rig_frame(&g, flat_deg, 0);
    s_turn = g.next_read;
    for (int i = 0; i < 19; i++) rig_frame(&g, swing_deg, 0);
    CHECK(b->x >= 90, "quick tilt after 19 frames: %.1f", b->x);
    s_base = held;
    s_turn = turn;
    seed = saved;

    world_t w = in_balance();
    b = &w.app.bal;
    hold_at(&w, 0, 0, true);
    run(&w, 1, .016f);
    hold_at(&w, .58f, 0, true);
    run(&w, .2f, .016f);
    CHECK(b->shown_tenths == 6, "still showing zero at %.2f degrees", b->deg);
    hold_at(&w, 10, 0, true);
    run(&w, 1, .016f);
    tap(&w, 150, 150);
    hold_at(&w, 13, 0, true);
    run(&w, .55f, .016f);
    hold_at(&w, 10, 0, true);
    run(&w, .4f, .016f);
    CHECK(!w.app.level_set && b->take > 0, "used readings from before the hand settled");
    run(&w, .8f, .016f);
    CHECK(w.app.level_set && b->deg < .1f && hypotf(b->x, b->y) < .5f, "centre missed by %.2f", b->deg);
    /* a hand that sways by a third of a degree, or by a whole one, still sets it, near its middle */
    for (int k = 0; k < 2; k++) {
        const float sway = k ? .8f : .35f;
        world_t hand = in_balance();
        tap(&hand, 150, 150);
        for (int i = 0; i < 150; i++) {
            const float t = (float)i * .016f;
            hold_at(&hand, 4 + sway * (.6f * sinf(2.5f * t) + .4f * sinf(9.4f * t)), 0, true);
            world_step(&hand, .016f);
        }
        hold_at(&hand, 4, 0, true);
        run(&hand, 1, .016f);
        CHECK(hand.app.level_set && hand.app.bal.deg < sway, "a hand swaying %.2f: set %d, %.2f off", (double)sway,
              hand.app.level_set, (double)hand.app.bal.deg);
    }
    float kept[3];
    memcpy(kept, w.app.level, sizeof kept);
    for (int missing = 0; missing <= 1; missing++) {
        tap(&w, 150, 150);
        for (int i = 0; i < 150; i++) {
            if (missing) world_set_gravity(&w, 0, 0, 0, true);
            else hold_at(&w, i % 2 ? 6 : 12, 0, true);
            world_step(&w, .016f);
        }
        CHECK(b->take <= 0 && b->say == LEVEL_RETRY && b->say_left > 0 &&
              w.app.level_set && !memcmp(kept, w.app.level, sizeof kept), "invalid calibration %d", missing);
    }
}

static void test_level_feel(void)
{
    static rig_t g;
    const balance_t *b = &g.w.app.bal;

    /* in a still hand the ball stays put and the number does not change */
    static const double base[5] = { 0, 1, 2.45, 3.3, 8 };
    double worst_travel = 0, worst_number = 0;
    for (int k = 0; k < 5; k++) {
        s_base = base[k];
        rig_start(&g);
        for (int i = 0; i < 180; i++) rig_hand(&g);
        float x0 = 999, x1 = -999, y0 = 999, y1 = -999;
        int n0 = 9999, n1 = -9999;
        for (int i = 0; i < 900; i++) {
            rig_hand(&g);
            const float x = floorf(b->x + .5f), y = floorf(b->y + .5f);
            x0 = fminf(x0, x), x1 = fmaxf(x1, x), y0 = fminf(y0, y), y1 = fmaxf(y1, y);
            if (b->shown_tenths < n0) n0 = b->shown_tenths;
            if (b->shown_tenths > n1) n1 = b->shown_tenths;
        }
        CHECK(x1 - x0 <= 2 && y1 - y0 <= 2 && n1 - n0 <= 1, "a still hand at %g degrees: %g x %g px, number %d to %d",
              base[k], (double)(x1 - x0), (double)(y1 - y0), n0, n1);
        worst_travel = fmax(worst_travel, fmaxf(x1 - x0, y1 - y0));
        worst_number = fmax(worst_number, n1 - n0);
    }

    /* a quick tilt of 10 degrees: nearly there soon, gliding, hardly past, with no jump */
    double slowest = 0, over = 0, step = 0, kink = 0;
    for (int k = 0; k < 10; k++) {      /* the change falls at every moment of a frame */
        rig_start(&g);
        for (int i = 0; i < 120; i++) rig_frame(&g, flat_deg, 0);
        s_turn = g.next_read + k * .0017;
        const float target = floorf(bal_reach(10) + .5f);
        double got = -1;
        float before = 0, moved = 0;
        for (int i = 0; i < 90; i++) {
            const float x = rig_frame(&g, swing_deg, 0);
            if (got < 0 && x >= target * .9f) got = g.next_frame - 1.0 / 60 - s_turn;
            over = fmax(over, (x - target) / target);
            step = fmax(step, x - before);
            kink = fmax(kink, fabsf((x - before) - moved));
            moved = x - before;
            before = x;
        }
        if (got < 0) got = 99;
        slowest = fmax(slowest, got);
    }
    CHECK(slowest <= .35, "a tilt of 10 degrees is 90%% there after %.0f ms", slowest * 1000);
    CHECK(over <= .03, "it overshoots by %.1f%%", over * 100);
    CHECK(step <= 14 && kink <= 6, "it jumps: %g px in a frame, changing by %g", step, kink);

    /* turned slowly, a degree a second: it follows without sticking or jumping */
    rig_start(&g);
    for (int i = 0; i < 120; i++) rig_frame(&g, flat_deg, 0);
    s_turn = g.next_read;
    float before = 0, back = 0, most = 0;
    int stood = 0, longest = 0;
    for (int i = 0; i < 9 * 60; i++) {
        const float x = rig_frame(&g, lean_deg, 0);
        most = fmaxf(most, x - before);
        back = fmaxf(back, before - x);
        const double t = i / 60.0;
        stood = x == before ? stood + 1 : 0;
        if (t > 2 && t < 8 && stood > longest) longest = stood;
        before = x;
    }
    CHECK(most <= 2 && back <= 1 && longest <= 45, "a slow turn: %g px at once, %g back, stood %d frames",
          (double)most, (double)back, longest);
    CHECK(fabsf(before - floorf(bal_reach(8) + .5f)) <= 2, "a slow turn ended at %g", (double)before);

    /* lying on a table, with the sensor's noise, the ball does not tremble */
    rig_start(&g);
    for (int i = 0; i < 180; i++) rig_frame(&g, held_deg, 2.1f);
    float lo = 999, hi = -999;
    int moves = 0;
    before = rig_frame(&g, held_deg, 2.1f);
    for (int i = 0; i < 600; i++) {
        const float x = rig_frame(&g, held_deg, 2.1f);
        lo = fminf(lo, x), hi = fmaxf(hi, x);
        moves += x != before;
        before = x;
    }
    CHECK(hi - lo <= 2 && moves < 30, "trembles: %g px of travel, %d steps in 10 s", (double)(hi - lo), moves);
    printf("  level: still hand %g px and %g tenths, a quick tilt 90%% in %.0f ms, past it %.1f%%, at most %g px a frame\n",
           worst_travel, worst_number, slowest * 1000, over * 100, step);

    /* within half a degree it settles into the middle and reads 0 */
    world_t w = in_balance();
    hold_at(&w, .35f, .2f, true);
    run(&w, 2, .016f);
    CHECK(fabsf(w.app.bal.x) < .5f && fabsf(w.app.bal.y) < .5f && w.app.bal.shown_tenths == 0, "near level: %.1f %.1f, %d",
          w.app.bal.x, w.app.bal.y, w.app.bal.shown_tenths);
    hold_at(&w, 1, 0, true);
    run(&w, 1, .016f);
    CHECK(w.app.bal.x > 7 && w.app.bal.x < 11 && w.app.bal.shown_tenths == 10, "one degree: %.1f, %d", w.app.bal.x,
          w.app.bal.shown_tenths);

    /* a tap sets the level from after the finger has gone, and the ball glides to the middle */
    w = in_balance();
    hold_at(&w, 10, 0, true);
    run(&w, 1, .016f);
    tap(&w, 100, 100);
    hold_at(&w, 13, 2, true);           /* the tap tips it, for a moment */
    run(&w, .2f, .016f);
    hold_at(&w, 10, 0, true);
    float far = w.app.bal.x, jump = 0;
    for (int i = 0; i < 100; i++) {
        world_step(&w, 1.0f / 60);
        jump = fmaxf(jump, far - w.app.bal.x);
        far = w.app.bal.x;
    }
    CHECK(w.app.level_set && fabsf(w.app.bal.x) < .5f && jump < 14 && w.app.bal.deg < .1f,
          "set level: ball %.1f, jumped %.1f, %.2f degrees off", w.app.bal.x, (double)jump, w.app.bal.deg);
    test_level_centre();
}

/* Opened in a hand, the ball starts in the middle whatever the angle; what was set by hand is not touched */
static void test_balance_opens(void)
{
    static const float at[][2] = { { 35, 0 }, { 60, 20 }, { -20, 50 }, { 0, 0 }, { 3, 0 }, { 80, 0 } };
    for (size_t k = 0; k < sizeof at / sizeof *at; k++)
        for (int hand = 0; hand < 3; hand++) {      /* still; swaying a degree; never settling */
            world_t w = in_app(VIEW_BALANCE);
            const balance_t *b = &w.app.bal;
            const float sway = hand == 0 ? 0 : hand == 1 ? .8f : 7;
            float farthest = 0;
            int i = 0;
            for (; i < 200 && b->starting; i++) {
                const float t = (float)i * .016f;
                hold_at(&w, at[k][0] + sway * (.6f * sinf(2.5f * t) + .4f * sinf(9.4f * t)), at[k][1], true);
                world_step(&w, .016f);
                farthest = fmaxf(farthest, hypotf(b->x, b->y));
            }
            CHECK(!b->starting && i * .016f < (hand ? 2.3f : .95f) && farthest < 3, "opening %d %d took %.2f s, ball %.1f",
                  (int)k, hand, i * .016, (double)farthest);
            hold_at(&w, at[k][0], at[k][1], true);
            run(&w, 1, .016f);
            CHECK(hypotf(b->x, b->y) < (hand == 2 ? BAL_EDGE * .5f : 46), "opened %d %d with the ball %.1f out", (int)k, hand,
                  (double)hypotf(b->x, b->y));
            CHECK(!w.app.level_set && !w.app.level_used, "opening kept a level");
            CHECK(b->own_set == (at[k][0] > 4 || at[k][0] < -4) || hand == 2, "opening %d: from %s", (int)k, b->own_set ? "the hand" : "flat");
            if (hand) continue;
            CHECK(!b->shown_how, "the hint went before it was done");
            run(&w, 2.5f, .016f);
            CHECK(b->shown_how && b->won, "three seconds in the ring");
            const float mine = at[k][0] + (at[k][0] > 50 ? -15 : 15);
            hold_at(&w, mine, at[k][1], true);
            run(&w, 2, .016f);
            CHECK(hypotf(b->x, b->y) > 50 && b->out > 1, "tilted from there: %.1f", (double)b->x);
            tap(&w, 150, 150);
            run(&w, 1.5f, .016f);
            CHECK(w.app.level_set && !b->own_set && hypotf(b->x, b->y) < 1, "a tap then sets it for good");
            world_go(&w, VIEW_HOME, 0, 0);
            run(&w, 1, .016f);
            world_go(&w, VIEW_BALANCE, 0, 0);       /* opened near the level set by hand: that one is used, to the degree */
            hold_at(&w, mine + 2, at[k][1], true);
            run(&w, 2, .016f);
            CHECK(!b->own_set && b->deg > 1.5f && b->deg < 2.5f, "the set level was not used: %.2f", (double)b->deg);
        }
    /* a finger during the opening ends it at once; no reading at all ends it too */
    world_t w = in_app(VIEW_BALANCE);
    hold_at(&w, 40, 0, true);
    run(&w, .4f, .016f);
    world_touch_down(&w, 150, 150, w.now);
    run(&w, .1f, .016f);
    CHECK(!w.app.bal.starting && hypotf(w.app.bal.x, w.app.bal.y) < 46, "a finger while opening");
    w = in_app(VIEW_BALANCE);
    for (int i = 0; i < 150; i++) {
        world_set_gravity(&w, 0, 0, 0, true);
        world_step(&w, .016f);
    }
    CHECK(!w.app.bal.starting && hypotf(w.app.bal.x, w.app.bal.y) < 1, "no reading");
}

static void test_balance(void)
{
    test_balance_opens();
    world_t w = in_balance();
    balance_t *b = &w.app.bal;
    hold_at(&w, 0, 0, true);
    run(&w, 4, .016f);
    CHECK(hypotf(b->x, b->y) < 1 && b->best > 3.5f && b->won, "level: ball at %.1f %.1f, best %.1f", b->x, b->y,
          b->best);
    CHECK(!w.app.level_used, "a level nobody set");

    /* its place follows the original level's scale: far for a small tilt, then ever less */
    static const float deg[7] = { 1, 2, 5, 10, 20, 45, 60 }, px[7] = { 9, 20, 58, 100, 155, BAL_EDGE, BAL_EDGE };
    for (int i = 0; i < 7; i++)
        CHECK(fabsf(bal_reach(deg[i]) - px[i]) < .5f, "%g degrees: %.1f px", (double)deg[i],
              (double)bal_reach(deg[i]));
    float last = 0, was = -1;
    for (float a = .05f; a < 45; a += .05f) {       /* rising all the way, with no kink */
        const float rise = bal_reach(a) - last;
        CHECK(rise >= -.001f && (was < 0 || fabsf(rise - was) < .06f), "a kink or a fall at %.2f: %.3f after %.3f",
              (double)a, (double)rise, (double)was);
        was = rise;
        last = bal_reach(a);
    }
    hold_at(&w, 10, 0, true);
    float farthest = 0;
    for (int i = 0; i < 90; i++) {
        world_step(&w, 1.0f / 60);
        farthest = fmaxf(farthest, b->x);
    }
    const float ten = .51f * BAL_EDGE;
    CHECK(fabsf(b->x - ten) < 2.5f && fabsf(b->y) < 1 && abs(b->shown_tenths - 100) <= 1, "10 degrees: %.1f %.1f, %d",
          b->x, b->y, b->shown_tenths);
    CHECK(farthest < ten * 1.05f, "past it by %.1f px", (double)(farthest - ten));
    hold_at(&w, 0, -50, true);
    run(&w, 1.5f, .016f);
    CHECK(fabsf(b->y + BAL_EDGE) < 2 && fabsf(b->x) < 2, "50 degrees up: %.1f %.1f", b->x, b->y);

    /* a tap: this is level */
    hold_at(&w, 12, 8, true);
    run(&w, 1, .016f);
    tap(&w, 100, 100);
    run(&w, 1.8f, .016f);      /* the finger clears, the reading is taken, the ball glides in */
    CHECK(w.app.level_set && w.app.level_used && b->say == LEVEL_SET && b->say_left > 0, "tap did not set level");
    CHECK(hypotf(b->x, b->y) < 2 && b->deg < .5f, "after the tap: %.1f %.1f, %.1f degrees", b->x, b->y, b->deg);
    hold_at(&w, 22, 8, true);
    run(&w, 1, .016f);
    CHECK(b->x > 90 && fabsf(b->y) < 20, "right of the set level: %.1f %.1f", b->x, b->y);

    /* held still for a second: true level again, and letting go then does not set it */
    hold_at(&w, 12, 8, true);
    run(&w, .5f, .016f);
    world_touch_down(&w, 300, 300, w.now);
    run(&w, 1.2f, .016f);
    CHECK(!w.app.level_set && b->say == LEVEL_RESET, "a held finger did not reset");
    world_touch_up(&w, w.now);
    run(&w, 1, .016f);
    CHECK(!w.app.level_set && w.app.level_used && b->x > 80 && b->y > 50, "after the reset: %.1f %.1f", b->x, b->y);
    /* held for less, then let go: neither */
    world_touch_down(&w, 300, 300, w.now);
    run(&w, .8f, .016f);
    world_touch_up(&w, w.now);
    run(&w, .5f, .016f);
    CHECK(!w.app.level_set && b->take <= 0, "a slow press set the level");

    /* the level is found whichever way it is held: upright, and on its back */
    static const float way[2][3] = { { 0, 1, 0 }, { 0, 0, -1 } };
    for (int i = 0; i < 2; i++) {
        world_set_gravity(&w, way[i][0], way[i][1], way[i][2], true);
        run(&w, 1, .016f);
        tap(&w, 100, 100);
        run(&w, 1, .016f);
        CHECK(b->deg < .5f, "way %d: %.1f degrees after the tap", i, b->deg);
        const float s = sinf(10 * .01745f), c = cosf(10 * .01745f);
        world_set_gravity(&w, s, way[i][1] * c, way[i][2] * c, true);
        run(&w, 1, .016f);
        CHECK(fabsf(b->x - .51f * BAL_EDGE) < 3 && fabsf(b->y) < 3, "way %d, 10 degrees right: %.1f %.1f", i, b->x, b->y);
    }

    /* set level upright, then turned right over: at the edge, not in the middle */
    world_set_gravity(&w, 0, 1, 0, true);
    run(&w, 1, .016f);
    tap(&w, 100, 100);
    run(&w, 1, .016f);
    world_set_gravity(&w, 0, -1, 0, true);
    run(&w, 4, .016f);
    CHECK(b->deg > 179 && hypotf(b->x, b->y) > BAL_EDGE - 3 && !b->won, "upside down: %.1f degrees, ball at %.1f %.1f",
          b->deg, b->x, b->y);
    world_set_gravity(&w, way[1][0], way[1][1], way[1][2], true);
    run(&w, 1, .016f);
    tap(&w, 100, 100);
    run(&w, 5, .016f);

    /* left lying it wins nothing for time, and throws its confetti only once */
    world_go(&w, VIEW_HOME, 0, 0);
    world_go(&w, VIEW_BALANCE, 0, 0);
    const float best = b->best;
    CHECK(best > 3, "best lost on leaving");
    world_set_gravity(&w, way[1][0], way[1][1], way[1][2], false);
    run(&w, 20, .016f);
    CHECK(b->best == best && b->won && w.nbits == 0, "lying still: best %.1f, %d bits", b->best, w.nbits);

    /* kept over a restart, in its own record */
    level_kept_t k;
    world_keep_level(&w, &k);
    world_t again;
    world_init(&again, 0, 7);
    world_restore_level(&again, &k);
    CHECK(again.app.level_set && again.app.level_used && fabsf(again.app.level[2] + 1) < .001f
          && fabsf(again.app.bal.best - best) < .01f, "restore level");
    CHECK(sizeof(kept_t) == 12, "kept_t changed size: everybody's settings would be lost (%zu)", sizeof(kept_t));

    /* a best saved by the older app, before the level had a record of its own */
    kept_t old = { .balance_best_ms = 5000, .bright = 80 }, back;
    world_init(&again, 0, 7);
    world_restore(&again, &old);
    world_keep_level(&again, &k);
    world_keep(&again, &back);
    CHECK(k.best_ms == 5000 && back.balance_best_ms == 5000, "the old best was lost: %u %u", (unsigned)k.best_ms,
          (unsigned)back.balance_best_ms);
    world_go(&again, VIEW_BALANCE, 0, 0);
    CHECK(fabsf(again.app.bal.best - 5) < .01f, "the old best is not shown: %.1f", again.app.bal.best);

    /* older firmware put back for a while, a longer hold there, then this one again */
    old.balance_best_ms = 9000;
    k.best_ms = 5000;
    world_init(&again, 0, 7);
    world_restore(&again, &old);
    world_restore_level(&again, &k);
    CHECK(fabsf(again.app.bal.best - 9) < .01f, "the longer hold was lost: %.1f", again.app.bal.best);
    k.best_ms = 12000;
    world_init(&again, 0, 7);
    world_restore(&again, &old);
    world_restore_level(&again, &k);
    CHECK(fabsf(again.app.bal.best - 12) < .01f, "the record's own best: %.1f", again.app.bal.best);
}

static int inked(const uint8_t *ink, int x, int y) { return ink[y * INK_PX + x] != 0; }

/* the icon under the finger leaves from the size it stood at */
static void test_chosen_icon(void)
{
    world_t w = in_app(VIEW_APPS);
    run(&w, 2, .016f);
    float x, y, u, size;
    world_app_spot(1, &x, &y);
    world_touch_down(&w, x, y, w.now);
    run(&w, .1f, .016f);
    world_icon(&w, 1, &u, &size);
    world_touch_up(&w, w.now);
    CHECK(w.view == VIEW_FIRST_APP + 1 && fabsf(w.icons.from_s[1] - size * 1.2f) < .01f, "from %.2f, stood at %.2f",
          (double)w.icons.from_s[1], (double)size * 1.2);
}

static void test_draw(void)
{
    static uint8_t ink[INK_PX * INK_PX], back[INK_PX * INK_PX], packed[16000];
    memset(ink, 0, sizeof ink);
    world_t w;
    world_init(&w, 0, 7);
    world_set_ink(&w, ink);
    world_go(&w, VIEW_DRAW, 0, 0);
    CHECK(w.app.draw.any, "no sample drawing");
    tap(&w, SCREEN_C - 140, 352);
    CHECK(!w.app.draw.any, "clear");
    int left = 0;
    for (int i = 0; i < INK_PX * INK_PX; i++) left += ink[i] != 0;
    CHECK(!left, "%d pixels left after clear", left);
    tap(&w, SCREEN_C, 404);
    CHECK(!w.app.draw.live && w.app.draw.empty_msg > 0, "woke an empty page");

    /* a fast stroke: two readings far apart still make one unbroken line */
    world_touch_down(&w, 80, 250, w.now);
    world_touch_move(&w, 390, 300, w.now + .016);
    world_touch_up(&w, w.now + .03);
    int gaps = 0;
    for (int i = 0; i <= 300; i++) gaps += !inked(ink, 80 + 310 * i / 300, 250 + 50 * i / 300);
    CHECK(!gaps, "%d gaps in a fast stroke", gaps);

    const size_t n = ink_pack(ink, packed, sizeof packed);
    CHECK(n > 0 && n % 3 == 0, "pack %zu", n);
    memset(back, 7, sizeof back);
    CHECK(ink_unpack(packed, n, back) && !memcmp(ink, back, sizeof ink), "drawing did not come back");
    CHECK(!ink_unpack(packed, n - 1, back) && !inked(back, 80, 250), "a cut-off drawing was taken");
    CHECK(!ink_pack(ink, packed, 6), "packed into too little");
    /* a whole page followed by one more record is not a drawing */
    memset(back, 0, sizeof back);
    const size_t blank = ink_pack(back, packed, sizeof packed);
    memset(packed + blank, 0, 3);
    CHECK(blank == 12 && ink_unpack(packed, blank, back) && !ink_unpack(packed, blank + 3, back),
          "a record too many was taken (%zu)", blank);

    world_go(&w, VIEW_HOME, 0, 0);
    world_go(&w, VIEW_DRAW, 0, 0);
    CHECK(inked(ink, 80, 250) && inked(ink, 390, 300), "drawing lost on leaving");
    tap(&w, SCREEN_C, 404);
    CHECK(w.app.draw.live, "did not wake");
    CHECK(w.app.draw.bx >= 0 && w.app.draw.by >= 0 && w.app.draw.bx + w.app.draw.bw <= INK_PX
          && w.app.draw.by + w.app.draw.bh <= INK_PX, "box outside the page");
    tap(&w, SCREEN_C, 410);
    CHECK(!w.app.draw.live, "Draw more");

    /* sleeping and waking leaves the page as it was, cleared included */
    tap(&w, SCREEN_C - 140, 352);
    const uint32_t unkept = w.app.ink.left_at;
    CHECK(w.app.ink.edits > unkept, "nothing new to keep (%u)", (unsigned)unkept);
    world_doze(&w);
    CHECK(w.view == VIEW_HOME && w.dozing, "did not doze from Draw");
    world_wake(&w);
    /* the request to keep it outlasts a doze that is over at once */
    CHECK(w.app.ink.left_at == w.app.ink.edits, "a short doze was not noted (%u of %u)",
          (unsigned)w.app.ink.left_at, (unsigned)w.app.ink.edits);
    CHECK(w.view == VIEW_DRAW && !w.app.draw.any && !inked(ink, 233, 218), "waking changed the page");

    /* a cleared page stays cleared, on coming back and after a restart */
    world_go(&w, VIEW_HOME, 0, 0);
    world_go(&w, VIEW_DRAW, 0, 0);
    CHECK(!w.app.draw.any && !inked(ink, 233, 218), "the sample came back over a cleared page");
    const size_t cleared = ink_pack(ink, packed, sizeof packed);
    world_t again;
    world_init(&again, 0, 7);
    world_set_ink(&again, ink);
    CHECK(cleared && world_load_ink(&again, packed, cleared), "a cleared page was not kept");
    world_go(&again, VIEW_DRAW, 0, 0);
    CHECK(!again.app.draw.any && !inked(ink, 233, 218), "the sample came back after a restart");
    CHECK(!world_load_ink(&again, packed, cleared - 1), "a cut-off page was loaded");

    /* saving: what gets written is the page as it was left */
    static uint8_t copy[INK_PX * INK_PX], one[16000], two[16000];
    world_set_ink_copy(&w, copy);
    ink_keep_t k = { .taken = w.app.ink.edits, .held = one, .spare = two };
    world_go(&w, VIEW_HOME, 0, 0);
    CHECK(ink_take(&k, &w.app.ink, sizeof one) && !ink_write_due(&k, 0), "nothing new, yet written");
    world_go(&w, VIEW_DRAW, 0, 0);
    world_touch_down(&w, 80, 250, w.now);
    world_touch_up(&w, w.now + .03);
    CHECK(ink_take(&k, &w.app.ink, sizeof one) && !ink_write_due(&k, 0), "taken before Draw was left");
    world_go(&w, VIEW_HOME, 0, 0);
    world_go(&w, VIEW_DRAW, 0, 0);
    tap(&w, SCREEN_C - 140, 352);       /* cleared before the saving task has looked */
    CHECK(ink_take(&k, &w.app.ink, sizeof one) && ink_write_due(&k, 1000), "not taken after leaving");
    CHECK(ink_unpack(k.held, k.len, back) && inked(back, 80, 250), "a later edit got into the page that was left");
    const size_t first = k.len;
    ink_wrote(&k, false, 1000);
    CHECK(ink_take(&k, &w.app.ink, sizeof one) && k.len == first, "the waiting page was replaced");
    CHECK(!ink_write_due(&k, INK_RETRY_US) && ink_write_due(&k, 1000 + INK_RETRY_US), "retry time");
    CHECK(ink_unpack(k.held, k.len, back) && inked(back, 80, 250), "the retry lost the page that was left");
    /* a newer page that does not fit leaves the waiting one alone */
    world_go(&w, VIEW_HOME, 0, 0);
    CHECK(!ink_take(&k, &w.app.ink, 2) && k.len == first, "the waiting page was dropped");
    CHECK(ink_unpack(k.held, k.len, back) && inked(back, 80, 250), "the waiting page was overwritten");
    /* leaving again takes the new page, and it does not wait out the old failure */
    world_go(&w, VIEW_DRAW, 0, 0);
    world_touch_down(&w, 300, 250, w.now);
    world_touch_up(&w, w.now + .03);
    world_go(&w, VIEW_HOME, 0, 0);
    CHECK(ink_take(&k, &w.app.ink, sizeof one) && ink_write_due(&k, 2000), "waited for the old retry");
    CHECK(ink_unpack(k.held, k.len, back) && inked(back, 300, 250) && !inked(back, 80, 250), "the newer page was not taken");
    ink_wrote(&k, true, 2000);
    CHECK(!ink_write_due(&k, INT64_MAX), "written twice");
    /* with nowhere to copy the page as it is left, the live one is never packed in its place */
    world_set_ink_copy(&w, NULL);
    world_go(&w, VIEW_DRAW, 0, 0);
    world_touch_down(&w, 320, 200, w.now);
    world_touch_up(&w, w.now + .03);
    world_go(&w, VIEW_HOME, 0, 0);
    CHECK(ink_take(&k, &w.app.ink, sizeof one) && !ink_write_due(&k, INT64_MAX), "the live page was packed");
}

static int bubbles_left(const bubbles_t *bb)
{
    int left = 0;
    for (int i = 0; i < bb->n; i++) left += !bb->b[i].gone;
    return left;
}

static void test_bubbles(void)
{
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
    static render_t r;
    world_t w = in_app(VIEW_BUBBLES);
    bubbles_t *bb = &w.app.bubbles;
    CHECK(bb->n > 30 && bb->n <= BUBBLE_MAX, "%d bubbles", bb->n);
    w.wipe_at = -9;
    render_init(&r, fb, bg);
    render_frame(&r, &w);

    /* a finger going 100 pixels a frame misses none: one pass along each row */
    for (int row = -3; row <= 3; row++) {
        const float y = SCREEN_C + row * 56;
        world_touch_down(&w, 20, y, w.now);
        for (float x = 120; x <= 520; x += 100) {
            world_touch_move(&w, x > 446 ? 446 : x, y, w.now);
            world_step(&w, 1.0f / 60);
            render_frame(&r, &w);
        }
        world_touch_up(&w, w.now);
    }
    CHECK(!bubbles_left(bb), "%d of %d not popped by fast swipes", bubbles_left(bb), bb->n);
    CHECK(!r.dropped, "the drawing list filled up (%u dropped)", (unsigned)r.dropped);

    /* the new sheet comes in a wave, a little at a time, and all of it */
    double most = 0;
    int frames_coming = 0;
    for (int i = 0; i < 180; i++) {
        world_step(&w, 1.0f / 60);
        render_frame(&r, &w);
        frames_coming += bb->coming;
        double a = 0;
        for (int j = 0; j < r.nrects; j++)
            a += (double)(r.rects[j].x1 - r.rects[j].x0 + 1) * (r.rects[j].y1 - r.rects[j].y0 + 1);
        if (a > most) most = a;
    }
    CHECK(bubbles_left(bb) == bb->n, "the sheet did not refill: %d of %d", bubbles_left(bb), bb->n);
    CHECK(frames_coming > 12 && frames_coming < 30, "the wave took %d frames", frames_coming);
    CHECK(most / (SCREEN_PX * SCREEN_PX) <= .24, "a frame of the new sheet sent %.0f%%",
          100 * most / (SCREEN_PX * SCREEN_PX));
    printf("  new sheet of bubbles: at most %.0f%% of the screen in a frame\n", 100 * most / (SCREEN_PX * SCREEN_PX));

    /* popped one by one, every one shows as popped and the sheet comes back */
    for (int i = 0; i < bb->n; i++) {
        tap(&w, bb->b[i].x, bb->b[i].y);
        render_frame(&r, &w);
        CHECK(bb->b[i].gone, "bubble %d not popped", i);
    }
    CHECK(!r.dropped, "the drawing list filled up (%u dropped)", (unsigned)r.dropped);
    static uint16_t fb2[SCREEN_PX * SCREEN_PX], bg2[SCREEN_PX * SCREEN_PX];
    static render_t full;
    render_init(&full, fb2, bg2);
    render_frame(&full, &w);
    int rings = 0;      /* the ring left by a popped bubble, at its left edge */
    for (int i = 0; i < bb->n; i++) rings += fb2[bb->b[i].y * SCREEN_PX + bb->b[i].x - 23] != fb2[bb->b[i].y * SCREEN_PX + bb->b[i].x];
    CHECK(rings == bb->n, "%d of %d popped bubbles show", rings, bb->n);

    /* most of the sheet popped: the bubbles left are all still drawn */
    static uint16_t fb3[SCREEN_PX * SCREEN_PX], bg3[SCREEN_PX * SCREEN_PX];
    static render_t part;
    run(&w, 4, .016f);
    CHECK(bubbles_left(bb) == bb->n, "no new sheet to pop");
    for (int i = 0; i < bb->n - 5; i++) tap(&w, bb->b[i].x, bb->b[i].y);
    w.wipe_at = -9;
    render_init(&part, fb3, bg3);
    render_frame(&part, &w);
    CHECK(!part.dropped, "the drawing list filled up (%u dropped)", (unsigned)part.dropped);
    for (int i = bb->n - 5; i < bb->n; i++) {
        const int at = bb->b[i].y * SCREEN_PX + bb->b[i].x;
        CHECK(!bb->b[i].gone && fb3[at] != fb2[at], "bubble %d vanished", i);
    }

    /* a Brick too small to have a size is left out */
    const int before = part.nops[part.cur];
    render_add_brick(&part, 100, 100, .001f, 0, 0, 0, FACE_OPEN, 0, 0, 0);
    CHECK(part.nops[part.cur] == before, "a Brick of no size was drawn");
}

static void turn_finger(world_t *w, float degrees, float radius)
{
    const float a = degrees * 3.14159265f / 180;
    world_touch_move(w, SCREEN_C + cosf(a) * radius, SCREEN_C + sinf(a) * radius, w->now);
}

static float turned_to(float a, float b)
{
    float d = a - b;
    while (d > 3.14159265f) d -= 6.2831853f;
    while (d < -3.14159265f) d += 6.2831853f;
    return d * 180 / 3.14159265f;
}

/* one flick: from an angle, at so many degrees a second, for a tenth of a second */
static void flick(world_t *w, float from, float speed)
{
    world_touch_down(w, SCREEN_C + cosf(from * .01745329f) * 150, SCREEN_C + sinf(from * .01745329f) * 150, w->now);
    for (int i = 1; i <= 6; i++) {
        world_step(w, 1.0f / 60);
        turn_finger(w, from + speed * i / 60, 150);
    }
    world_touch_up(w, w->now);
}

static void test_spinner(void)
{
    world_t w = in_app(VIEW_SPINNER);
    spinner_t *s = &w.app.spin;

    /* it turns exactly with the finger, across the half-turn line too */
    world_touch_down(&w, SCREEN_C + cosf(150 * .01745329f) * 150, SCREEN_C + sinf(150 * .01745329f) * 150, w.now);
    const float from = s->a;
    for (int a = 160; a <= 230; a += 10) {
        world_step(&w, .03f);
        turn_finger(&w, (float)a, 150);
    }
    CHECK(fabsf(turned_to(s->a, from) - 80) < .1f, "finger turned 80 degrees, spinner %.2f", turned_to(s->a, from));
    CHECK(world_busy(&w) == false, "held still by a finger is not spinning");
    run(&w, .3f, .016f);
    world_touch_up(&w, w.now);
    CHECK(s->v == 0, "held still before letting go, yet it went on at %.1f", s->v);

    /* a flick keeps its speed, and rpm is right: 1,800 degrees a second is 300 turns a minute */
    flick(&w, 0, 1800);
    CHECK(fabsf(s->v - 31.416f) < .7f && fabsf(spin_rpm(s) - 300) < 7, "flick: %.2f rad/s, %.0f rpm", s->v, spin_rpm(s));
    CHECK(world_busy(&w), "a spinning spinner is in use");
    /* another adds to it; a flick the other way replaces it */
    const float one = s->v;
    flick(&w, 90, 1800);
    CHECK(s->v > one * 1.8f, "flicks did not add up: %.1f then %.1f", one, s->v);
    flick(&w, 0, -900);
    CHECK(fabsf(s->v + 15.7f) < .5f, "backwards flick: %.1f", s->v);
    for (int i = 0; i < 12; i++) flick(&w, 0, -3000);
    CHECK(fabsf(s->v) <= 157.09f && spin_rpm(s) <= 1500.1f && spin_rpm(s) > 1400, "limit: %.0f rpm", spin_rpm(s));

    /* a touch that does not move brakes it softly */
    const float fast = fabsf(s->v);
    world_touch_down(&w, SCREEN_C + 150, SCREEN_C, w.now);
    run(&w, .5f, .016f);
    CHECK(fabsf(s->v) < fast * .4f && fabsf(s->v) > fast * .1f, "brake: %.1f to %.1f", fast, s->v);
    world_touch_up(&w, w.now);

    /* a strong flick runs most of a minute and slows to a stop without a jolt */
    s->v = 0;
    flick(&w, 0, 1600);
    float last = fabsf(s->v), jolt = 0, seconds = 0;
    while (s->v != 0 && seconds < 200) {
        world_step(&w, .016f);
        seconds += .016f;
        jolt = fmaxf(jolt, last - fabsf(s->v));
        CHECK(fabsf(s->v) <= last, "sped up by itself");
        last = fabsf(s->v);
    }
    CHECK(seconds > 40 && seconds < 65, "a strong flick ran %.0f s", seconds);
    CHECK(jolt < .04f, "a sudden step of %.3f rad/s", jolt);
    CHECK(s->dizzy > 0, "no dizziness after a long spin");
    CHECK(!world_busy(&w), "stopped, yet in use");

    /* the same picture after exactly one third of a turn */
    static uint16_t fb[2][SCREEN_PX * SCREEN_PX], bg[2][SCREEN_PX * SCREEN_PX];
    static render_t r[2];
    w.wipe_at = -9;
    s->dizzy = 0;
    for (int i = 0; i < 2; i++) {
        s->a = .7f + (float)i * 6.2831853f / 3;
        render_init(&r[i], fb[i], bg[i]);
        render_frame(&r[i], &w);
    }
    CHECK(!memcmp(fb[0], fb[1], sizeof fb[0]), "a third of a turn on it looks different");

    /* turning, only what it covers is sent, and drawn piece by piece it is the same */
    s->v = 8;
    double most = 0;
    for (int i = 0; i < 120; i++) {
        world_step(&w, 1.0f / 60);
        render_frame(&r[0], &w);
        double a = 0;
        for (int j = 0; j < r[0].nrects; j++)
            a += (double)(r[0].rects[j].x1 - r[0].rects[j].x0 + 1) * (r[0].rects[j].y1 - r[0].rects[j].y0 + 1);
        if (a > most) most = a;
        if (i % 9 == 0) {
            render_init(&r[1], fb[1], bg[1]);
            render_frame(&r[1], &w);
            int n = 0;
            for (int p = 0; p < SCREEN_PX * SCREEN_PX; p++) {
                const float dx = p % SCREEN_PX + .5f - SCREEN_C, dy = p / SCREEN_PX + .5f - SCREEN_C;
                n += fb[0][p] != fb[1][p] && dx * dx + dy * dy <= 235.8f * 235.8f;
            }
            CHECK(!n, "frame %d: %d pixels differ from a full redraw", i, n);
        }
    }
    /* Every fade step, changing either the palette or the strength, on and off a narrow strip.
       At radius 48 only the arms reach the first ring, never the weights. */
    const float share = asinf(28.0f / 48) * 3 / (TAU_F / 2);
    const rect_t all = { 0, 0, SCREEN_PX - 1, SCREEN_PX - 1 };
    for (int step = 1; step <= 12; step++) {
        for (int j = 0; j < BRICK_COLORS; j++) {
            render_op_t op = render_op_new(OP_BLUR, 0, step / 12.0f);
            op.color = (step & 1) ? j : BRICK_COLORS - 1 - j;
            memset(fb, 0, sizeof fb);
            apps_paint(&r[0], fb[0], &op, all);
            for (int x = 0; x < SCREEN_PX; x += 19) {
                rect_t piece = { x, 0, x + 18 < SCREEN_PX ? x + 18 : SCREEN_PX - 1, SCREEN_PX - 1 };
                apps_paint(&r[1], fb[1], &op, piece);
            }
            uint16_t expected = 0;
            blend(&expected, rgb565(BRICK_PAL[op.color][3]), (int)(op.alpha * share));
            CHECK(fb[0][SCREEN_C * SCREEN_PX + SCREEN_C + 48] == expected, "stale blur %d/%d", step, j);
            CHECK(!memcmp(fb[0], fb[1], sizeof fb[0]), "split blur %d/%d", step, j);
        }
    }
    printf("  spinner turning: at most %.0f%% of the screen in a frame\n", 100 * most / (SCREEN_PX * SCREEN_PX));
    CHECK(!r[0].dropped, "the drawing list filled up");
}

static void test_bubbles_and_controls(void)
{
    test_bubbles();
    test_spinner();

    /* what was saved stays saved, the gone Pet app's numbers included */
    world_t w = in_app(VIEW_HOME);
    kept_t k;
    w.app.ctl.bright = 40;
    w.app.ctl.volume = 0;
    w.app.ctl.quiet = true;
    w.app.ctl.up_votes = -3;
    world_keep(&w, &k);
    k.pet[0] = 11, k.pet[1] = 22, k.pet[2] = 33;
    world_t again;
    world_init(&again, 0, 7);
    world_restore(&again, &k);
    CHECK(again.app.ctl.bright == 40 && again.app.ctl.volume == 0 && again.app.ctl.quiet
          && again.app.ctl.up_votes == -3, "restore");
    kept_t back;
    world_keep(&again, &back);
    CHECK(back.pet[0] == 11 && back.pet[1] == 22 && back.pet[2] == 33, "the old Pet numbers were lost");
    memset(&k, 0, sizeof k);
    world_init(&again, 0, 7);
    world_restore(&again, &k);
    CHECK(again.app.ctl.bright == 95, "nothing saved must mean the usual");

    w = in_app(VIEW_CONTROLS);
    controls_t *c = &w.app.ctl;
    world_touch_down(&w, 40, 233, 0);
    world_touch_move(&w, 40, 460, .1);
    CHECK(c->bright == 25, "lowest light is %d", c->bright);
    world_touch_move(&w, 40, 0, .2);
    CHECK(c->bright == 100, "highest light is %d", c->bright);
    world_touch_up(&w, .3);
    CHECK(w.view == VIEW_CONTROLS, "a slide on the edge closed the controls");
    world_touch_down(&w, 430, 233, 1);
    world_touch_move(&w, 430, 420, 1.1);
    world_touch_up(&w, 1.2);
    CHECK(c->volume == 0, "volume %d", c->volume);
    tap(&w, SCREEN_C, CONTROLS_QUIET_Y);
    CHECK(c->quiet, "quiet");
    tap(&w, SCREEN_C, CONTROLS_LINK_Y);
    CHECK(w.view == VIEW_CONTROLS, "no Wi-Fi, no link pill");
    world_touch_down(&w, SCREEN_C, 380, 2);
    world_touch_move(&w, SCREEN_C, 200, 2.1);
    world_touch_up(&w, 2.2);
    CHECK(w.view == VIEW_HOME, "swipe up did not close");

    w = in_app(VIEW_MUSIC);
    music_pause();
    music_select(0);
    tap(&w, SCREEN_C + 92, 358);
    CHECK(music_track() == 1 && !music_playing(), "next while paused: %d", music_track());
    tap(&w, SCREEN_C - 92, 358);
    tap(&w, SCREEN_C - 92, 358);
    CHECK(music_track() == 2, "back past the first: %d", music_track());
    tap(&w, SCREEN_C, 358);
    CHECK(music_playing(), "play");
    world_go(&w, VIEW_HOME, 0, 0);
    CHECK(music_playing(), "music stopped on leaving");
    world_go(&w, VIEW_MUSIC, 0, 0);
    tap(&w, SCREEN_C, 358);
    CHECK(!music_playing(), "pause");
}

/* a finger from (x, y) going by (dx, dy) in so many seconds; lifted at the end */
static void swipe_by(world_t *w, float x, float y, float dx, float dy, float seconds)
{
    const int n = (int)(seconds / .016f + .5f);
    world_touch_down(w, x, y, w->now);
    for (int i = 1; i <= n; i++) {
        world_step(w, .016f);
        world_touch_move(w, x + dx * i / n, y + dy * i / n, w->now);
    }
    world_touch_up(w, w->now);
    world_step(w, .016f);
}

/* A swipe up from the bottom edge leaves every app and does nothing else in it. */
static void test_leave_by_swipe(void)
{
    for (int v = VIEW_FIRST_APP; v < VIEW_FIRST_APP + APP_COUNT; v++) {
        for (int x = 173; x <= 293; x += 30) {
            for (int slant = -80; slant <= 80; slant += 40) {
                world_t w = in_app((view_t)v);
                swipe_by(&w, x, 440, slant, -180, .25f);
                CHECK(w.view == VIEW_APPS, "app %d: a swipe from %d by %d stayed", v, x, slant);
                CHECK(!w.p.on, "app %d: the finger acts on the menu", v);
            }
        }
        world_t w = in_app((view_t)v);
        swipe_by(&w, SCREEN_C, 455, 0, v == VIEW_FLAPPY ? -180 : -80, .1f);
        CHECK(w.view == VIEW_APPS, "app %d: a short quick one stayed", v);
        w = in_app((view_t)v);
        swipe_by(&w, SCREEN_C, 450, 0, -180, 1.4f);
        CHECK(w.view == VIEW_APPS, "app %d: a slow one stayed", v);

        w = in_app((view_t)v);
        swipe_by(&w, SCREEN_C, 440, 0, -100, .8f);
        CHECK(w.view == (view_t)v, "app %d: left by a half-hearted one", v);
        w = in_app((view_t)v);
        /* a stroke that starts inside, even just above the edge, is the app's however far it goes */
        for (int y = 380; y <= 424; y += 11) {
            swipe_by(&w, SCREEN_C, y, 10, -250, .2f);
            CHECK(w.view == (view_t)v, "app %d: left by a swipe from %d", v, y);
            w = in_app((view_t)v);
        }
        w = in_app((view_t)v);
        swipe_by(&w, 173, 425, 130, -20, .25f);
        CHECK(w.view == (view_t)v, "app %d: left by a sideways one", v);
        w = in_app((view_t)v);
        tap(&w, SCREEN_C, 440);
        CHECK(w.view == (view_t)v, "app %d: left by a tap", v);
        w = in_app((view_t)v);
        swipe_by(&w, SCREEN_C, 20, 0, 420, .3f);
        CHECK(w.view == (view_t)v, "app %d: left by a swipe down", v);
    }

    /* what the app would have made of the finger */
    world_t w = in_app(VIEW_FOCUS);
    swipe_by(&w, 260, 440, 0, -160, .25f);
    CHECK(w.app.focus.left == 1500 && !w.app.focus.run, "leaving set the timer to %.0f", w.app.focus.left);
    w = in_app(VIEW_FOCUS);
    swipe_by(&w, 260, 440, 0, -60, .5f);
    CHECK(w.app.focus.left == 1500, "half a swipe set the timer to %.0f", w.app.focus.left);
    w = in_app(VIEW_CALC);
    swipe_by(&w, 195, 440, 0, -170, .25f);
    CHECK(!strcmp(w.app.calc.s, "0") && w.view == VIEW_APPS, "leaving pressed a key: %s", w.app.calc.s);
    w = in_app(VIEW_SPINNER);
    swipe_by(&w, 300, 430, 0, -170, .2f);
    CHECK(w.app.spin.v == 0, "leaving turned the spinner");

    /* a finger that has stopped is no flick, however fast it got there */
    w = in_app(VIEW_FOCUS);
    world_touch_down(&w, SCREEN_C, 450, w.now);
    for (int i = 1; i <= 5; i++) world_touch_move(&w, SCREEN_C, 450 - i * 20, w.now + i * .016);
    world_touch_up(&w, w.now + 1.1);
    CHECK(w.view == VIEW_FOCUS, "a stopped finger left the app");

    /* the side button held while a swipe from the edge is under way: the app never had that finger */
    w = in_app(VIEW_CALC);
    world_button(&w, false, w.now);
    world_touch_down(&w, 195, 440, w.now);
    world_touch_move(&w, 195, 350, w.now + .1);
    world_button(&w, true, w.now + .2);
    world_button(&w, true, w.now + .8);
    CHECK(!strcmp(w.app.calc.s, "0"), "talking pressed a key: %s", w.app.calc.s);

    /* and one that had stopped on the spinner does not fling it when the button is held */
    w = in_app(VIEW_SPINNER);
    world_button(&w, false, w.now);
    world_touch_down(&w, SCREEN_C + 120, SCREEN_C, w.now);
    for (int i = 1; i <= 8; i++) {
        const float a = i * TAU_F / 60;
        world_touch_move(&w, SCREEN_C + cosf(a) * 120, SCREEN_C + sinf(a) * 120, w.now + i * .016);
    }
    world_button(&w, true, w.now + .7);
    world_button(&w, true, w.now + 1.3);
    CHECK(w.app.spin.v == 0, "a stopped finger flung the spinner: %.1f", w.app.spin.v);

    /* the flying game: quick strokes up from "Tap to fly", and sloppy taps at the very edge in flight */
    for (int x = 133; x <= 333; x += 20)
        for (int y = 375; y <= 415; y += 5) {
            w = in_app(VIEW_FLAPPY);
            swipe_by(&w, x, y, 15, -160, .12f);
            CHECK(w.view == VIEW_FLAPPY && w.game.run, "a stroke up from %d,%d left the game", x, y);
        }
    for (int far = 20; far <= 140; far += 20) {
        w = in_app(VIEW_FLAPPY);
        tap(&w, SCREEN_C, 300);
        swipe_by(&w, SCREEN_C, 452, 0, -far, .08f);
        CHECK(w.view == VIEW_FLAPPY, "%d px in flight left the game", far);
    }
    w = in_app(VIEW_FLAPPY);
    tap(&w, SCREEN_C, 300);
    swipe_by(&w, SCREEN_C, 452, 0, -230, .25f);
    CHECK(w.view == VIEW_APPS, "a long swipe did not leave the game");

    /* and the edge still is the app's for a tap, a hold and a sideways drag */
    w = in_app(VIEW_FOCUS);
    tap(&w, SCREEN_C, SCREEN_C + 204);
    CHECK(w.app.focus.left == 1800, "a tap at the bottom of the rim: %.0f", w.app.focus.left);
    w = in_app(VIEW_FOCUS);
    world_touch_down(&w, SCREEN_C, SCREEN_C + 204, w.now);
    for (int i = 0; i < 30; i++) world_step(&w, .016f);
    CHECK(w.app.focus.left == 1800 && w.app.focus.rim, "a hold there: %.0f", w.app.focus.left);
    world_touch_move(&w, SCREEN_C, SCREEN_C + 60, w.now);
    CHECK(w.view == VIEW_FOCUS, "a finger that is the app's left it");
    w = in_app(VIEW_FOCUS);
    world_touch_down(&w, SCREEN_C, SCREEN_C + 204, w.now);
    for (int i = 1; i <= 90; i++) {      /* round the rim from the bottom to the left, a quarter turn */
        const float a = TAU_F / 4 + i * TAU_F / 360;
        world_step(&w, .016f);
        world_touch_move(&w, SCREEN_C + cosf(a) * 204, SCREEN_C + sinf(a) * 204, w.now);
    }
    CHECK(w.view == VIEW_FOCUS && fabsf(w.app.focus.left - 2700) <= 60, "round the rim: %.0f", w.app.focus.left);

    /* home is as it was: the same finger there opens the menu on lifting, and throws a Brick it is on */
    world_init(&w, 0, 7);
    world_touch_down(&w, SCREEN_C, 440, w.now);
    world_touch_move(&w, SCREEN_C, 300, w.now + .1);
    CHECK(w.view == VIEW_HOME && w.p.edge == EDGE_NONE, "home");
    world_touch_up(&w, w.now + .11);
    CHECK(w.view == VIEW_APPS, "home's own swipe up");
}

static void test_face_and_light(void)
{
    power_t p;
    power_init(&p);
    CHECK(!power_face(&p, 5000, -1, 0) && !p.face_down, "off until it knows which way is up");
    CHECK(!power_face(&p, 900, -1, 1), "too soon");
    CHECK(power_face(&p, 200, -1, 1) == 1 && p.face_down, "face down");
    CHECK(!power_face(&p, 2000, -1, 1), "told twice");
    CHECK(power_face(&p, 16, 1, 1) == -1 && !p.face_down, "turned back");
    CHECK(!power_face(&p, 5000, -.5f, 1), "leaning is not face down");
    CHECK(power_face(&p, 2000, 1, -1) == 1, "the other way up");

    power_init(&p);
    power_sleep_now(&p);
    CHECK(p.state == POWER_FADING, "fading");
    int last = 100, rose = 0;
    bool slept = false;
    for (int i = 0; i < 40; i++) {
        if (power_step(&p, 16, false) == PANEL_SLEEP) slept = true;
        rose += p.brightness > last;
        last = p.brightness;
    }
    CHECK(slept && !rose && p.brightness == 0, "did not fade to sleep");

    /* the chosen light is used awake, and the dim level is never above it */
    power_init(&p);
    p.bright = 40;
    power_step(&p, 16, true);
    CHECK(p.brightness == 40, "awake at %d", p.brightness);
    for (int i = 0; i < 1300; i++) power_step(&p, 16, false);
    CHECK(p.state == POWER_DIMMED && p.brightness == POWER_DIM, "dim at %d", p.brightness);
}
