/*
 * Home: fingers and tilts move the Brick, but handling the device does not. Made-up sensor tracks go
 * through the motion code into the world as on the board, and made-up fingers go on the glass. How
 * far and how fast it goes, beside an older version, is feel.c.
 */
typedef struct {
    motion_t motion;
    world_t w;
    double now, next_read;
    float far;              /* the furthest the Brick has been from its place */
    int bits;               /* the most effects seen at once */
    bool sounded, dizzied;
} home_t;

static void home_start(home_t *h)
{
    memset(h, 0, sizeof *h);
    motion_init(&h->motion);
    world_init(&h->w, 0, 11);
    int16_t out[256];
    while (sound_busy()) sound_render(out, 256, 16000);
}

typedef void (*track_t)(float t, float *x, float *y, float *z);

/* one frame: the sensor is read as often as on the board, then the world steps and is listened to */
static void home_frame(home_t *h, track_t at)
{
    const double until = h->now + 1.0 / 60;
    for (; h->next_read < until; h->next_read += .01) {
        float x, y, z;
        at((float)h->next_read, &x, &y, &z);
        if (motion_feed(&h->motion, x, y, z, .01f)) world_shake(&h->w);
        world_set_tilt(&h->w, h->motion.tilt_x, h->motion.tilt_y);
        world_set_gravity(&h->w, h->motion.gravity_x, h->motion.gravity_y, h->motion.face_z, h->motion.in_hand);
    }
    h->now = until;
    world_step(&h->w, 1.0f / 60);
    int16_t out[267];
    sound_render(out, 267, 16000);
    for (int i = 0; i < 267; i++) if (out[i]) h->sounded = true;
    h->far = fmaxf(h->far, hypotf(h->w.b.x - HOME_X, h->w.b.y - HOME_Y));
    if (h->w.nbits > h->bits) h->bits = h->w.nbits;
    if (h->w.dizzy > 0) h->dizzied = true;
}

static void home_run(home_t *h, float seconds, track_t at)
{
    for (int i = 0; i < (int)(seconds * 60); i++) home_frame(h, at);
}

/* forgets what has been seen so far */
static void home_mark(home_t *h) { h->far = 0, h->bits = 0, h->sounded = h->dizzied = false; }

static bool at_home(const home_t *h) { return fabsf(h->w.b.x - HOME_X) < .5f && fabsf(h->w.b.y - HOME_Y) < .5f; }

static float s_from;        /* when the thing that happens begins */

/* lies, then is picked up: 0 to 50 degrees in .6 s, with a heave of 1.3 g */
static void track_picked_up(float t, float *x, float *y, float *z)
{
    const float u = fminf(1, fmaxf(0, (t - s_from) / .6f)), a = 50 * u * 3.14159265f / 180;
    const float g = 1 + .3f * sinf(u * 3.14159265f);
    on_table(t, x, y, z);
    *y += g * sinf(a);
    *z = *z - 1 + g * cosf(a);
}
/* carried while walking: two steps a second of .3 g, and the wrist never quite still */
static void track_carried(float t, float *x, float *y, float *z)
{
    const float a = (30 + 6 * sinf(t * 6.2832f)) * 3.14159265f / 180, g = 1 + .3f * sinf(t * 6.2832f * 2);
    *x = .08f * sinf(t * 6.2832f);
    *y = g * sinf(a);
    *z = g * cosf(a);
}
/* held, then put down firmly: one knock of 2.5 g and its ringing, gone within 150 ms */
static void track_put_down(float t, float *x, float *y, float *z)
{
    const float u = t - s_from;
    if (u < 0) { in_a_hand(t, x, y, z); return; }
    on_table(t, x, y, z);
    if (u < .15f) *z += 1.5f * expf(-u / .035f) * cosf(u * 6.2832f * 30);
}
/* tipped to one side in the hand and back, again and again */
static void track_turned(float t, float *x, float *y, float *z)
{
    const float a = 45 * sinf(t * 2.0f) * 3.14159265f / 180, b = 30 * sinf(t * 1.3f) * 3.14159265f / 180;
    *x = sinf(b) * cosf(a);
    *y = sinf(a);
    *z = cosf(a) * cosf(b);
}

static void test_home_sensor(void)
{
    static const struct { const char *what; track_t at; float before, during; } TRACKS[] = {
        { "lying", on_table, 2, 5 }, { "picked up", track_picked_up, 6, 4 }, { "carried", track_carried, 6, 10 },
        { "put down", track_put_down, 6, 4 }, { "turned in the hand", track_turned, 6, 12 },
        { "held still", in_a_hand, 6, 8 },
    };
    static home_t h;
    for (size_t i = 0; i < sizeof TRACKS / sizeof TRACKS[0]; i++) {
        home_start(&h);
        s_from = TRACKS[i].before;
        /* the board has been lying or held for a while */
        home_run(&h, TRACKS[i].before, TRACKS[i].at);
        if (TRACKS[i].at != track_carried && TRACKS[i].at != track_turned) home_mark(&h);
        home_run(&h, TRACKS[i].during, TRACKS[i].at);
        const bool turned = TRACKS[i].at == track_turned;       /* that is a tilt: it rolls, softly */
        CHECK((turned ? h.far > 60 : h.far <= 60 && !h.sounded) && !h.bits && !h.w.fun.nfx && !h.dizzied,
              "%s: %.0f px, %d effects, dizzy %d, sound %d", TRACKS[i].what, (double)h.far, h.bits, h.dizzied, h.sounded);
    }

    /* woken in another position than it fell asleep in: that is level, and not a tilt */
    home_start(&h);
    home_run(&h, 4, on_table);
    home_mark(&h);
    motion_woken(&h.motion);
    home_run(&h, 4, in_a_hand);
    CHECK(h.far <= 20 && !h.sounded, "woken: %.0f px", (double)h.far);

    /* shaken on purpose: dizzy, with no stars from the rim, and home again */
    home_start(&h);
    home_run(&h, 3, on_table);
    home_mark(&h);
    home_run(&h, 1.5f, shaking);
    CHECK(h.dizzied && !h.w.fun.nfx, "shaken: dizzy %d, %d stars", h.dizzied, h.w.fun.nfx);
    home_run(&h, 12, on_table);
    CHECK(at_home(&h), "after a shake it is at %.2f %.2f", (double)h.w.b.x, (double)h.w.b.y);
}

/* fingers: down, straight lines, and up */
static void finger_down(home_t *h, float x, float y) { world_touch_down(&h->w, x, y, h->now); home_frame(h, on_table); }
static void finger_to(home_t *h, float x, float y, float seconds)
{
    const float x0 = h->w.p.x, y0 = h->w.p.y;
    const int n = (int)(seconds * 60) + 1;
    for (int i = 1; i <= n; i++) {
        world_touch_move(&h->w, x0 + (x - x0) * i / n, y0 + (y - y0) * i / n, h->now + 1.0 / 60);
        home_frame(h, on_table);
    }
}
static void finger_up(home_t *h) { world_touch_up(&h->w, h->now); home_frame(h, on_table); }

#define ON_Y (HOME_Y - BRICK_MID)       /* the middle of the Brick as it stands */

/* holds the Brick, carries it there and lets go: gently, or still moving */
static void carry(home_t *h, float dx, float dy, float seconds, bool gently)
{
    finger_down(h, h->w.b.x, h->w.b.y - BRICK_MID);
    home_run(h, .35f, on_table);
    finger_to(h, HOME_X + dx, ON_Y + dy, seconds);
    if (gently) finger_to(h, h->w.p.x + .5f, h->w.p.y, .2f), home_run(h, .15f, on_table);
    finger_up(h);
}

static void test_home_fingers(void)
{
    static home_t h;

    /* a wide, fast tickle that leaves the Brick on both sides: it never comes along and is never thrown */
    home_start(&h);
    home_run(&h, 1, on_table);
    home_mark(&h);
    finger_down(&h, HOME_X, ON_Y);
    bool thrown = false;
    for (int i = 0; i < 8; i++) {
        finger_to(&h, HOME_X + (i & 1 ? -170.0f : 170.0f), ON_Y + 10, .12f);
        thrown |= h.w.b.free || (i > 1 && h.w.b.held);
    }
    finger_up(&h);
    CHECK(!thrown && !h.w.b.free && h.far <= 60, "a tickle: thrown %d, %.0f px", thrown || h.w.b.free, (double)h.far);
    home_run(&h, 8, on_table);
    CHECK(at_home(&h), "after a tickle it is at %.2f %.2f", (double)h.w.b.x, (double)h.w.b.y);

    /* after a tickle has stopped, the same finger can drag it off */
    home_start(&h);
    finger_down(&h, HOME_X, ON_Y);
    for (int i = 0; i < 6; i++) finger_to(&h, HOME_X + (i & 1 ? -70.0f : 70.0f), ON_Y, .1f);
    CHECK(h.w.b.tk > .5f, "not tickled: %.2f", (double)h.w.b.tk);
    home_run(&h, .8f, on_table);
    finger_to(&h, HOME_X + 150, ON_Y, .4f);
    CHECK(h.w.b.held, "a drag after a tickle did not pick it up");

    /* flicks that never leave the Brick, in eight directions, short and shorter */
    for (int i = 0; i < 24; i++) {
        const float a = i * .7853982f, took = i < 8 ? .05f : i < 16 ? .1f : .16f, c = cosf(a), s = sinf(a);
        home_start(&h);
        finger_down(&h, HOME_X - 40 * c, ON_Y - 40 * s);
        finger_to(&h, HOME_X + 40 * c, ON_Y + 40 * s, took);
        finger_up(&h);
        const float v = hypotf(h.w.b.vx, h.w.b.vy);
        CHECK(h.w.b.free && (h.w.b.vx * c + h.w.b.vy * s) > .95f * v && v > 400, "flick %d: free %d, %.0f %.0f px/s", i,
              h.w.b.free, (double)h.w.b.vx, (double)h.w.b.vy);
        home_run(&h, 8, on_table);
        CHECK(at_home(&h), "after flick %d it is at %.2f %.2f", i, (double)h.w.b.x, (double)h.w.b.y);
    }

    /* a slow stroke that lifts while still moving is petting, and so is a finger that lifts at rest */
    home_start(&h);
    home_mark(&h);
    for (int i = 0; i < 3; i++) {
        finger_down(&h, HOME_X - 60, ON_Y);
        finger_to(&h, HOME_X + 60, ON_Y, .4f);
        finger_up(&h);
        home_run(&h, .1f, on_table);
    }
    finger_down(&h, HOME_X - 60, ON_Y);
    finger_to(&h, HOME_X + 20, ON_Y, .1f);
    home_run(&h, .15f, on_table);
    finger_up(&h);
    CHECK(!h.w.b.free && h.far <= 10, "petting threw it: %.0f px", (double)h.far);

    /* dragged off, put down gently: it stays there a moment, and then goes home */
    home_start(&h);
    carry(&h, 130, -20, .5f, true);
    const float x = h.w.b.x;
    CHECK(!h.w.b.free && x > HOME_X + 90, "put down: free %d at %.0f", h.w.b.free, (double)x);
    home_run(&h, 1.5f, on_table);
    CHECK(fabsf(h.w.b.x - x) < 15, "it did not stay where it was put: %.0f, then %.0f", (double)x, (double)h.w.b.x);
    home_run(&h, 2, on_table);
    CHECK(at_home(&h), "3.5 s after being put down it is at %.2f %.2f", (double)h.w.b.x, (double)h.w.b.y);

    /* a throw is no faster than it may be, and a finger on the Brick stops it */
    home_start(&h);
    carry(&h, 200, -90, .08f, false);
    CHECK(h.w.b.free && hypotf(h.w.b.vx, h.w.b.vy) <= 1501, "a throw: free %d, %.0f px/s", h.w.b.free,
          (double)hypotf(h.w.b.vx, h.w.b.vy));
    home_run(&h, .1f, on_table);
    finger_down(&h, h.w.b.x, h.w.b.y - BRICK_MID);
    home_run(&h, .5f, on_table);
    CHECK(!h.w.b.free && hypotf(h.w.b.vx, h.w.b.vy) < 5, "a finger did not catch it: %.0f px/s",
          (double)hypotf(h.w.b.vx, h.w.b.vy));
    finger_up(&h);
    home_run(&h, 6, on_table);
    CHECK(at_home(&h), "after a catch it is at %.2f %.2f", (double)h.w.b.x, (double)h.w.b.y);

    /* pokes wobble it in its place */
    home_start(&h);
    home_mark(&h);
    for (int i = 0; i < 4; i++) {
        finger_down(&h, HOME_X + 20, ON_Y);
        finger_up(&h);
        home_run(&h, .5f, on_table);
    }
    CHECK(!h.w.b.away && h.far <= 20, "poked off its place: %.0f px", (double)h.far);
    home_run(&h, 6, on_table);
    CHECK(at_home(&h), "after pokes it is at %.2f %.2f", (double)h.w.b.x, (double)h.w.b.y);
}

/* tilts the world by hand, -1..1, for some seconds */
static float tilted(home_t *h, float x, float y, float seconds)
{
    float fastest = 0;
    world_set_tilt(&h->w, x, y);
    for (int i = 0; i < (int)(seconds * 60); i++) {
        world_step(&h->w, 1.0f / 60);
        h->now += 1.0 / 60;
        h->far = fmaxf(h->far, hypotf(h->w.b.x - HOME_X, h->w.b.y - HOME_Y));
        if (h->w.nbits + h->w.fun.nfx > h->bits) h->bits = h->w.nbits + h->w.fun.nfx;
        if (h->w.dizzy > 0) h->dizzied = true;
        fastest = fmaxf(fastest, hypotf(h->w.b.vx, h->w.b.vy));
    }
    return fastest;
}

static void test_home_rolling(void)
{
    static home_t h;

    /* a tilt alone takes it to the rim, every way, with no stars and no dizziness */
    for (int i = 0; i < 8; i++) {
        const float c = cosf(i * .7853982f), s = sinf(i * .7853982f);
        home_start(&h);
        const float v = tilted(&h, c, s, 1.6f);
        CHECK(h.far > 100 && v <= 701 && !h.bits && !h.dizzied, "tilted %d: %.0f px, %.0f px/s, %d effects, dizzy %d", i,
              (double)h.far, (double)v, h.bits, h.dizzied);
        /* level again it goes home by itself, after resting where it came to */
        tilted(&h, 0, 0, 1);
        CHECK(!at_home(&h), "tilted %d: it did not rest first", i);
        tilted(&h, 0, 0, 4);
        CHECK(at_home(&h), "tilted %d: 5 s later it is at %.2f %.2f", i, (double)h.w.b.x, (double)h.w.b.y);
    }

    /* a few degrees, or a jerk, are no more than a sway */
    home_start(&h);
    tilted(&h, .18f, 0, 3);
    CHECK(h.far < 1, "a small tilt rolled it %.1f px", (double)h.far);
    home_start(&h);
    tilted(&h, 1, 0, .2f);
    tilted(&h, 0, 0, 3);
    CHECK(h.far < 30 && at_home(&h), "a jerk took it %.1f px, and it is at %.2f", (double)h.far, (double)h.w.b.x);

    /* tilted to and fro it goes on and on */
    home_start(&h);
    float fastest = 0;
    for (int i = 0; i < 20; i++) fastest = fmaxf(fastest, tilted(&h, i & 1 ? -.8f : .8f, i % 3 ? .3f : -.3f, 1));
    CHECK(h.w.b.away && h.far > 100 && fastest > 200 && fastest <= 701 && !h.dizzied && !h.bits,
          "20 s of tilting: %.0f px, %.0f px/s, %d effects", (double)h.far, (double)fastest, h.bits);

    /* a tilt bends a throw, but gives it no stars of its own */
    home_start(&h);
    tilted(&h, 0, -1, .5f);
    carry(&h, 60, 0, .2f, false);
    tilted(&h, 1, 0, 6);
    home_mark(&h);
    tilted(&h, -1, 0, 3);
    CHECK(!h.w.b.free && !h.bits, "long after a throw: free %d, %d effects", h.w.b.free, h.bits);

    /* leaving home ends it, and so does the screen's sleep */
    for (int k = 0; k < 2; k++) {
        home_start(&h);
        carry(&h, 100, -20, .5f, true);
        if (k) {
            world_doze(&h.w);
            tilted(&h, 1, 0, 1.5f);
            world_wake(&h.w);
        } else {
            world_go(&h.w, VIEW_APPS, SCREEN_C, SCREEN_C);
            tilted(&h, 0, 0, .5f);
            world_go(&h.w, VIEW_HOME, SCREEN_C, SCREEN_C);
        }
        CHECK(!h.w.b.away && fabsf(h.w.b.x - HOME_X) < 2, "%s left it away from its place: x %.1f",
              k ? "sleep" : "leaving home", (double)h.w.b.x);
    }
}

/* the pixel on a screen with the focus timer in a given state */
static uint16_t timer_pixel(view_t view, bool run, float left, float total, int x, int y)
{
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
    static render_t r;
    static world_t w;
    world_init(&w, 0, 11);
    if (view != VIEW_HOME) world_go(&w, view, SCREEN_C, SCREEN_C);
    w.app.focus.run = run;
    w.app.focus.left = left;
    w.app.focus.total = total;
    w.app.focus.end_at = 1e9;
    w.wipe_at = -9;
    render_init(&r, fb, bg);
    world_step(&w, .016f);
    render_frame(&r, &w);
    return fb[y * SCREEN_PX + x];
}

static void test_timer_ring(void)
{
    /* home, three quarters left: the red ring is there only while the timer runs */
    const int hx = SCREEN_C + 225, hy = SCREEN_C;
    const uint16_t none = timer_pixel(VIEW_HOME, false, 1800, 1800, hx, hy);
    CHECK(timer_pixel(VIEW_HOME, true, 1500, 1800, hx, hy) != none, "home, running: no ring");
    CHECK(timer_pixel(VIEW_HOME, false, 1500, 1800, hx, hy) == none, "home, paused: the ring is still there");
    CHECK(timer_pixel(VIEW_HOME, false, 0, 1800, hx, hy) == none, "home, finished: the ring is still there");
    /* its own screen: paused, the big ring turns soft; running and never started it is red */
    const int fx = SCREEN_C + 204, fy = SCREEN_C;
    const uint16_t red = timer_pixel(VIEW_FOCUS, true, 1800, 2000, fx, fy);
    CHECK(timer_pixel(VIEW_FOCUS, false, 1800, 2000, fx, fy) != red, "Focus, paused: still red");
    CHECK(timer_pixel(VIEW_FOCUS, false, 1800, 1800, fx, fy) == red, "Focus, never started: not red");
}

/* Flappy's icon is the one drawn live: its Brick stands in the middle of its circle */
static void test_flappy_icon(void)
{
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
    static render_t r;
    static world_t w;
    world_init(&w, 0, 11);
    world_go(&w, VIEW_APPS, SCREEN_C, SCREEN_C);
    render_init(&r, fb, bg);
    for (int i = 0; i < 90; i++) world_step(&w, .016f);
    render_frame(&r, &w);
    float x, y;
    world_app_spot(VIEW_FLAPPY - VIEW_FIRST_APP, &x, &y);
    const uint16_t ground = fb[(int)(y - 30) * SCREEN_PX + (int)x];
    int x0 = SCREEN_PX, x1 = 0, y0 = SCREEN_PX, y1 = 0;
    for (int j = (int)y - 34; j <= (int)y + 34; j++)
        for (int i = (int)x - 34; i <= (int)x + 34; i++) {
            if (hypotf((float)i - x, (float)j - y) > 33 || fb[j * SCREEN_PX + i] == ground) continue;
            x0 = i < x0 ? i : x0, x1 = i + 1 > x1 ? i + 1 : x1;
            y0 = j < y0 ? j : y0, y1 = j + 1 > y1 ? j + 1 : y1;
        }
    CHECK(fabsf((x0 + x1) / 2.0f - x) <= 1 && fabsf((y0 + y1) / 2.0f - y) <= 1, "Flappy's Brick is off by %.1f, %.1f",
          (double)((x0 + x1) / 2.0f - x), (double)((y0 + y1) / 2.0f - y));
}
