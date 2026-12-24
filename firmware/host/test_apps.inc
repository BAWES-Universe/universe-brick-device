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
    static const char *const names[APP_COUNT] = { "Balance", "Draw", "Music", "Calculator", "Focus", "Pet",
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

static void test_balance(void)
{
    world_t w = in_app(VIEW_BALANCE);
    balance_t *b = &w.app.bal;
    b->x = b->y = 0;
    run(&w, 4, .016f);
    CHECK(hypotf(b->x, b->y) < 1 && b->best > 3.5f, "level: ball at %.1f %.1f, best %.1f", b->x, b->y, b->best);
    CHECK(b->won_ago < 2, "three seconds in the middle did not win");
    world_set_level(&w, .3f, 0);
    run(&w, .5f, .016f);
    CHECK(b->x > 20 && fabsf(b->y) < 1, "tilt right: ball at %.1f %.1f", b->x, b->y);
    world_set_level(&w, 0, -.3f);
    run(&w, 3, .016f);
    CHECK(b->y < -50 && hypotf(b->x, b->y) <= 196.01f, "tilt up: ball at %.1f %.1f", b->x, b->y);
    CHECK(world_busy(&w) || hypotf(b->vx, b->vy) <= 15, "a rolling ball should keep it awake");
    const float best = b->best;
    world_go(&w, VIEW_APPS, 0, 0);
    world_go(&w, VIEW_BALANCE, 0, 0);
    CHECK(b->best == best, "best lost");
}

static int inked(const uint8_t *ink, int x, int y) { return ink[y * INK_PX + x] != 0; }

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

static void test_bubbles_pet_controls(void)
{
    world_t w = in_app(VIEW_BUBBLES);
    bubbles_t *bb = &w.app.bubbles;
    CHECK(bb->n > 30 && bb->n <= BUBBLE_MAX, "%d bubbles", bb->n);
    for (int i = 0; i < bb->n; i++) tap(&w, bb->b[i].x, bb->b[i].y);
    int left = 0;
    for (int i = 0; i < bb->n; i++) left += !bb->b[i].gone;
    CHECK(!left, "%d not popped", left);
    run(&w, 1.2f, .016f);
    CHECK(!bb->b[0].gone, "no new sheet");

    /* most of the sheet popped: the bubbles left are all still drawn */
    static uint16_t bfb[SCREEN_PX * SCREEN_PX], bbg[SCREEN_PX * SCREEN_PX];
    static render_t br;
    for (int i = 0; i < bb->n - 5; i++) tap(&w, bb->b[i].x, bb->b[i].y);
    render_init(&br, bfb, bbg, pc_load_scene);
    w.wipe_at = -9;
    render_frame(&br, &w);
    CHECK(br.nops[br.cur] < MAX_OPS, "the display list is full (%d)", br.nops[br.cur]);
    for (int i = bb->n - 5; i < bb->n; i++) {
        const int at = (int)bb->b[i].y * SCREEN_PX + (int)bb->b[i].x;
        CHECK(!bb->b[i].gone && bfb[at] != bbg[at], "bubble %d vanished", i);
    }

    /* a Brick too small to have a size is left out */
    const int before = br.nops[br.cur];
    render_add_brick(&br, 100, 100, .001f, 0, 0, 0, FACE_OPEN, 0, 0, 0);
    CHECK(br.nops[br.cur] == before, "a Brick of no size was drawn");

    w = in_app(VIEW_PET);
    pet_t *p = &w.app.pet;
    const float hungry = p->need[0];
    tap(&w, SCREEN_C - 106, 380);
    CHECK(p->need[0] > hungry + .2f && p->food, "feeding");
    run(&w, 2, .016f);
    CHECK(!p->food, "the food never landed");
    /* left alone for eight hours it is low, never gone */
    world_go(&w, VIEW_HOME, 0, 0);
    for (int i = 0; i < 8 * 3600; i++) world_background(&w, i, 1);
    CHECK(p->need[0] >= .049f && p->need[0] < .06f, "need %.3f", p->need[0]);

    kept_t k;
    w.app.bal.best = 7.25f;
    w.app.ctl.bright = 40;
    w.app.ctl.volume = 0;
    w.app.ctl.quiet = true;
    w.app.ctl.up_votes = -3;
    world_keep(&w, &k);
    world_t again;
    world_init(&again, SCENE_SUNSET, 0, 7);
    world_restore(&again, &k);
    CHECK(again.app.bal.best == 7.25f && again.app.ctl.bright == 40 && again.app.ctl.volume == 0
          && again.app.ctl.quiet && again.app.ctl.up_votes == -3, "restore");
    memset(&k, 0, sizeof k);
    world_init(&again, SCENE_SUNSET, 0, 7);
    world_restore(&again, &k);
    CHECK(again.app.ctl.bright == 95 && again.app.pet.need[0] > .5f, "nothing saved must mean the usual");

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
    tap(&w, SCREEN_C, 244);
    CHECK(c->quiet, "quiet");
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
