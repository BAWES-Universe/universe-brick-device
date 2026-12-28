/*
 * Draws fixed moments with the board's own drawing code, one PPM each. tools/compare.js sets
 * up the same moments in the mock. Usage: brick_snap <out dir>
 */
#include <math.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pc.h"
#include "sound.h"
#include "city.h"
#include "life.h"
#include "world.h"

static const char *out_dir;

static void save(const char *name, world_t *w)
{
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
    static render_t r;
    render_init(&r, fb, bg);
    render_frame(&r, w);

    char path[600];
    snprintf(path, sizeof path, "%s/%s.ppm", out_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(1);
    }
    bool ok = fprintf(f, "P6\n%d %d\n255\n", SCREEN_PX, SCREEN_PX) > 0;
    for (int i = 0; i < SCREEN_PX * SCREEN_PX; i++) {
        const uint16_t c = fb[i];
        const unsigned red = c >> 11, green = (c >> 5) & 63, blue = c & 31;
        const unsigned char rgb[3] = { (unsigned char)(red << 3 | red >> 2), (unsigned char)(green << 2 | green >> 4),
                                       (unsigned char)(blue << 3 | blue >> 2) };
        ok = ok && fwrite(rgb, 1, 3, f) == 3;
    }
    if (fclose(f) != 0 || !ok) {
        fprintf(stderr, "could not write %s\n", path);
        exit(1);
    }
}

/* a resting world at clock time `now`, stepped once so the pose is worked out */
static world_t at(double now)
{
    world_t w;
    world_init(&w, 0, 1);
    w.now = now - .001;
    w.blink_t = 9;
    return w;
}

static void pose(const char *name, world_t w)
{
    world_step(&w, .001f);
    save(name, &w);
}

/* one moment of the living background: a city by its name in the table (NULL: nowhere in it), a
   local date and time, the weather and the warmth */
static void living(const char *name, const char *city, int offset_min, int month, int day, int hour, int minute,
                   weather_t weather, int temp, bool awake)
{
    int number = 0;
    for (int i = 0; city && i < city_count(); i++) {
        int n;
        if (!strcmp(city_at(i, &n), city)) number = n;
    }
    if (city && !number) {
        fprintf(stderr, "no city %s\n", city);
        exit(1);
    }
    struct tm local = { .tm_year = (month < 6 ? 2027 : 2026) - 1900, .tm_mon = month - 1, .tm_mday = day,
                        .tm_hour = hour, .tm_min = minute };
    outside_t o = { .time_known = true, .utc = (int64_t)timegm(&local) - offset_min * 60,
                    .offset_min = (int16_t)offset_min, .weather_known = true, .weather = (uint8_t)weather,
                    .temp = (int8_t)temp };
    city_place(number, "", offset_min, &o.place);
    world_t w = at(2.35);
    w.living.asleep = !awake;
    world_set_outside(&w, &o);
    w.net.v.time_known = true;
    char clock[32];
    snprintf(clock, sizeof clock, "%d:%02d", (hour + 11) % 12 + 1, minute);
    memcpy(w.net.v.time, clock, sizeof w.net.v.time - 1);
    world_step(&w, .001f);
    save(name, &w);
}

static void living_all(void)
{
    static const struct { const char *tag, *city; int offset, temp; } CITY[] = {
        { "kuwait", "Kuwait City", 180, 24 }, { "dubai", "Dubai", 240, 27 }, { "riyadh", "Riyadh", 180, 22 },
        { "cairo", "Cairo", 120, 21 }, { "london", "London", 0, 9 }, { "paris", "Paris", 60, 8 },
        { "newyork", "New York", -300, 3 }, { "beijing", "Beijing", 480, -3 }, { "tokyo", "Tokyo", 540, 10 },
        { "town", NULL, 0, 18 },
    };
    for (size_t i = 0; i < sizeof CITY / sizeof *CITY; i++) {
        char name[48];
        snprintf(name, sizeof name, "city_%s_day", CITY[i].tag);
        living(name, CITY[i].city, CITY[i].offset, 12, 24, 13, 0, WX_CLEAR, CITY[i].temp, true);
        snprintf(name, sizeof name, "city_%s_night", CITY[i].tag);
        living(name, CITY[i].city, CITY[i].offset, 12, 24, 21, 0, WX_CLEAR, CITY[i].temp, true);
    }
    /* the mock's eight moments */
    living("moment_1", "Kuwait City", 180, 12, 24, 7, 0, WX_CLEAR, 19, true);
    living("moment_2", "Kuwait City", 180, 7, 15, 13, 0, WX_CLEAR, 46, true);
    living("moment_3", "Kuwait City", 180, 2, 20, 19, 45, WX_CLEAR, 22, true);
    living("moment_4", "London", 0, 12, 24, 15, 0, WX_RAIN, 11, true);
    living("moment_5", "New York", -300, 12, 24, 16, 0, WX_SNOW, -3, true);
    living("moment_6", "Beijing", 480, 12, 24, 10, 0, WX_CLEAR, 2, true);
    living("moment_7", "Paris", 60, 12, 24, 21, 0, WX_CLEAR, 16, true);
    living("moment_8", "Dubai", 240, 12, 24, 23, 30, WX_CLEAR, 24, false);
}

/* hold to talk: each thing it shows */
static void talk_all(void)
{
    static talkview_t v;
    world_t w = at(3.0);
    w.clock = 100;
    w.talk.stage = TALKUI_LISTEN;
    w.talk.began = 97;
    static const uint8_t BARS[TALKUI_BARS] = { 40, 120, 230, 170, 250, 90, 160 };
    memcpy(w.talk.bars, BARS, sizeof BARS);
    pose("40_talk_listening", w);
    w.talk.began = 100 - TALKUI_MOST_S + 3;
    pose("41_talk_counting_down", w);

    w.talk.stage = TALKUI_WAIT;
    w.talk.view = &v;
    w.talk.turn = v.id = 1;
    v.stage = TALKV_CONNECTING;
    w.talk.began = 99;
    pose("42_talk_connecting", w);
    v.stage = TALKV_THINKING;
    pose("43_talk_thinking", w);
    w.talk.began = 80;
    pose("44_talk_still_on_it", w);

    w.talk.stage = TALKUI_ANSWER;
    w.talk.began = 99;
    w.talk.voice = 180;
    w.talk.played_asked = true;
    v.stage = TALKV_ANSWER;
    v.caption_shown = true;
    snprintf(v.caption, sizeof v.caption, "%s", "Kuwait City is warm today and clear all evening.");
    pose("45_talk_answer", w);
    snprintf(v.caption, sizeof v.caption, "%s",
             "Voici la recette : d\xc3\xa9" "layez la farine, ajoutez les \xc5\x93ufs, puis le lait petit \xc3\xa0 "
             "petit. \xc3\x87" "a co\xc3\xbbte 3 \xe2\x82\xac \xc3\xa0 peu pr\xc3\xa8s. Se\xc3\xb1or, \xc3\x9c" "ber, \xc3\x85se.");
    pose("46_talk_answer_accents", w);
    w.talk.progress = 900;
    v.more = true;
    pose("47_talk_answer_last_page", w);
    v.more = false;
    v.caption_shown = false;
    v.caption[0] = 0;
    pose("48_talk_answer_not_shown", w);

    w.talk.stage = TALKUI_SAID;
    static const struct { int said; const char *name; } SAY[] = {
        { SAID_HOLD, "50_talk_hold" }, { SAID_NO_WIFI, "51_talk_no_wifi" }, { SAID_NOT_LINKED, "52_talk_not_linked" },
        { SAID_NOT_HEARD, "53_talk_not_heard" }, { SAID_LIMIT, "54_talk_limit" }, { SAID_NEEDS_OK, "55_talk_needs_ok" },
        { SAID_PAGE, "56_talk_page_ready" },
    };
    for (size_t i = 0; i < sizeof SAY / sizeof *SAY; i++) {
        w.talk.said = (uint8_t)SAY[i].said;
        pose(SAY[i].name, w);
    }
}

static void link_question(void)
{
    static const struct { const char *owner, *name; int bricks; } ASK[] = {
        { "Jordan", "60_link_question", 1 }, { "Jordan Al-Sample", "61_link_question_two_names", 3 },
        { "account WMWM", "62_link_question_code", 4 }, { "Mohammed Al-Abdulrahman", "63_link_question_long_name", 4 },
        { "Alexandria Montgomery-Featherstonehaugh", "64_link_question_longest_name", 2 },
    };
    for (size_t i = 0; i < sizeof ASK / sizeof *ASK; i++) {
        world_t w = at(1.0);
        w.view = VIEW_LINK;
        linkview_t *v = &w.link.v;
        v->stage = LINKV_CONFIRM;
        snprintf(v->owner, sizeof v->owner, "%s", ASK[i].owner);
        v->n = (uint8_t)ASK[i].bricks;
        for (int k = 0; k < v->n; k++) {
            snprintf(v->brick[k].name, sizeof v->brick[k].name, "Pip");
            v->brick[k].color = (uint8_t)k;
        }
        pose(ASK[i].name, w);
    }
}

/* after the second press: while the unlink is being saved, and once it is */
static void link_gone(void)
{
    static const char *const name[] = { "65_unlinking", "66_unlinked" };
    for (int saved = 0; saved < 2; saved++) {
        world_t w = at(1.0);
        w.view = VIEW_LINK;
        w.link.page = LINKPAGE_GONE;
        w.link.v.gone_rev = (uint16_t)saved;
        pose(name[saved], w);
    }
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    out_dir = argv[1];
    world_t w;

    living_all();
    talk_all();
    link_question();
    link_gone();

    w = at(1.0);
    w.blink_t = -.05f;
    pose("05_blink", w);

    w = at(1.0);
    w.b.q = .22f;
    pose("06_poked", w);

    w = at(1.3);
    w.b.pet = 1;
    pose("07_petted", w);

    w = at(1.0);
    w.b.tk = 1;
    pose("08_tickled", w);

    w = at(1.0);
    w.b.held = true;
    w.b.x = 170;
    w.b.y = 250;
    w.p = (brick_pointer_t){ .on = true, .x = 170, .y = 184 };
    pose("09_held", w);

    w = at(2.5);
    w.b.free = true;
    w.b.x = 300;
    w.b.y = 270;
    w.b.vx = 300;
    pose("10_flung_slow", w);

    w = at(2.5);
    w.b.free = true;
    w.b.x = 160;
    w.b.y = 260;
    w.b.vx = -900;
    pose("11_flung_fast", w);

    w = at(1.0);
    w.dizzy = 2;
    pose("12_dizzy", w);

    w = at(1.0);
    w.p = (brick_pointer_t){ .on = true, .x = 390, .y = 120 };
    pose("13_eyes_follow", w);

    /* played with: the moments the reaction mock shows */
    {
        static uint16_t pfb[SCREEN_PX * SCREEN_PX], pbg[SCREEN_PX * SCREEN_PX];
        static render_t pr;
        static const struct { const char *name; int kind, frame; } moment[] = {
            { "40_tickled_giggle", 0, 34 }, { "41_tickled_fit", 0, 100 }, { "42_phew", 0, 240 }, { "43_stroked", 1, 60 },
            { "44_in_love", 1, 135 }, { "45_poked", 2, 17 }, { "46_somersault", 2, 122 }, { "47_thrown", 3, 33 },
            { "48_shaken", 4, 40 }, { "49_asleep", 5, 150 },
        };
        for (size_t m = 0; m < sizeof moment / sizeof moment[0]; m++) {
            w = at(2.0);
            if (moment[m].kind == 5) world_doze(&w);
            render_init(&pr, pfb, pbg);
            for (int f = 0; f <= moment[m].frame; f++) {
                const float t = f / 60.0f;
                if (moment[m].kind == 0) {
                    const float x = 233 + 62 * sinf(t * 24), y = 262 + 10 * sinf(t * 5);
                    if (f == 0) world_touch_down(&w, x, y, w.now);
                    else if (f < 144) world_touch_move(&w, x, y, w.now);
                    else if (f == 144) world_touch_up(&w, w.now);
                } else if (moment[m].kind == 1) {
                    const float u = fmodf(t * .62f, 1), k = u < .5f ? u * 2 : 2 - u * 2;
                    const float x = 167 + 132 * k, y = 228 + 8 * sinf(t * 3);
                    if (f == 0) world_touch_down(&w, x, y, w.now);
                    else world_touch_move(&w, x, y, w.now);
                } else if (moment[m].kind == 2) {
                    static const int hit[4] = { 6, 39, 69, 99 };
                    for (int i = 0; i < 4; i++) {
                        if (f == hit[i]) world_touch_down(&w, 233 + (i * 70) % 50 - 20, 214, w.now);
                        if (f == hit[i] + 4) world_touch_up(&w, w.now);
                    }
                } else if (moment[m].kind == 3) {
                    if (f == 0) world_touch_down(&w, 233, 262, w.now);
                    else if (f < 15) world_touch_move(&w, 233, 262, w.now);
                    else if (f < 26) world_touch_move(&w, 233 + 190 * (f - 15) / 10.0f, 262 - 150 * (f - 15) / 10.0f, w.now);
                    else if (f == 26) world_touch_up(&w, w.now);
                } else if (moment[m].kind == 4 && f == 1) {
                    world_shake(&w);
                }
                world_step(&w, 1.0f / 60);
                render_frame(&pr, &w);
            }
            save(moment[m].name, &w);
        }
    }

    /* the cable: home while it charges and when it is full, a low battery, an app, the controls */
    const unsigned in = CHARGE_CABLE | CHARGE_BATTERY | CHARGE_CHARGING;
    w = at(2.0);
    world_set_charge(&w, 57, CHARGE_BATTERY);
    world_set_charge(&w, 57, in);
    for (int i = 0; i < 150; i++) world_step(&w, 1.0f / 60);
    save("32_charging", &w);
    world_set_charge(&w, 100, CHARGE_CABLE | CHARGE_BATTERY | CHARGE_FULL);
    for (int i = 0; i < 90; i++) world_step(&w, 1.0f / 60);
    save("33_full", &w);
    w = at(2.0);
    world_set_charge(&w, 9, CHARGE_BATTERY);
    for (int i = 0; i < 6; i++) world_step(&w, 1.0f / 60);
    save("34_low", &w);
    w = at(2.0);
    world_set_charge(&w, 57, CHARGE_BATTERY);
    world_go(&w, VIEW_SPINNER, SCREEN_C, SCREEN_C);
    world_set_charge(&w, 57, in);
    for (int i = 0; i < 60; i++) world_step(&w, 1.0f / 60);
    save("35_charging_in_app", &w);
    world_go(&w, VIEW_MUSIC, SCREEN_C, SCREEN_C);
    for (int i = 0; i < 180; i++) world_step(&w, 1.0f / 60);
    save("36_charging_music", &w);
    world_go(&w, VIEW_CONTROLS, SCREEN_C, SCREEN_C);
    for (int i = 0; i < 60; i++) world_step(&w, 1.0f / 60);
    save("37_charging_controls", &w);

    w = at(5.0);
    world_go(&w, VIEW_APPS, SCREEN_C, 440);
    for (int i = 0; i < 60; i++) world_step(&w, 1.0f / 60);      /* the icons have to come in */
    save("14_apps", &w);
    w.sel = 0;
    save("15_apps_picked", &w);

    w = at(3.0);
    w.view = VIEW_FLAPPY;
    w.game.y = 210;
    for (int i = 0; i < WALLS; i++) {
        w.game.wall[i].x = 430 + i * 190.0f;
        w.game.wall[i].gap = (float)(215 + (i * 47) % 60 - 20);
    }
    save("16_game_ready", &w);

    w.game.run = true;
    w.game.v = -200;
    w.game.y = 235;
    w.game.score = 12;
    w.game.wall[0].x = 96;
    w.game.wall[0].gap = 230;
    w.game.wall[1].x = 286;
    w.game.wall[1].gap = 262;
    w.game.wall[2].x = 476;
    w.game.wall[2].gap = 200;
    save("17_game_flying", &w);

    w.game.run = false;
    w.game.dead = true;
    w.game.v = 500;
    w.game.y = 330;
    w.game.wall[0].x = 190;
    save("18_game_over", &w);

    /* asleep: shown at full brightness here; on the device the light is turned down */
    w = at(1.0);
    w.dozing = true;
    w.nbits = 2;
    w.bits[0] = (brick_bit_t){ 291, 170, 0, 0, 1, 8, 5 };
    w.bits[1] = (brick_bit_t){ 300, 112, 0, 0, 1, 8, 5 };
    pose("19_dozing", w);

    static uint8_t ink[INK_PX * INK_PX];
    w = at(1.0);
    world_go(&w, VIEW_BALANCE, 233, 233);
    w.wipe_at = -9;
    w.app.bal = (balance_t){ .x = 70, .y = -52, .best = 2.4f, .shown_tenths = 42, .press = -1, .ring_age = 9 };
    save("20_balance", &w);
    w.app.level_used = true, w.app.bal.say = LEVEL_SET, w.app.bal.say_left = 1, w.app.bal.ring_age = .15f;
    w.app.bal.x = w.app.bal.y = 0, w.app.bal.hold = 1.6f, w.app.bal.best = 0;
    save("20b_level_set", &w);

    w = at(1.0);
    world_set_ink(&w, ink);
    world_go(&w, VIEW_DRAW, 233, 233);
    w.wipe_at = -9;
    save("21_draw", &w);

    w.app.draw = (draw_t){ .color = 3, .any = true, .live = true, .woke = 0 };
    w.app.draw.bx = 140, w.app.draw.by = 101, w.app.draw.bw = 188, w.app.draw.bh = 218;
    w.now = 4.0;
    w.wipe_at = -9;
    save("22_draw_awake", &w);

    w = at(2.0);
    world_go(&w, VIEW_MUSIC, 233, 233);
    w.wipe_at = -9;
    static int16_t heard[2205];
    music_play(0);
    sound_render(heard, 2205, 22050);
    world_step(&w, 1.0f / 30);        /* the bars move with the world, a few dozen times a second */
    save("23_music_playing", &w);
    music_pause();
    save("24_music_paused", &w);

    w = at(1.0);
    world_go(&w, VIEW_CALC, 233, 233);
    w.wipe_at = -9;
    w.app.calc.op = CALC_MUL;
    strcpy(w.app.calc.s, "1234.5");
    save("25_calculator", &w);

    w = at(1.0);
    world_go(&w, VIEW_FOCUS, 233, 233);
    w.wipe_at = -9;
    save("26_focus_ready", &w);
    w.app.focus.run = true;
    w.app.focus.left = 1122;
    save("27_focus_running", &w);

    w = at(1.0);
    world_go(&w, VIEW_SPINNER, 233, 233);
    w.wipe_at = -9;
    w.app.spin.a = .5f;
    save("28_spinner", &w);
    w.app.spin.v = 60, w.app.spin.a = 1.1f;
    save("28b_spinner_fast", &w);

    w = at(1.0);
    world_go(&w, VIEW_BUBBLES, 233, 233);
    w.wipe_at = -9;
    w.nbits = 0;
    for (int i = 0; i < 6; i++) w.app.bubbles.b[i * 5 + 2].gone = true, w.app.bubbles.b[i * 5 + 2].popped = 5;
    save("29_bubbles", &w);

    w = at(1.0);
    world_go(&w, VIEW_CONTROLS, 233, 20);
    w.wipe_at = -9;
    w.app.ctl.battery = 82;
    save("30_controls", &w);

    /* the timer and the music showing round the rim at home */
    w = at(2.0);
    w.app.focus.run = true;
    w.app.focus.left = 900;
    music_play(1);
    pose("31_home_timer_and_music", w);
    music_pause();
    return 0;
}
