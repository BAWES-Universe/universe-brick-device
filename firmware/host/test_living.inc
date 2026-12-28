/* The living background's clock: nights, waking, special days, and when the sky is redrawn. */
static const place_t KUWAIT_PLACE = { 29.38f, 47.99f, LAND_KUWAIT, GROUND_SEA, 1 };

static int64_t kuwait_utc(int year, int month, int day, int hour, int minute)
{
    struct tm local = { .tm_year = year - 1900, .tm_mon = month - 1, .tm_mday = day, .tm_hour = hour,
                        .tm_min = minute };
    return (int64_t)timegm(&local) - 3 * 3600;
}

static outside_t in_kuwait(int64_t utc)
{
    return (outside_t){ .time_known = true, .utc = utc, .offset_min = 180, .place = KUWAIT_PLACE };
}

static world_t living_at(int64_t utc)
{
    world_t w;
    world_init(&w, 0, 3);
    const outside_t o = in_kuwait(utc);
    world_set_outside(&w, &o);
    return w;
}

static void living_run(world_t *w, float seconds)
{
    for (int i = 0; i < (int)(seconds * 60); i++) world_step(w, 1.0f / 60);
}

/* A new picture arrives a few lines a frame, waits for a finger, and ends as a fresh one would. */
static void test_picture_bands(void)
{
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX], home[SCREEN_PX * SCREEN_PX],
        spare[SCREEN_PX * SCREEN_PX], whole[SCREEN_PX * SCREEN_PX], whole_bg[SCREEN_PX * SCREEN_PX];
    static render_t r, fresh;
    for (int buffers = 0; buffers < 2; buffers++) {
        world_t w = living_at(kuwait_utc(2026, 12, 24, 12, 0));
        render_init(&r, fb, bg);
        r.home = home;
        if (buffers) r.spare = spare;
        for (int i = 0; i < 3; i++) world_step(&w, 1.0f / 60), render_frame(&r, &w);
        const outside_t evening = in_kuwait(kuwait_utc(2026, 12, 24, 20, 0));
        world_set_outside(&w, &evening);
        world_touch_down(&w, 40, 200, 1);
        world_step(&w, 1.0f / 60);
        render_frame(&r, &w);
        CHECK(r.made < 0, "worked on the picture under a finger");
        world_touch_up(&w, 1.05);
        int frames = 0, most = 0;
        do {
            world_step(&w, 1.0f / 60);
            const int made = r.made, shown = r.shown;
            render_frame(&r, &w);
            /* made this frame, or (with a spare) copied over */
            const int did = !buffers || made < SCREEN_PX ? (r.made < 0 ? SCREEN_PX : r.made) - (made < 0 ? 0 : made)
                            : (r.made < 0 ? SCREEN_PX : r.shown) - (made < 0 ? 0 : shown);
            if (did > most) most = did;
            frames++;
        } while ((r.made >= 0 || r.have_picture != w.living.picture) && frames < 200);
        CHECK(frames >= SCREEN_PX / PICTURE_ROWS && frames < 60, "%d frames", frames);
        CHECK(most <= (buffers ? PICTURE_SHOWN : PICTURE_ROWS), "%d lines in one frame", most);
        render_init(&fresh, whole, whole_bg);
        world_t again = w;
        render_frame(&fresh, &again);
        int wrong = 0;
        for (int y = 0; y < SCREEN_PX; y++)
            for (int x = 0; x < SCREEN_PX; x++) wrong += on_glass(x, y) && fb[y * SCREEN_PX + x] != whole[y * SCREEN_PX + x];
        CHECK(!wrong, "%d pixels are not as a fresh picture has them, buffers %d", wrong, buffers);
    }
}

/* how light a pixel of the picture is, as the eye's contrast rule counts it (0 black, 1 white) */
static double luminance_565(uint16_t p)
{
    const double share[3] = { .2126, .7152, .0722 };
    const int channel[3] = { (p >> 11) << 3 | (p >> 13), ((p >> 5) & 63) << 2 | ((p >> 9) & 3),
                             (p & 31) << 3 | ((p >> 2) & 7) };
    double sum = 0;
    for (int i = 0; i < 3; i++) {
        const double c = channel[i] / 255.0;
        sum += share[i] * (c <= .04045 ? c / 12.92 : pow((c + .055) / 1.055, 2.4));
    }
    return sum;
}

/*
 * The white time and temperature stand at 4.5 to 1 or better on every sky there can be: every height
 * and place of the sun and of the moon, every weather, every landmark. Measured on the painted
 * picture, over the whole of the longest time's and temperature's boxes.
 */
static void test_words_on_sky(void)
{
    static const int BOX[2][4] = { { 183, 39, 282, 66 }, { 211, 77, 262, 96 } };    /* x0 y0 x1 y1 */
    static uint16_t to[SCREEN_PX * SCREEN_PX];
    double lightest = 0;
    living_t at = { 0 };
    long skies = 0;
    for (int land = 0; land < LAND_COUNT; land++)
        for (int weather = WX_CLEAR; weather <= WX_FOG; weather++)
            for (int sun = -1000; sun <= 1000; sun += land ? 200 : 20)
                for (int along = -40; along <= 1040; along += land ? 180 : 45)
                    for (int moon = 0; moon < 3; moon++) {
                        const living_t s = { .land = (uint8_t)land, .ground = GROUND_SEA, .weather = (uint8_t)weather,
                                             .sun = (int16_t)sun, .along = (int16_t)along, .moon = moon > 0,
                                             .crescent = moon == 2 };
                        living_paint(&s, to, BOX[0][1], BOX[1][3]);
                        skies++;
                        for (int b = 0; b < 2; b++)
                            for (int y = BOX[b][1]; y <= BOX[b][3]; y++)
                                for (int x = BOX[b][0]; x <= BOX[b][2]; x++) {
                                    const double l = luminance_565(to[y * SCREEN_PX + x]);
                                    if (l > lightest) lightest = l, at = s;
                                }
                    }
    const double contrast = 1.05 / (lightest + .05);
    printf("words on the sky: %.2f to 1 at worst, over %ld skies\n", contrast, skies);
    CHECK(contrast >= 4.5, "%.2f to 1: land %d weather %d sun %d along %d moon %d", contrast, at.land, at.weather,
          at.sun, at.along, at.moon);

    /* and the words the screen shows do lie inside what was measured and kept clear */
    music_pause();
    static const int TEMPS[3] = { -88, 24, 48 };
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
    static render_t r;
    for (int hour = 0; hour < 24; hour++)
        for (int i = 0; i < 3; i++) {
            world_t w = living_at(kuwait_utc(2026, 12, 24, hour, 0));
            outside_t o = in_kuwait(kuwait_utc(2026, 12, 24, hour, 0));
            o.weather_known = true;
            o.temp = (int8_t)TEMPS[i];
            world_set_outside(&w, &o);
            w.net.v.time_known = true;
            snprintf(w.net.v.time, sizeof w.net.v.time, "%d:%02d", 1 + hour % 12, hour % 2 ? 58 : 0);
            render_init(&r, fb, bg);
            world_step(&w, 1.0f / 60);
            render_frame(&r, &w);
            int letters = 0;
            for (int n = 0; n < r.nops[r.cur]; n++) {
                const render_op_t *op = &r.ops[r.cur][n];
                if (op->type != OP_NETGLYPH) continue;
                letters++;
                CHECK(living_under_words(op->a, op->b, 1, 1), "a letter at %d,%d is outside", op->a, op->b);
            }
            CHECK(letters >= 14, "%d letters at %d o'clock", letters, hour);
        }
}

/* the Ramadan crescent's bite is sky again: nothing outside the moon is changed by it */
static void test_crescent(void)
{
    static uint16_t full[SCREEN_PX * SCREEN_PX], bitten[SCREEN_PX * SCREEN_PX];
    living_t s = { .ground = GROUND_SEA, .weather = WX_CLEAR, .sun = -600, .along = 500, .moon = true };
    living_paint(&s, full, 0, SCREEN_PX - 1);
    s.crescent = true;
    living_paint(&s, bitten, 0, SCREEN_PX - 1);
    const uint16_t moon = (uint16_t)(((0xf3 * 31 * 256 / 255 + 128) >> 8) << 11 | ((0xec * 63 * 256 / 255 + 128) >> 8) << 5
                                     | ((0xd2 * 31 * 256 / 255 + 128) >> 8));
    int x0 = SCREEN_PX, y0 = SCREEN_PX, x1 = 0, y1 = 0;
    for (int y = 0; y < SCREEN_PX; y++)
        for (int x = 0; x < SCREEN_PX; x++)
            if (full[y * SCREEN_PX + x] == moon) {
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
    const float cx = (x0 + x1 + 1) / 2.0f, cy = (y0 + y1 + 1) / 2.0f;
    int inside = 0, outside = 0;
    for (int y = 0; y < SCREEN_PX; y++)
        for (int x = 0; x < SCREEN_PX; x++)
            if (full[y * SCREEN_PX + x] != bitten[y * SCREEN_PX + x]) {
                if (hypotf(x + .5f - cx, y + .5f - cy) > 31) outside++;
                else inside++;
            }
    CHECK(x1 - x0 > 50 && x1 - x0 < 60, "no full moon found: %d wide", x1 - x0 + 1);
    CHECK(inside > 500, "no bite out of the moon: %d pixels", inside);
    CHECK(outside == 0, "the bite changed %d pixels of sky", outside);
}

static void test_living(void)
{
    test_crescent();
    music_pause();      /* a song keeps the Brick up, and earlier tests leave one playing */
    /* before the time is known: the small town at sunset, awake, no temperature */
    world_t w;
    world_init(&w, 0, 3);
    const outside_t nothing = { 0 };
    world_set_outside(&w, &nothing);
    living_run(&w, 90);
    CHECK(w.living.sky.land == LAND_TOWN && !w.living.asleep && w.living.temp == TEMP_UNKNOWN && !w.living.wear,
          "unknown time: land %d asleep %d", w.living.sky.land, w.living.asleep);

    /* at night it yawns and dozes off after ten seconds alone */
    w = living_at(kuwait_utc(2026, 12, 24, 23, 0));
    living_run(&w, 9);
    CHECK(!w.living.asleep && w.living.mood == MOOD_WOKEN && (w.living.wear & WEAR_NIGHTCAP), "asleep too soon, mood %d",
          w.living.mood);
    living_run(&w, 2);
    CHECK(!w.living.asleep && w.living.yawn > 0, "no yawn");
    living_run(&w, 2);
    CHECK(w.living.asleep && w.living.mood == MOOD_SLEEP, "did not fall asleep");
    /* the first touch does what it does by day, and wakes it: a tap on the Brick pokes it */
    world_touch_down(&w, w.b.x, w.b.y - 60, 10);
    CHECK(!w.living.asleep && w.living.mood == MOOD_WOKEN, "a touch did not wake it");
    world_touch_up(&w, 10.08);
    living_run(&w, .05f);
    CHECK(fabsf(w.b.q) > .02f || w.pose.face != FACE_REST, "the waking tap was spent: q %.3f face %d", w.b.q, w.pose.face);

    /* a poke is over when the finger lifts: it dozes off again after it */
    living_run(&w, 40);
    CHECK(w.living.asleep, "awake ever after a poke");

    /* left gliding back to its place when the screen changed, it is in its place on coming back */
    w = living_at(kuwait_utc(2026, 12, 24, 12, 0));
    w.b.gliding = true;
    w.b.x = HOME_X + 120;
    world_go(&w, VIEW_APPS, SCREEN_C, SCREEN_C);
    living_run(&w, .5f);
    CHECK(!w.b.gliding && w.b.x == HOME_X, "still %d px out", (int)(w.b.x - HOME_X));

    /* never while the screen is in use, moving, playing or timing */
    w = living_at(kuwait_utc(2026, 12, 24, 23, 0));
    w.app.focus.run = true;
    w.app.focus.left = w.app.focus.total = 600;
    living_run(&w, 90);
    CHECK(!w.living.asleep, "dozed off with a timer running");
    w = living_at(kuwait_utc(2026, 12, 24, 23, 0));
    for (int i = 0; i < 90 * 60; i++) {
        world_set_tilt(&w, .5f, 0);
        world_step(&w, 1.0f / 60);
    }
    CHECK(!w.living.asleep, "dozed off while tilted");
    w = living_at(kuwait_utc(2026, 12, 24, 23, 0));
    for (int i = 0; i < 90 * 60; i++) {
        world_set_gravity(&w, 0, 0, -1, i > 80 * 60);
        world_step(&w, 1.0f / 60);
    }
    CHECK(!w.living.asleep, "being picked up did not wake it");

    /* by day it stays awake */
    w = living_at(kuwait_utc(2026, 12, 24, 13, 0));
    living_run(&w, 90);
    CHECK(!w.living.asleep && w.living.mood == MOOD_DAY && !w.living.wear, "day: mood %d", w.living.mood);

    /* morning is tea, hot noon is sunglasses, cold is a hat and scarf */
    w = living_at(kuwait_utc(2026, 12, 24, 7, 30));
    CHECK(w.living.mood == MOOD_MORNING && w.living.wear == WEAR_TEA, "morning: %d %d", w.living.mood, w.living.wear);
    w = living_at(kuwait_utc(2026, 7, 15, 13, 0));
    outside_t o = in_kuwait(kuwait_utc(2026, 7, 15, 13, 0));
    o.weather_known = true;
    o.temp = 46;
    world_set_outside(&w, &o);
    CHECK(w.living.mood == MOOD_HOT && w.living.wear == WEAR_SHADES && w.living.temp == 46, "hot: %d", w.living.mood);
    o.temp = 3;
    world_set_outside(&w, &o);
    CHECK(w.living.mood == MOOD_COLD && w.living.wear == (WEAR_BEANIE | WEAR_SCARF), "cold: %d", w.living.mood);
    o.weather = WX_RAIN;
    o.temp = 10;
    const uint16_t before = w.living.picture;
    world_set_outside(&w, &o);
    CHECK(w.living.wear == (WEAR_UMBRELLA | WEAR_SCARF) && w.living.picture != before, "rain: wear %d", w.living.wear);

    /* the new year, from eight until one */
    w = living_at(kuwait_utc(2026, 12, 31, 19, 59));
    CHECK(!w.living.party, "new year too soon");
    w = living_at(kuwait_utc(2026, 12, 31, 23, 30));
    living_run(&w, 90);
    CHECK(w.living.party && w.living.mood == MOOD_PARTY && !w.living.asleep, "no party at 23:30");
    w = living_at(kuwait_utc(2027, 1, 1, 1, 0));
    CHECK(!w.living.party, "new year after one");

    /* Ramadan 1448 starts on 8 February 2027: the crescent from the evening before */
    w = living_at(kuwait_utc(2027, 2, 6, 19, 30));
    CHECK(!w.living.sky.crescent, "crescent two evenings before");
    w = living_at(kuwait_utc(2027, 2, 7, 19, 30));
    CHECK(w.living.sky.crescent, "no crescent on the first evening");
    w = living_at(kuwait_utc(2027, 2, 20, 12, 30));
    CHECK(!w.living.sky.crescent, "crescent at noon");
    w = living_at(kuwait_utc(2027, 3, 9, 19, 30));
    CHECK(!w.living.sky.crescent, "crescent on the feast");

    /* the picture is made again every three minutes near sunset, every quarter of an hour otherwise */
    for (int sunset = 0; sunset < 2; sunset++) {
        const int64_t start = kuwait_utc(2026, 12, 24, sunset ? 16 : 11, sunset ? 30 : 0);
        w = living_at(start);
        int made = 0;
        uint16_t last = w.living.picture;
        for (int s = 1; s <= 3600; s++) {
            const outside_t t = in_kuwait(start + s);
            world_set_outside(&w, &t);
            made += w.living.picture != last;
            last = w.living.picture;
        }
        CHECK(sunset ? made >= 12 && made <= 20 : made >= 3 && made <= 4, "%s: %d pictures in an hour",
              sunset ? "sunset" : "noon", made);
    }
    test_picture_bands();
}
