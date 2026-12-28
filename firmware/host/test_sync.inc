/*
 * The panel's read against our write, on the board's own screen code. A pretend panel reads its
 * memory from the top row down once a refresh, the pretend wire takes 100 ns a pixel from one of
 * two buffers, and every row a frame changes is watched: a reading that finds some of the frame's
 * rows new and others still old is a cut line on the glass.
 */
#define P_PERIOD 16800
#define P_BLANK 600
#define P_PAINT_NS 80

static struct {
    int64_t clock, frame_at, wire_free, buf_free[2];
    int buf, painting;          /* calls of the clock until a piece's paint is due */
    int64_t paint_us;
    int piece;                  /* of this frame, as they are painted */
    int64_t from[SCREEN_PX], to[SCREEN_PX];         /* when each panel row was written, this frame */
    int frames, torn;
    uint32_t unclear, unclear_seen;     /* frames the screen says had no clear start */
    int cut_clear;              /* cut lines in frames that did have one */
    bool moved;                 /* the picture was nudged: not a frame to judge */
    screen_t *s;
    uint16_t strip[2][SCREEN_PX * STRIP_LINES];
} P;

static int64_t p_micros(void)
{
    if (P.painting && !--P.painting) P.clock += P.paint_us;
    return P.clock;
}

/* what has been written since the last frame began, judged against the panel's reading */
#define KEPT_LIVING (1 << 20)   /* render.c's key for home's picture */

static void p_judge(void)
{
    int64_t first = INT64_MAX, last = 0;
    for (int y = 0; y < SCREEN_PX; y++)
        if (P.to[y]) {
            if (P.from[y] < first) first = P.from[y];
            if (P.to[y] > last) last = P.to[y];
        }
    /* the screen's own count starts again with each visit to a screen */
    const uint32_t now = P.s->visit.crossed;
    const uint32_t unclear = now >= P.unclear_seen ? now - P.unclear_seen : now;
    P.unclear_seen = now;
    if (!last) return;
    bool torn = false;
    for (int64_t k = first / P_PERIOD - 1; k <= last / P_PERIOD + 1; k++) {
        bool old = false, fresh = false;
        for (int y = 0; y < SCREEN_PX; y++) {
            if (!P.to[y]) continue;
            const int64_t at = k * P_PERIOD - TE_LEAD_US + (int64_t)y * (P_PERIOD - P_BLANK) / SCREEN_PX;
            if (at >= P.to[y]) fresh = true;
            else if (at <= P.from[y]) old = true;
            else old = fresh = true;            /* half written as it was read */
        }
        torn |= old && fresh;
    }
    if (!P.moved) {
        P.frames++;
        P.torn += torn;
        P.unclear += unclear;
        P.cut_clear += torn && !unclear;
    }
    memset(P.from, 0, sizeof P.from);
    memset(P.to, 0, sizeof P.to);
}

static void p_input(screen_in_t *in)
{
    p_judge();
    P.moved = false;
    P.piece = 0;
    P.frame_at = P.frame_at + 16000 > P.clock ? P.frame_at + 16000 : P.clock;
    P.clock = P.frame_at;
    in->seconds = (double)P.clock / 1e6;
    in->face_z = 1;
}

static uint16_t *p_strip(void)
{
    P.buf ^= 1;
    if (P.buf_free[P.buf] > P.clock) P.clock = P.buf_free[P.buf];
    const rect_t a = P.s->piece[P.piece++ % SCREEN_PIECES];
    P.paint_us = (int64_t)(a.x1 - a.x0 + 1) * (a.y1 - a.y0 + 1) * P_PAINT_NS / 1000;
    P.painting = 2;             /* the clock is read once before painting, and again after */
    return P.strip[P.buf];
}

static bool p_send(int x0, int y0, int x1, int y1, uint16_t *px)
{
    const int b = px == P.strip[1];
    const int64_t start = (P.wire_free > P.clock ? P.wire_free : P.clock) + 30;     /* opening the window */
    for (int y = y0; y < y1; y++) {
        const int64_t at = start + (int64_t)(y - y0) * (x1 - x0) * TE_WIRE_NS_PX / 1000;
        const int64_t end = start + (int64_t)(y - y0 + 1) * (x1 - x0) * TE_WIRE_NS_PX / 1000;
        if (!P.to[y] || at < P.from[y]) P.from[y] = at;
        if (end > P.to[y]) P.to[y] = end;
    }
    P.wire_free = P.buf_free[b] = start + (int64_t)(x1 - x0) * (y1 - y0) * TE_WIRE_NS_PX / 1000;
    return true;
}

static bool p_te(te_t *out)
{
    *out = (te_t){ .fell_us = P.clock / P_PERIOD * P_PERIOD, .period_us = P_PERIOD, .blank_us = P_BLANK, .trusted = true };
    return true;
}

static void p_wait(int64_t us) { if (us > P.clock) P.clock = us; }

typedef void (*p_hand_t)(world_t *w, int frame);
static void p_spin_slow(world_t *w, int f) { (void)f; w->app.spin.v = 3; }
static void p_rolling(world_t *w, int f)
{
    world_set_tilt(w, .8f * sinf(f * .05f), .5f * sinf(f * .031f));
}
static void p_balance(world_t *w, int f)
{
    const float x = .12f * sinf(f * .04f);
    world_set_gravity(w, x, 0, sqrtf(1 - x * x), true);
}
static void p_menu(world_t *w, int f) { if (f % 90 == 45) world_go(w, f % 180 == 45 ? VIEW_HOME : VIEW_APPS, SCREEN_C, 440); }

/* plays a screen for some seconds; returns the frames judged, and how many were torn */
static int p_play(view_t view, p_hand_t hand, bool timed, int *torn, uint32_t *would, uint32_t *crossed, uint32_t *longest)
{
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
    static render_t r;
    static screen_t s;
    static world_t w;
    static const screen_board_t timed_board = { .input = p_input, .strip = p_strip, .send = p_send, .micros = p_micros,
                                          .te = p_te, .wait_until = p_wait };
    static const screen_board_t blind = { .input = p_input, .strip = p_strip, .send = p_send, .micros = p_micros };
    if (s.timer) lv_timer_delete(s.timer), lv_obj_delete(s.touch);
    memset(&P, 0, sizeof P);
    P.s = &s;
    P.clock = P.frame_at = 1000000;
    world_init(&w, 0, 8);
    if (view != VIEW_HOME) world_go(&w, view, SCREEN_C, SCREEN_C);
    render_init(&r, fb, bg);
    screen_start(&s, lv_screen_active(), &w, &r, timed ? &timed_board : &blind);
    for (int i = 0; i < 60; i++) pc_run(SCREEN_FRAME_MS + 1);       /* settled */
    P.frames = P.torn = P.cut_clear = 0;
    P.unclear = P.unclear_seen = 0;
    s.visit = (visit_t){ .view = w.view };
    for (int f = 0; f < 400; f++) {
        hand(&w, f);
        s.nudge_ms = 0;
        pc_run(SCREEN_FRAME_MS + 1);
    }
    p_judge();
    *torn = P.torn;
    *would = 0;
    *crossed = P.unclear;
    *longest = s.visit.sync_max_us;
    lv_timer_delete(s.timer), lv_obj_delete(s.touch), s.timer = NULL;
    return P.frames;
}

static void test_sync_line(void)
{
    /* the line itself: believed only when two periods agree, and not once it falls silent */
    te_t t = { 0 };
    int64_t now = 1000;
    for (int i = 0; i < 4; i++) {
        te_edge(&t, true, now + 16200);
        te_edge(&t, false, now += 16800);
        CHECK(te_ready(&t, now) == (i >= 2), "fall %d: ready %d", i, te_ready(&t, now));
    }
    CHECK(t.period_us == 16800 && t.blank_us == 600, "period %u, blank %u", (unsigned)t.period_us, (unsigned)t.blank_us);
    CHECK(!te_ready(&t, now + 60000), "a silent line is still believed");
    te_edge(&t, false, now + 900);
    CHECK(!te_ready(&t, now + 900), "believed after a glitch");

    static const struct { const char *name; view_t view; p_hand_t hand; } PLAYS[] = {
        { "spinner, slowly", VIEW_SPINNER, p_spin_slow }, { "home, rolling", VIEW_HOME, p_rolling },
        { "balance", VIEW_BALANCE, p_balance }, { "menu", VIEW_APPS, p_menu },
    };
    for (size_t i = 0; i < sizeof PLAYS / sizeof PLAYS[0]; i++) {
        int before, after;
        uint32_t would, crossed, longest;
        const int n0 = p_play(PLAYS[i].view, PLAYS[i].hand, false, &before, &would, &crossed, &longest);
        const int n = p_play(PLAYS[i].view, PLAYS[i].hand, true, &after, &would, &crossed, &longest);
        printf("  sync %s: cut lines in %d of %d frames untimed, %d of %d timed (%u had no clear start, longest wait %u us)\n",
               PLAYS[i].name, before, n0, after, n, (unsigned)crossed, (unsigned)longest);
        CHECK(n > 50 && !P.cut_clear, "%s: %d cut lines in frames that had a clear start", PLAYS[i].name, P.cut_clear);
        CHECK(after * 3 < before, "%s: %d cut timed, %d untimed", PLAYS[i].name, after, before);
        CHECK(longest <= SCREEN_SYNC_WAIT_US, "%s waited %u us", PLAYS[i].name, (unsigned)longest);
    }
}

/*
 * A new screen's picture is made in bands, as its opening circle reaches them, and home's is kept
 * from the last time. Whatever was on the glass before, every frame is, pixel for pixel, what
 * drawing it all from nothing gives.
 */
static void test_bands(void)
{
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX], home[SCREEN_PX * SCREEN_PX];
    static uint16_t fb2[SCREEN_PX * SCREEN_PX], bg2[SCREEN_PX * SCREEN_PX];
    static render_t r, full;
    static world_t w;
    static uint8_t ink[INK_PX * INK_PX];
    memset(ink, 0, sizeof ink);
    for (int y = 120; y < 140; y++)
        for (int x = 100; x < 360; x++) ink[y * INK_PX + x] = 2;

    world_init(&w, 0, 4);
    world_set_ink(&w, ink);
    render_init(&r, fb, bg);
    r.home = home;
    render_frame(&r, &w);

    static const view_t ORDER[] = {
        VIEW_APPS, VIEW_BALANCE, VIEW_HOME, VIEW_DRAW, VIEW_CALC, VIEW_HOME, VIEW_MUSIC, VIEW_FOCUS, VIEW_SPINNER,
        VIEW_BUBBLES, VIEW_CONTROLS, VIEW_HOME, VIEW_SETUP, VIEW_FLAPPY, VIEW_HOME,
    };
    static const float FROM[][2] = { { 233, 440 }, { 60, 90 }, { 400, 400 }, { 233, 233 } };
    int wrong = 0, frames = 0, first_rows = 0;
    for (size_t i = 0; i < sizeof ORDER / sizeof ORDER[0]; i++) {
        world_go(&w, ORDER[i], FROM[i % 4][0], FROM[i % 4][1]);
        for (int f = 0; f < 30; f++) {
            world_step(&w, .016f);
            render_frame(&r, &w);
            if (f == 0 && r.ready1 >= r.ready0 && ORDER[i] != VIEW_HOME && ORDER[i] != VIEW_APPS && ORDER[i] != VIEW_FLAPPY)
                first_rows += r.ready1 - r.ready0 + 1 < SCREEN_PX;
            render_init(&full, fb2, bg2);
            world_t copy = w;           /* drawing takes notes of what it has drawn */
            render_frame(&full, &copy);
            frames++;
            /* on the glass, which is round */
            int n = 0;
            for (int y = 0; y < SCREEN_PX; y++)
                for (int x = 0; x < SCREEN_PX; x++) n += on_glass(x, y) && fb[y * SCREEN_PX + x] != fb2[y * SCREEN_PX + x];
            if (n && !wrong) printf("  bands: screen %s differs at frame %d in %d pixels\n", world_view_name(ORDER[i]), f, n);
            wrong += n > 0;
        }
    }
    CHECK(!wrong, "%d of %d frames differ from a full redraw", wrong, frames);
    CHECK(first_rows >= 6, "only %d screens began with a part of their picture", first_rows);
    CHECK(r.home_key == KEPT_LIVING, "home's picture was not kept");

    /* another sky: home's picture is made again, a part at a time, and keeps its place */
    const uint16_t before = r.have_picture;
    const outside_t rain = { .time_known = true, .utc = 1798124400, .place = { 51.5f, -.13f, LAND_LONDON, GROUND_GRASS, 0 },
                             .weather_known = true, .weather = WX_RAIN, .temp = 8 };
    world_set_outside(&w, &rain);
    for (int i = 0; i < 40; i++) render_frame(&r, &w);
    CHECK(r.have_picture != before && r.have_picture == w.living.picture && r.home_key == KEPT_LIVING,
          "a changed sky kept the old picture");
}
