/* The cable and the battery: what the chip says, what the Brick does, and what the screen keeps doing. */

#define PLUGGED (CHARGE_CABLE | CHARGE_BATTERY | CHARGE_CHARGING)
#define FULLY   (CHARGE_CABLE | CHARGE_BATTERY | CHARGE_FULL)

static void test_charge_reading(void)
{
    charge_t c = { 0 };
    /* register 0x00: 0x28 is cable and battery, 0x08 battery alone. 0x01: 0x20 charging, 0x04 done, 0x40 draining */
    CHECK(charge_look(&c, true, 0x08, 0x40, 57) && c.flags == CHARGE_BATTERY && c.percent == 57, "first look %d %d", c.flags, c.percent);
    CHECK(!charge_look(&c, true, 0x28, 0x20, 57) && c.flags == CHARGE_BATTERY, "one look was enough");
    CHECK(charge_look(&c, true, 0x28, 0x20, 58) && c.flags == PLUGGED && c.percent == 58, "plug: %d %d", c.flags, c.percent);
    CHECK(!charge_look(&c, true, 0x28, 0x20, 59) && c.percent == 59, "the level did not follow");
    for (int i = 0; i < 20; i++)        /* a cable that flickers changes nothing */
        CHECK(!charge_look(&c, true, i % 2 ? 0x28 : 0x08, i % 2 ? 0x20 : 0x40, 60), "flicker counted at %d", i);
    CHECK(c.flags == PLUGGED, "flicker left %d", c.flags);
    charge_look(&c, true, 0x28, 0x04, 100);
    CHECK(charge_look(&c, true, 0x28, 0x04, 100) && c.flags == FULLY && c.percent == 100, "full: %d", c.flags);
    charge_look(&c, true, 0x08, 0x40, 100);
    CHECK(charge_look(&c, true, 0x08, 0x40, 100) && c.flags == CHARGE_BATTERY, "unplug: %d", c.flags);
    charge_look(&c, true, 0x20, 0x20, 0);
    CHECK(charge_look(&c, true, 0x20, 0x20, 0) && c.flags == CHARGE_CABLE && c.percent == -1, "no battery: %d %d", c.flags, c.percent);
    charge_look(&c, false, 0x28, 0x20, 50);
    CHECK(charge_look(&c, false, 0x28, 0x20, 50) && !c.flags && c.percent == -1, "no answer: %d %d", c.flags, c.percent);
    CHECK(!charge_look(&c, true, 0x08, 0x40, 200) , "one look was enough");
    CHECK(charge_look(&c, true, 0x08, 0x40, 200) && c.percent == -1, "a level of 200%%: %d", c.percent);
}

static void test_charge_brick(void)
{
    sound_reset();      /* a song left playing by another test would take the rim */
    world_t w = in_app(VIEW_HOME);
    run(&w, 1, .016f);
    world_set_charge(&w, 40, PLUGGED);
    run(&w, .1f, .016f);
    CHECK(w.pose.face != FACE_HAPPY && w.power.react_at < 0, "a cable there at the start was greeted");
    world_set_charge(&w, 40, CHARGE_BATTERY);
    run(&w, .5f, .016f);

    world_set_charge(&w, 40, PLUGGED);
    run(&w, .2f, .016f);
    CHECK(w.pose.face == FACE_OPEN && w.pose.dy == 2, "no glance down: face %d, eyes %d", w.pose.face, w.pose.dy);
    CHECK(w.nbits > 0, "no sparks");
    run(&w, .5f, .016f);
    CHECK(w.pose.face == FACE_HAPPY, "not happy: %d", w.pose.face);
    run(&w, 1.2f, .016f);
    CHECK(w.pose.face == FACE_REST || w.pose.face == FACE_BLINK, "still %d", w.pose.face);

    /* a touch cuts it short and gets the usual answer */
    world_set_charge(&w, 40, CHARGE_BATTERY);
    world_set_charge(&w, 40, PLUGGED);
    run(&w, .1f, .016f);
    world_touch_down(&w, w.b.x, w.b.y - 60, w.now);
    world_step(&w, .016f);
    CHECK(w.pose.face != FACE_HAPPY && w.pose.dy != 2, "the reaction went on under a finger");
    world_touch_up(&w, w.now);
    run(&w, 2, .016f);

    /* full: one hop, five seconds more, then gone */
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
    static render_t r;
    const int bolt_at = 408 * SCREEN_PX + SCREEN_C;
    render_init(&r, fb, bg, pc_load_scene);
    w.wipe_at = -9;
    world_set_charge(&w, 100, FULLY);
    world_step(&w, .016f);
    world_step(&w, .016f);
    CHECK(w.b.vy < -100, "no hop when full: %.0f", (double)w.b.vy);
    run(&w, 4.5f, .016f);
    render_frame(&r, &w);
    const uint16_t mint = fb[bolt_at];
    CHECK(mint == 0x7F59, "no bolt while full (%04x)", mint);
    run(&w, 1.5f, .016f);
    render_frame(&r, &w);
    CHECK(fb[bolt_at] != mint, "the full battery's bolt stayed");

    /* low: heavy eyes, one quiet warning, and no more until it has been charged */
    world_set_charge(&w, 15, CHARGE_BATTERY);
    run(&w, .5f, .016f);
    while (w.pose.face == FACE_BLINK) world_step(&w, .016f);
    CHECK(world_low_battery(&w) && w.pose.face == FACE_HEAVY, "no heavy eyes at 15%%: %d", w.pose.face);
    CHECK(!w.power.warned, "warned at 15%%");
    world_set_charge(&w, 5, CHARGE_BATTERY);
    CHECK(w.power.warned, "no warning at 5%%");
    world_set_charge(&w, 16, CHARGE_BATTERY);
    CHECK(!world_low_battery(&w), "16%% called low");
    world_set_charge(&w, 5, PLUGGED);
    CHECK(!world_low_battery(&w) && !w.power.warned, "charging called low");
}

/* a cable going in while a finger is on an app changes nothing the app does */
static void test_charge_in_apps(void)
{
    for (view_t v = VIEW_APPS; v < VIEW_COUNT; v++) {
        static world_t a, b;
        world_t *both[2] = { &a, &b };
        for (int k = 0; k < 2; k++) {
            world_t *w = both[k];
            static uint8_t pad[2][INK_PX * INK_PX];
            world_init(w, SCENE_SUNSET, 0, 7);
            memset(pad[k], 0, sizeof pad[k]);
            world_set_ink(w, pad[k]);
            world_set_charge(w, 57, CHARGE_BATTERY);
            world_go(w, v, SCREEN_C, SCREEN_C);
            run(w, .5f, .016f);
            world_touch_down(w, 180, 250, w->now);
            for (int i = 0; i < 20; i++) {
                if (i == 8 && k) world_set_charge(w, 57, PLUGGED);
                world_touch_move(w, 180 + i * 5, 250 + i, w->now);
                world_step(w, .016f);
            }
            world_touch_up(w, w->now);
            run(w, .5f, .016f);
        }
        a.app.ink.px = b.app.ink.px = NULL;
        CHECK(a.view == b.view && !memcmp(&a.app, &b.app, sizeof a.app) && !memcmp(&a.game, &b.game, sizeof a.game),
              "%s: the cable changed what the finger did", world_view_name(v));
    }
}

/* the sign is on every screen, and once it has arrived it costs nothing */
static void test_charge_signs(void)
{
    sound_reset();      /* a song left playing by another test would take the rim */
    static uint16_t fb[2][SCREEN_PX * SCREEN_PX], bg[2][SCREEN_PX * SCREEN_PX];
    static render_t r[2];
    for (view_t v = VIEW_HOME; v < VIEW_COUNT; v++) {
        static world_t w[2];
        double sent[2] = { 0 };
        for (int k = 0; k < 2; k++) {
            world_init(&w[k], SCENE_BLACK, 0, 7);
            world_set_charge(&w[k], 57, CHARGE_BATTERY);
            if (v != VIEW_HOME) world_go(&w[k], v, SCREEN_C, SCREEN_C);
            run(&w[k], 1, .016f);
            if (k) world_set_charge(&w[k], 57, PLUGGED);
            run(&w[k], 3, .016f);       /* past the sweep, the sparks and the bolt that shows with it */
            render_init(&r[k], fb[k], bg[k], pc_load_scene);
            render_frame(&r[k], &w[k]);
            for (int f = 0; f < 180; f++) {
                world_step(&w[k], 1.0f / 60);
                render_frame(&r[k], &w[k]);
                for (int i = 0; i < r[k].nrects; i++)
                    sent[k] += (double)(r[k].rects[i].x1 - r[k].rects[i].x0 + 1) * (r[k].rects[i].y1 - r[k].rects[i].y0 + 1);
            }
        }
        int differs = 0;
        for (int y = 380; y < SCREEN_PX; y++)
            for (int x = 0; x < SCREEN_PX; x++) differs += fb[0][y * SCREEN_PX + x] != fb[1][y * SCREEN_PX + x];
        CHECK(differs > 50, "%s: no sign of the cable (%d pixels)", world_view_name(v), differs);
        /* home breathes: a little, a few times a second. Every other screen: not one pixel more. */
        const double more = (sent[1] - sent[0]) / 180 / (SCREEN_PX * SCREEN_PX);
        CHECK(more <= (v == VIEW_HOME ? .02 : .001), "%s: the sign costs %.1f%% of the screen a frame", world_view_name(v), 100 * more);
    }
}

static void test_charge_on_lvgl(void)
{
    /* asleep a short while: the cable wakes it */
    power_up(81);
    board.in.has_battery = true;
    board.in.battery = 50;
    board.in.charge = CHARGE_BATTERY;
    to_sleep();
    board.in.charge = PLUGGED;
    pc_run(1500);
    check_woke("cable");
    CHECK(pw.power.react_at > 0, "woke without greeting the cable");

    /* asleep for more than a minute, not in a hand: it stays dark and silent */
    power_up(82);
    board.in.has_battery = true;
    board.in.battery = 50;
    board.in.charge = CHARGE_BATTERY;
    to_sleep();
    pc_run(61000);
    board.in.charge = PLUGGED;
    pc_run(1500);
    CHECK(ps.power.state == POWER_ASLEEP && board.light == 0, "a long sleeper woke (%s)", power_name(&ps.power));
    /* in a hand it wakes however long it has slept */
    board.in.charge = CHARGE_BATTERY;
    pc_run(200);
    board.in.in_hand = true;
    board.in.charge = PLUGGED;
    pc_run(1500);
    check_woke("cable in a hand");

    /* on its face it stays asleep */
    power_up(83);
    board.in.has_battery = true;
    board.in.battery = 50;
    board.in.charge = CHARGE_BATTERY;
    pw.app.ctl.up_votes = FACE_VOTES_NEEDED;
    board.in.face_z = -1;
    pc_run(FACE_DOWN_AFTER_MS + 2000);
    CHECK(ps.power.state == POWER_ASLEEP && ps.power.face_down, "not asleep on its face (%s)", power_name(&ps.power));
    board.in.charge = PLUGGED;
    board.in.in_hand = true;
    pc_run(1500);
    CHECK(ps.power.state == POWER_ASLEEP && board.light == 0, "woke on its face (%s)", power_name(&ps.power));

    /* a low battery dims the screen a little */
    power_up(84);
    pw.app.ctl.bright = 100;
    board.in.has_battery = true;
    board.in.battery = 10;
    board.in.charge = CHARGE_BATTERY;
    pc_run(300);
    CHECK(board.light == 70, "low: light %d", board.light);
    board.in.charge = PLUGGED;
    pc_run(300);
    CHECK(board.light == 100, "charging: light %d", board.light);
}
