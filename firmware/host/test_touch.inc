/* The touch chip's latch, when settings are written, and what counts as moving fast. */

static bool took(touch_latch_t *l, bool down, int x, int y)
{
    const touch_state_t t = touch_latch_take(l);
    return t.down == down && t.x == x && t.y == y;
}

static void test_touch_latch(void)
{
    touch_latch_t l = {0};
    CHECK(took(&l, false, 0, 0) && !touch_latch_waiting(&l), "nothing yet");

    /* a tap that came and went between two looks: the press is seen, then the lift, where it was */
    touch_latch_put(&l, true, 100, 200);
    touch_latch_put(&l, false, 0, 0);
    CHECK(took(&l, true, 100, 200), "the press");
    CHECK(took(&l, false, 100, 200), "the lift");
    CHECK(took(&l, false, 100, 200) && !touch_latch_waiting(&l), "and stays lifted");

    /* press, moves and lift before any look: the press, the latest move, the lift */
    touch_latch_put(&l, true, 10, 10);
    for (int i = 1; i <= 20; i++) touch_latch_put(&l, true, 10 + i, 10);
    touch_latch_put(&l, false, 0, 0);
    CHECK(took(&l, true, 10, 10), "the press, where the finger came down");
    CHECK(took(&l, true, 30, 10), "the latest move");
    CHECK(took(&l, false, 30, 10) && !touch_latch_waiting(&l), "the lift");

    /* a finger being dragged: each look gets where it is now */
    touch_latch_put(&l, true, 50, 50);
    CHECK(took(&l, true, 50, 50), "down");
    touch_latch_put(&l, true, 60, 55);
    touch_latch_put(&l, true, 70, 60);
    CHECK(took(&l, true, 70, 60) && !touch_latch_waiting(&l), "the newest only");
    touch_latch_put(&l, true, 70, 60);
    CHECK(!touch_latch_waiting(&l), "the same place again is nothing new");
    touch_latch_put(&l, false, 0, 0);
    touch_latch_put(&l, false, 0, 0);
    CHECK(took(&l, false, 70, 60) && !touch_latch_waiting(&l), "one lift");

    /* two taps between two looks come out in order */
    touch_latch_put(&l, true, 1, 1);
    touch_latch_put(&l, false, 0, 0);
    touch_latch_put(&l, true, 2, 2);
    touch_latch_put(&l, false, 0, 0);
    CHECK(took(&l, true, 1, 1) && took(&l, false, 1, 1) && took(&l, true, 2, 2) && took(&l, false, 2, 2), "two taps");

    /* far more than it holds: the last thing handed over is still the truth */
    for (int i = 0; i < 40; i++) {
        touch_latch_put(&l, true, i, i);
        touch_latch_put(&l, false, 0, 0);
    }
    touch_state_t last = {0};
    int looks = 0;
    while (touch_latch_waiting(&l) && looks < 100) last = touch_latch_take(&l), looks++;
    CHECK(looks <= TOUCH_LATCH_ROOM && !last.down && last.x == 39, "full: %d looks, ends %d at %d", looks, last.down, last.x);
    for (int i = 0; i < 40; i++) {
        touch_latch_put(&l, true, i, i);
        if (i < 39) touch_latch_put(&l, false, 0, 0);
    }
    while (touch_latch_waiting(&l)) last = touch_latch_take(&l);
    CHECK(last.down && last.x == 39, "full, finger still down: ends %d at %d", last.down, last.x);

    /* a chip that fails: a finger is kept through a bad read or two, and lifted after the third */
    l = (touch_latch_t){0};
    touch_latch_put(&l, true, 5, 6);
    CHECK(took(&l, true, 5, 6), "down");
    touch_latch_fail(&l);
    CHECK(touch_latch_retry(&l), "worth another try");
    touch_latch_fail(&l);
    CHECK(took(&l, true, 5, 6) && touch_latch_retry(&l), "still down after two");
    touch_latch_put(&l, true, 7, 8);
    CHECK(!touch_latch_retry(&l) && took(&l, true, 7, 8), "a good read starts the count again");
    for (int i = 0; i < TOUCH_FAILS_UP; i++) touch_latch_fail(&l);
    CHECK(!touch_latch_retry(&l), "gives up trying");
    CHECK(took(&l, false, 7, 8), "lifted: never stuck down");
    for (int i = 0; i < 50; i++) touch_latch_fail(&l);
    CHECK(!touch_latch_waiting(&l) && !touch_latch_retry(&l), "a dead chip queues nothing and is not hammered");
    /* failing with no finger on it: a few tries, then only when it calls again */
    l = (touch_latch_t){0};
    touch_latch_fail(&l);
    CHECK(touch_latch_retry(&l) && !touch_latch_waiting(&l), "a failed press read is tried again");
    touch_latch_put(&l, true, 9, 9);
    CHECK(took(&l, true, 9, 9), "and the press is not lost");
}

/* The whole way: a tap far shorter than a frame reaches the app through LVGL and the screen's loop. */
static void test_quick_tap_on_lvgl(void)
{
    power_up(61);
    world_go(&pw, VIEW_CALC, SCREEN_C, SCREEN_C);
    pc_run(400);
    touch_latch_t l = {0};
    const int x = SCREEN_C - 114, y = 162;      /* the key 7 */
    touch_latch_put(&l, true, x, y);
    touch_latch_put(&l, false, 0, 0);
    screen_take_lively(&ps);
    for (int i = 0; i < 10; i++) {              /* the board's touch read, once a frame */
        const touch_state_t t = touch_latch_take(&l);
        pc_finger(t.x, t.y, t.down);
        pc_run(16);
    }
    CHECK(!strcmp(pw.app.calc.s, "7"), "the tap did not arrive: \"%s\"", pw.app.calc.s);
    CHECK(screen_take_lively(&ps), "a finger is a reason not to write flash");
    pc_run(3000);
    screen_take_lively(&ps);
    pc_run(500);
    CHECK(!screen_take_lively(&ps), "a calculator left alone is calm");
}

static void test_keep(void)
{
    const int64_t s = 1000000;
    keep_t k = {0};
    CHECK(!keep_due(&k, false, false, 5 * s, 0, false), "nothing waits");
    CHECK(!keep_due(&k, true, true, 10 * s, 0, false), "just changed");
    CHECK(!keep_due(&k, false, true, 11 * s, 0, false), "not put long enough");
    CHECK(keep_due(&k, false, true, 11 * s + s / 2, 0, false), "stayed put and calm: now");
    keep_wrote(&k, true, 11 * s + s / 2);
    CHECK(!keep_due(&k, false, false, 12 * s, 0, false) && !k.since_us, "written");

    /* with something going on it waits, but not for ever */
    CHECK(!keep_due(&k, true, true, 100 * s, 100 * s, false), "changed under a finger");
    for (int t = 101; t < 130; t++)
        CHECK(!keep_due(&k, false, true, t * s, t * s, false), "written under a finger at %d s", t);
    CHECK(keep_due(&k, false, true, 130 * s, 130 * s, false), "not written by 30 s");
    keep_wrote(&k, true, 130 * s);
    /* also when it never stops changing */
    int at = 0;
    for (int t = 200; t < 260 && !at; t++)
        if (keep_due(&k, true, true, t * s, t * s, false)) at = t;
    CHECK(at == 230, "a value that keeps changing was written at %d s, wanted 230", at);
    keep_wrote(&k, true, 230 * s);
    /* calm for a second is enough, once it has stayed put */
    keep_due(&k, true, true, 300 * s, 302 * s, false);
    CHECK(!keep_due(&k, false, true, 302 * s + s / 2, 302 * s, false), "too soon after the finger");
    CHECK(keep_due(&k, false, true, 303 * s, 302 * s, false), "calm: now");
    keep_wrote(&k, true, 303 * s);

    /* the screen going dark writes it at once */
    CHECK(keep_due(&k, true, true, 400 * s, 400 * s, true), "going dark");
    keep_wrote(&k, false, 400 * s);
    CHECK(!keep_due(&k, false, true, 409 * s, 0, true), "a failed write waits");
    CHECK(keep_due(&k, false, true, 410 * s, 0, true), "and is tried again");
    keep_wrote(&k, true, 410 * s);

    /* changed back before it was written: nothing waits, and the clock starts afresh */
    keep_due(&k, true, true, 500 * s, 500 * s, false);
    CHECK(!keep_due(&k, true, false, 520 * s, 520 * s, false) && !k.since_us, "changed back");
    CHECK(!keep_due(&k, true, true, 535 * s, 535 * s, false), "the 30 s count from the new change");
}

static void test_moving_fast(void)
{
    static world_t w;
    world_init(&w, 0, 5);
    for (int i = 0; i < 300; i++) world_step(&w, .016f);
    CHECK(!world_moving_fast(&w), "home at rest");
    w.b.free = true;
    CHECK(world_moving_fast(&w), "thrown");
    w.b.free = false;
    music_play(0);
    CHECK(world_moving_fast(&w), "a song's bars");
    music_pause();
    CHECK(!world_moving_fast(&w), "paused");
    w.view = VIEW_SPINNER;
    CHECK(!world_moving_fast(&w), "a spinner at rest");
    w.app.spin.v = 3;
    CHECK(world_moving_fast(&w), "spinning");
    w.view = VIEW_FLAPPY;
    w.game.run = true;
    CHECK(world_moving_fast(&w), "a game");
    w.game.run = false;
    CHECK(!world_moving_fast(&w), "game over");
    w.view = VIEW_BALANCE;
    w.in_hand = true;
    CHECK(world_moving_fast(&w), "balancing");
    w.view = VIEW_CALC;
    CHECK(!world_moving_fast(&w), "a calculator");
}
