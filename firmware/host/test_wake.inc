/*
 * Waking, from made-up readings of the accelerometer: the board's motion and lift code is fed as the
 * board feeds it, and the screen code runs on what comes out. The tracks are models, not recordings.
 */
#include "batch.h"
#include "wake.h"

typedef struct { float x, y, z; } v3_t;
typedef v3_t (*wake_track_t)(float t);

/* 600 ms when every reading was fetched at once; in batches it may be one batch later, no more */
#define LIFT_WITHIN_MS (600 + MOTION_BATCH_MS)

static struct {
    wake_track_t at;             /* NULL: no track, the tests set board.in by hand */
    motion_t motion;
    wake_t wake;
    uint32_t started, fed;  /* ms on the pretend clock */
    uint32_t seed;
} rig;

static float noise(float amount)
{
    rig.seed = rig.seed * 1103515245u + 12345u;
    return amount * ((float)(rig.seed >> 16 & 0x7FFF) / 16383.5f - 1);
}

/* what the motion task does between two frames of the screen */
static void rig_feed(void)
{
    if (!rig.at) return;
    const uint32_t now = pc_clock();
    /* with the screen off the sensor keeps its readings, and they come several at once */
    const bool dark = !power_draws(&ps.power);
    if (dark && now - rig.fed < MOTION_BATCH_MS) return;
    const uint32_t step = dark ? BATCH_SAMPLE_US / 1000 : MOTION_READ_AWAKE_MS;
    for (;;) {
        if (now - rig.fed < step) break;
        rig.fed += step;
        v3_t a = rig.at((float)(rig.fed - rig.started) / 1000);
        a.x += noise(.006f);
        a.y += noise(.006f);
        a.z += noise(.006f);
        const float dt = (float)step / 1000;
        if (motion_feed(&rig.motion, a.x, a.y, a.z, dt)) board.in.shaken = true;
        if (rig.motion.moving) board.in.moved = true;
        const int lift = wake_feed(&rig.wake, a.x, a.y, a.z, dt);
        if (lift) board.in.lift = lift;
        board.in.jolted = wake_jolted(&rig.wake);
        board.in.face_z = rig.motion.face_z;
        board.in.in_hand = rig.motion.in_hand;
        board.in.gravity_x = rig.motion.gravity_x;
        board.in.gravity_y = rig.motion.gravity_y;
    }
}

static void rig_play(wake_track_t at, uint32_t from)
{
    rig.at = at;
    rig.started = rig.fed = pc_clock();
    rig.seed = from;
}

#define DEG (3.14159265f / 180)

/* held or lying so that the glass is `up` degrees from facing straight up, its lower edge down */
static v3_t held(float up)
{
    return (v3_t){ sinf(up * DEG), 0, cosf(up * DEG) };
}

/* a step every .55 s: the heel lands, and the body rises and falls */
static float step_at(float t, float rate, float hard)
{
    const float u = fmodf(t * rate, 1);
    return (u < .22f ? hard * sinf(u / .22f * 3.14159265f) : 0) - hard * .25f + .08f * sinf(t * rate * 6.2831853f);
}

/* in a front trouser pocket, glass outwards: upright, and swinging with the thigh */
static v3_t thigh(float t, float mean, float swing, float stride, float hard)
{
    const float flex = (mean + swing * sinf(t * stride * 6.2831853f)) * DEG;
    v3_t a = { cosf(flex), 0, sinf(flex) };
    const float k = 1 + step_at(t, stride * 2, hard);
    a.x *= k, a.y *= k, a.z *= k;
    a.y += .12f * sinf(t * stride * 6.2831853f + 1) + noise(.05f);
    a.z += noise(.05f);
    return a;
}

static v3_t pocket_walk(float t) { return thigh(t, 8, 25, .9f, .45f); }
static v3_t pocket_stairs(float t) { return thigh(t, 28, 36, .75f, .6f); }

/* loose in a bag: tumbling slowly through every way up, and bounced */
static v3_t bag_walk(float t)
{
    const float a = t * .31f + 1.4f * sinf(t * .13f), b = 1.9f * sinf(t * .071f) + .6f * sinf(t * .53f);
    v3_t g = { sinf(a) * cosf(b), sinf(b), cosf(a) * cosf(b) };
    const float k = 1 + step_at(t, 1.8f, .35f);
    g.x = g.x * k + noise(.05f);
    g.y = g.y * k + noise(.05f);
    g.z = g.z * k + noise(.05f);
    return g;
}

/* a minute's walk, then sat down: the thigh goes level, and so the glass faces up; a shift now and then */
static v3_t sits_down(float t)
{
    if (t < 60) return pocket_walk(t);
    const float u = fminf(1, (t - 60) / 1.2f), flex = 8 + 77 * (1 - cosf(u * 3.14159265f)) / 2;
    float shift = fmodf(t, 41) < 1 ? 7 * sinf(fmodf(t, 41) * 3.14159265f) : 0;
    v3_t a = { cosf((flex + shift) * DEG), 0, sinf((flex + shift) * DEG) };
    if (u >= 1 && t < 61.5f) a.z += .3f;         /* into the chair */
    return a;
}

/* sat in a car with it in the pocket: the road, the bumps, braking and corners */
static v3_t driving(float t)
{
    v3_t a = held(5);
    a.z += .05f * sinf(t * 23 * 6.2831853f) + noise(.04f) + (fmodf(t, 7.3f) < .08f ? .3f : 0);
    const float turn = fmodf(t, 31);
    if (turn < 5) a.y += .3f * sinf(turn / 5 * 3.14159265f);
    const float brake = fmodf(t + 11, 47);
    if (brake < 3) a.x += .35f * sinf(brake / 3 * 3.14159265f);
    return a;
}

/* ---- picking it up to look: at 2 s, over `lift_s`, to `to` degrees from face up */
static struct { float to, lift_s, from; bool pocket; } look;

static v3_t picked(float t)
{
    const float u = t < 2 ? 0 : fminf(1, (t - 2) / look.lift_s), e = (1 - cosf(u * 3.14159265f)) / 2;
    const float angle = look.from + (look.to - look.from) * e;
    v3_t a = held(angle);
    if (u > 0 && u < 1) a.z += .22f * sinf(u * 6.2831853f) * sinf(u * 3.14159265f);       /* up and stop */
    if (u >= 1) {                                                   /* a hand, never quite still */
        a.x += .012f * sinf(t * 9 * 6.2831853f) + .01f * sinf(t * 1.3f);
        a.y += .012f * sinf(t * 8 * 6.2831853f);
    }
    return a;
}

/* cloth and a palm: resting and sliding on the glass, never gone again at once */
static void cloth_for(uint32_t ms)
{
    const uint32_t end = pc_clock() + ms;
    uint32_t dice = 99;
    while ((int32_t)(end - pc_clock()) > 0) {
        dice = dice * 1103515245u + 12345u;
        const int x = 150 + (int)(dice >> 8 & 127), y = 150 + (int)(dice >> 16 & 127);
        pc_finger(x, y, true);
        if (dice & 1) pc_run(800 + (dice >> 4 & 4095));
        else
            for (int i = 1; i <= 20; i++) {
                pc_finger(x + i * 4, y + i * 2, true);
                pc_run(60);
            }
        pc_finger(x, y, false);
        pc_run(3000 + (dice >> 6 & 8191));
    }
}

/* asleep on a table by itself, or put off by the button, knowing which way up is */
static void rest_then(bool off, uint32_t seed_value)
{
    rig.at = NULL;
    power_up(seed_value);
    pw.app.ctl.up_votes = FACE_VOTES_MAX;
    board.in.face_z = 1;
    motion_init(&rig.motion);
    wake_init(&rig.wake);
    if (off) {
        pc_run(500);
        press_power(100);
        pc_run(1500);
    } else {
        to_sleep();
    }
    CHECK(ps.power.state == POWER_ASLEEP, "setup: %s", power_name(&ps.power));
}

/* ten minutes of a track: how often it lit, and how long it was lit for in all */
static int carried(wake_track_t at, bool cloth, uint32_t *lit_ms)
{
    const int before = board.wakes;
    rig_play(at, 7);
    uint32_t lit = 0;
    for (int i = 0; i < 600; i++) {
        if (cloth && i % 20 == 0) {
            const uint32_t from = pc_clock();
            cloth_for(12000);
            if (board.light) lit += pc_clock() - from;
            i += (int)((pc_clock() - from) / 1000);
        } else {
            pc_run(1000);
            if (board.light) lit += 1000;
        }
    }
    rig.at = NULL;
    if (lit_ms) *lit_ms = lit;
    return board.wakes - before;
}

/* a turn made while the sensor did not answer is not a lift, however long after it the Brick comes to rest */
static int lifted_after(float gap_s)
{
    static wake_t k;
    wake_init(&k);
    const v3_t was = held(80), is = held(30);
    for (int i = 0; i < 200; i++) wake_feed(&k, was.x, was.y, was.z, .01f);
    int lift = wake_feed(&k, is.x, is.y, is.z, gap_s);
    for (int i = 0; i < 100 && !lift; i++) lift = wake_feed(&k, is.x, is.y, is.z, .01f);
    return lift;
}

/* turned a while ago and only now coming to rest: readings missed just then still count as time gone,
   so a turn that is by now too old is not taken for a lift */
static int lifted_late(float gap_s)
{
    static wake_t k;
    wake_init(&k);
    const v3_t was = held(80), is = held(30);
    for (int i = 0; i < 200; i++) wake_feed(&k, was.x, was.y, was.z, .01f);
    for (int i = 0; i < 100; i++) wake_feed(&k, is.x * 1.3f, is.y * 1.3f, is.z * 1.3f, .01f);  /* jolting */
    for (int i = 0; i < 100 && k.held_s < .2f; i++) wake_feed(&k, is.x, is.y, is.z, .01f);
    int lift = wake_feed(&k, is.x, is.y, is.z, gap_s);
    for (int i = 0; i < 100 && !lift; i++) lift = wake_feed(&k, is.x, is.y, is.z, .01f);
    return lift;
}

static void test_wake_tracks(void)
{
    CHECK(lifted_after(.01f) == 1, "no lift with no reading missed");
    CHECK(lifted_after(3) == 0, "a lift told three seconds late");
    CHECK(lifted_late(.01f) == 1, "no lift for a turn made a second and a half before");
    CHECK(lifted_late(.5f) == 0, "an old turn told as a lift after half a second without readings");

    static const struct { const char *name; wake_track_t at; } track[] = {
        { "walking, trouser pocket", pocket_walk }, { "walking, bag", bag_walk }, { "stairs", pocket_stairs },
        { "sitting down", sits_down }, { "driving", driving },
    };
    for (int i = 0; i < (int)(sizeof track / sizeof track[0]); i++)
        for (int cloth = 0; cloth < 2; cloth++) {
            uint32_t lit = 0;
            rest_then(false, 80 + (uint32_t)i);
            const int dozed = carried(track[i].at, cloth, &lit);
            CHECK(dozed <= 1, "%s%s, dozed off: lit %d times", track[i].name, cloth ? " with cloth" : "", dozed);
            rest_then(true, 90 + (uint32_t)i);
            const int off = carried(track[i].at, cloth, NULL);
            CHECK(off == 0, "%s%s, put off: lit %d times", track[i].name, cloth ? " with cloth" : "", off);
            printf("  10 minutes %s%s: dozed, lit %d times for %u s in all; put off, %d\n", track[i].name,
                   cloth ? ", cloth on the glass" : "", dozed, (unsigned)(lit / 1000), off);
        }

    /* lit while carried: the walking does not keep it on */
    rest_then(false, 70);
    tap_to_wake();
    rig_play(pocket_walk, 3);
    uint32_t on = 0;
    while (ps.power.state != POWER_ASLEEP && on < 600000) {
        pc_run(500);
        on += 500;
    }
    rig.at = NULL;
    CHECK(on <= 65000, "walking kept a lit screen on for %u s", (unsigned)(on / 1000));
    printf("  lit by a tap, then walked with: off after %u s\n", (unsigned)(on / 1000));

    /* looking at it: off a table, and out of a pocket */
    for (int pocket = 0; pocket < 2; pocket++) {
        int good = 0;
        uint32_t slowest = 0;
        for (int i = 0; i < 10; i++) {
            look.pocket = pocket;
            look.from = pocket ? 88 : 0;
            look.to = pocket ? 28.0f + 3.3f * (float)i : 30.0f + 3.3f * (float)i;
            look.lift_s = .4f + .06f * (float)i;
            rig.at = NULL;
            rest_then(false, 100 + (uint32_t)i);
            if (pocket) {       /* upright in the pocket, a while since it last moved */
                board.in.face_z = 0;
                pc_run(100);
            }
            rig_play(picked, 11 + (uint32_t)i);
            pc_run((uint32_t)((2 + look.lift_s) * 1000));
            const bool early = board.light > 0;
            uint32_t ms = 0;
            while (!board.light && ms < 2000) {
                pc_run(10);
                ms += 10;
            }
            rig.at = NULL;
            if (early) ms = 0;
            if (ms <= LIFT_WITHIN_MS) good++;
            if (ms > slowest) slowest = ms;
        }
        CHECK(good >= 9, "%s: lit within %d ms %d of 10, slowest %u ms", pocket ? "out of a pocket" : "off a table",
              LIFT_WITHIN_MS, good, (unsigned)slowest);
        printf("  lifted to look %s: lit within %d ms %d of 10, slowest %u ms after it came to rest\n",
               pocket ? "out of a pocket" : "off a table", LIFT_WITHIN_MS, good, (unsigned)slowest);
    }
    /* not knowing which way is up, a lift does nothing */
    look.from = 0, look.to = 45, look.lift_s = .6f;
    rest_then(false, 120);
    pw.app.ctl.up_votes = 0;
    rig_play(picked, 5);
    pc_run(5000);
    rig.at = NULL;
    CHECK(ps.power.state == POWER_ASLEEP, "lifted with the up side unknown: lit");
}
