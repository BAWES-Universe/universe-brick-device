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
    world_init(&w, SCENE_SUNSET, 0, 7);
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

static double s_turn;       /* when the swing or the lean begins */
static float flat_deg(double t) { (void)t; return 0; }
static float held_deg(double t) { (void)t; return 3.3f; }
static float swing_deg(double t) { return t < s_turn ? 0 : 10; }
static float lean_deg(double t) { return t < s_turn ? 0 : fminf(8, (float)(t - s_turn) * 4); }

static void test_level_feel(void)
{
    static rig_t g;
    double worst_swing = 0, worst_lean = 0, over = 0;
    for (int k = 0; k < 10; k++) {      /* the change falls at every moment of a frame */
        memset(&g, 0, sizeof g);
        motion_init(&g.motion);
        g.w = in_app(VIEW_BALANCE);
        g.noise = 2.5f;
        g.next_frame = 1.0 / 60;
        for (int i = 0; i < 60; i++) rig_frame(&g, flat_deg, 0);
        s_turn = g.next_read + k * .0017;
        const double first_read = g.next_read + (k ? .01 : 0);      /* the first reading that sees it */
        const float target = floorf(bal_reach(10) + .5f);
        double got = -1;
        for (int i = 0; i < 40; i++) {
            const float x = rig_frame(&g, swing_deg, 0);
            if (got < 0 && x >= target * .9f) got = g.next_frame - 1.0 / 60;
            over = fmax(over, (x - target) / target);
        }
        CHECK(got >= 0, "a swing never reached the glass");
        if (got - first_read > worst_swing) worst_swing = got - first_read;

        /* a slow lean: how far behind the true angle the ball runs, as time */
        for (int i = 0; i < 90; i++) rig_frame(&g, flat_deg, 0);
        s_turn = g.next_read;
        for (int i = 0; i < 110; i++) {
            const float x = rig_frame(&g, lean_deg, 0);
            const double t = g.next_frame - 1.0 / 60 - s_turn;
            /* the time the true angle last stood where the ball now is */
            float lo = 0, hi = 8;
            for (int n = 0; n < 20; n++) {
                const float mid = (lo + hi) / 2;
                if (bal_reach(mid) < x) lo = mid;
                else hi = mid;
            }
            if (t > .5 && t < 1.9 && t - lo / 4 > worst_lean) worst_lean = t - lo / 4;
        }
    }
    CHECK(worst_swing <= .060, "a swing reaches the glass after %.0f ms", worst_swing * 1000);
    CHECK(over <= .05, "a swing overshoots by %.1f%%", over * 100);
    CHECK(worst_lean <= .130, "a slow lean trails by %.0f ms", worst_lean * 1000);

    /* lying on a table, with the sensor's noise, the ball does not tremble */
    memset(&g, 0, sizeof g);
    motion_init(&g.motion);
    g.w = in_app(VIEW_BALANCE);
    g.noise = 2.5f;
    g.next_frame = 1.0 / 60;
    for (int i = 0; i < 90; i++) rig_frame(&g, held_deg, 2.1f);
    float lo = 999, hi = -999;
    int moves = 0;
    float before = rig_frame(&g, held_deg, 2.1f);
    for (int i = 0; i < 600; i++) {
        const float x = rig_frame(&g, held_deg, 2.1f);
        lo = fminf(lo, x), hi = fmaxf(hi, x);
        moves += x != before;
        before = x;
    }
    CHECK(hi - lo <= 2 && moves < 30, "trembles: %g px of travel, %d steps in 10 s", (double)(hi - lo), moves);
    printf("  level: a swing on the glass in %.0f ms, past it %.1f%%, a slow lean %.0f ms behind, %g px of tremble\n",
           worst_swing * 1000, over * 100, worst_lean * 1000, (double)(hi - lo));
}

static void test_balance(void)
{
    world_t w = in_app(VIEW_BALANCE);
    balance_t *b = &w.app.bal;
    hold_at(&w, 0, 0, true);
    run(&w, 4, .016f);
    CHECK(hypotf(b->x, b->y) < 1 && b->best > 3.5f && b->won, "level: ball at %.1f %.1f, best %.1f", b->x, b->y,
          b->best);
    CHECK(!w.app.level_used, "a level nobody set");

    /* its place follows the original level's scale: far for a small tilt, then ever less */
    static const float deg[6] = { 2, 5, 10, 20, 45, 60 }, share[6] = { .19f, .39f, .61f, .79f, 1, 1 };
    for (int i = 0; i < 6; i++)
        CHECK(fabsf(bal_reach(deg[i]) - share[i] * BAL_EDGE) < .5f, "%g degrees: %.1f px", (double)deg[i],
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
    const float ten = .61f * BAL_EDGE;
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
    run(&w, 1.2f, .016f);
    CHECK(w.app.level_set && w.app.level_used && b->say == LEVEL_SET && b->say_left > 0, "tap did not set level");
    CHECK(hypotf(b->x, b->y) < 2 && b->deg < .5f, "after the tap: %.1f %.1f, %.1f degrees", b->x, b->y, b->deg);
    hold_at(&w, 22, 8, true);
    run(&w, 1, .016f);
    CHECK(b->x > 105 && fabsf(b->y) < 20, "right of the set level: %.1f %.1f", b->x, b->y);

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
        CHECK(fabsf(b->x - .61f * BAL_EDGE) < 3 && fabsf(b->y) < 3, "way %d, 10 degrees right: %.1f %.1f", i, b->x, b->y);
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
    world_init(&again, SCENE_SUNSET, 0, 7);
    world_restore_level(&again, &k);
    CHECK(again.app.level_set && again.app.level_used && fabsf(again.app.level[2] + 1) < .001f
          && fabsf(again.app.bal.best - best) < .01f, "restore level");
    CHECK(sizeof(kept_t) == 12, "kept_t changed size: everybody's settings would be lost (%zu)", sizeof(kept_t));

    /* a best saved by the older app, before the level had a record of its own */
    kept_t old = { .balance_best_ms = 5000, .bright = 80 }, back;
    world_init(&again, SCENE_SUNSET, 0, 7);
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
    world_init(&again, SCENE_SUNSET, 0, 7);
    world_restore(&again, &old);
    world_restore_level(&again, &k);
    CHECK(fabsf(again.app.bal.best - 9) < .01f, "the longer hold was lost: %.1f", again.app.bal.best);
    k.best_ms = 12000;
    world_init(&again, SCENE_SUNSET, 0, 7);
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
    world_init(&w, SCENE_SUNSET, 0, 7);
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
    world_init(&again, SCENE_SUNSET, 0, 7);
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
    render_init(&r, fb, bg, pc_load_scene);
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
    render_init(&full, fb2, bg2, pc_load_scene);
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
    render_init(&part, fb3, bg3, pc_load_scene);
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
        render_init(&r[i], fb[i], bg[i], pc_load_scene);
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
            render_init(&r[1], fb[1], bg[1], pc_load_scene);
            render_frame(&r[1], &w);
            int n = 0;
            for (int p = 0; p < SCREEN_PX * SCREEN_PX; p++) {
                const float dx = p % SCREEN_PX + .5f - SCREEN_C, dy = p / SCREEN_PX + .5f - SCREEN_C;
                n += fb[0][p] != fb[1][p] && dx * dx + dy * dy <= 235.8f * 235.8f;
            }
            CHECK(!n, "frame %d: %d pixels differ from a full redraw", i, n);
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
    world_init(&again, SCENE_SUNSET, 0, 7);
    world_restore(&again, &k);
    CHECK(again.app.ctl.bright == 40 && again.app.ctl.volume == 0 && again.app.ctl.quiet
          && again.app.ctl.up_votes == -3, "restore");
    kept_t back;
    world_keep(&again, &back);
    CHECK(back.pet[0] == 11 && back.pet[1] == 22 && back.pet[2] == 33, "the old Pet numbers were lost");
    memset(&k, 0, sizeof k);
    world_init(&again, SCENE_SUNSET, 0, 7);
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
    for (int i = 1; i <= SCENE_COUNT; i++) {
        tap(&w, SCREEN_C, CONTROLS_SCENE_Y);
        CHECK((int)w.scene == i % SCENE_COUNT && w.view == VIEW_CONTROLS, "scene pill %d: %d", i, w.scene);
    }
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
