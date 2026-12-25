/*
 * Draws fixed moments with the board's own drawing code, one PPM each. tools/compare.js sets
 * up the same moments in the mock. Usage: brick_snap <out dir>
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pc.h"
#include "sound.h"
#include "world.h"

static const char *out_dir;

static void save(const char *name, world_t *w)
{
    static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
    static render_t r;
    render_init(&r, fb, bg, pc_load_scene);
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
static world_t at(scene_t scene, double now)
{
    world_t w;
    world_init(&w, scene, 0, 1);
    w.now = now - .001;
    w.blink_t = 9;
    return w;
}

static void pose(const char *name, world_t w)
{
    world_step(&w, .001f);
    save(name, &w);
}

/* after the second press: while the unlink is being saved, and once it is */
static void link_gone(void)
{
    static const char *const name[] = { "65_unlinking", "66_unlinked" };
    for (int saved = 0; saved < 2; saved++) {
        world_t w = at(SCENE_SUNSET, 1.0);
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

    pose("01_sunset_rest", at(SCENE_SUNSET, 1.0));
    pose("02_night_rest", at(SCENE_NIGHT, 7.4));
    pose("03_rain_rest", at(SCENE_RAIN, 1.0));
    pose("04_black_rest", at(SCENE_BLACK, 1.0));

    w = at(SCENE_SUNSET, 1.0);
    w.blink_t = -.05f;
    pose("05_blink", w);

    w = at(SCENE_SUNSET, 1.0);
    w.b.q = .22f;
    pose("06_poked", w);

    w = at(SCENE_SUNSET, 1.3);
    w.b.pet = 1;
    pose("07_petted", w);

    w = at(SCENE_SUNSET, 1.0);
    w.b.tk = 1;
    pose("08_tickled", w);

    w = at(SCENE_SUNSET, 1.0);
    w.b.held = true;
    w.b.x = 170;
    w.b.y = 250;
    w.p = (brick_pointer_t){ .on = true, .x = 170, .y = 184 };
    pose("09_held", w);

    w = at(SCENE_NIGHT, 2.5);
    w.b.free = true;
    w.b.x = 300;
    w.b.y = 270;
    w.b.vx = 300;
    pose("10_flung_slow", w);

    w = at(SCENE_RAIN, 2.5);
    w.b.free = true;
    w.b.x = 160;
    w.b.y = 260;
    w.b.vx = -900;
    pose("11_flung_fast", w);

    w = at(SCENE_SUNSET, 1.0);
    w.dizzy = 2;
    pose("12_dizzy", w);

    w = at(SCENE_SUNSET, 1.0);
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
            w = at(SCENE_SUNSET, 2.0);
            if (moment[m].kind == 5) world_doze(&w);
            render_init(&pr, pfb, pbg, pc_load_scene);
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
    w = at(SCENE_NIGHT, 2.0);
    world_set_charge(&w, 57, CHARGE_BATTERY);
    world_set_charge(&w, 57, in);
    for (int i = 0; i < 150; i++) world_step(&w, 1.0f / 60);
    save("32_charging", &w);
    world_set_charge(&w, 100, CHARGE_CABLE | CHARGE_BATTERY | CHARGE_FULL);
    for (int i = 0; i < 90; i++) world_step(&w, 1.0f / 60);
    save("33_full", &w);
    w = at(SCENE_SUNSET, 2.0);
    world_set_charge(&w, 9, CHARGE_BATTERY);
    for (int i = 0; i < 6; i++) world_step(&w, 1.0f / 60);
    save("34_low", &w);
    w = at(SCENE_SUNSET, 2.0);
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

    w = at(SCENE_SUNSET, 5.0);
    world_go(&w, VIEW_APPS, SCREEN_C, 440);
    for (int i = 0; i < 60; i++) world_step(&w, 1.0f / 60);      /* the icons have to come in */
    save("14_apps", &w);
    w.sel = 0;
    save("15_apps_picked", &w);

    w = at(SCENE_SUNSET, 3.0);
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
    w = at(SCENE_SUNSET, 1.0);
    w.dozing = true;
    w.nbits = 2;
    w.bits[0] = (brick_bit_t){ 291, 170, 0, 0, 1, 8, 5 };
    w.bits[1] = (brick_bit_t){ 300, 112, 0, 0, 1, 8, 5 };
    pose("19_dozing", w);

    static uint8_t ink[INK_PX * INK_PX];
    w = at(SCENE_SUNSET, 1.0);
    world_go(&w, VIEW_BALANCE, 233, 233);
    w.wipe_at = -9;
    w.app.bal = (balance_t){ .x = 70, .y = -52, .best = 2.4f, .shown_tenths = 42, .press = -1, .ring_age = 9 };
    save("20_balance", &w);
    w.app.level_used = true, w.app.bal.say = LEVEL_SET, w.app.bal.say_left = 1, w.app.bal.ring_age = .15f;
    w.app.bal.x = w.app.bal.y = 0, w.app.bal.hold = 1.6f, w.app.bal.best = 0;
    save("20b_level_set", &w);

    w = at(SCENE_SUNSET, 1.0);
    world_set_ink(&w, ink);
    world_go(&w, VIEW_DRAW, 233, 233);
    w.wipe_at = -9;
    save("21_draw", &w);

    w.app.draw = (draw_t){ .color = 3, .any = true, .live = true, .woke = 0 };
    w.app.draw.bx = 140, w.app.draw.by = 101, w.app.draw.bw = 188, w.app.draw.bh = 218;
    w.now = 4.0;
    w.wipe_at = -9;
    save("22_draw_awake", &w);

    w = at(SCENE_SUNSET, 2.0);
    world_go(&w, VIEW_MUSIC, 233, 233);
    w.wipe_at = -9;
    static int16_t heard[2205];
    music_play(0);
    sound_render(heard, 2205, 22050);
    world_step(&w, 1.0f / 30);        /* the bars move with the world, a few dozen times a second */
    save("23_music_playing", &w);
    music_pause();
    link_gone();
    save("24_music_paused", &w);

    w = at(SCENE_SUNSET, 1.0);
    world_go(&w, VIEW_CALC, 233, 233);
    w.wipe_at = -9;
    w.app.calc.op = CALC_MUL;
    strcpy(w.app.calc.s, "1234.5");
    save("25_calculator", &w);

    w = at(SCENE_SUNSET, 1.0);
    world_go(&w, VIEW_FOCUS, 233, 233);
    w.wipe_at = -9;
    save("26_focus_ready", &w);
    w.app.focus.run = true;
    w.app.focus.left = 1122;
    save("27_focus_running", &w);

    w = at(SCENE_SUNSET, 1.0);
    world_go(&w, VIEW_SPINNER, 233, 233);
    w.wipe_at = -9;
    w.app.spin.a = .5f;
    save("28_spinner", &w);
    w.app.spin.v = 60, w.app.spin.a = 1.1f;
    save("28b_spinner_fast", &w);

    w = at(SCENE_SUNSET, 1.0);
    world_go(&w, VIEW_BUBBLES, 233, 233);
    w.wipe_at = -9;
    w.nbits = 0;
    for (int i = 0; i < 6; i++) w.app.bubbles.b[i * 5 + 2].gone = true, w.app.bubbles.b[i * 5 + 2].popped = 5;
    save("29_bubbles", &w);

    w = at(SCENE_SUNSET, 1.0);
    world_go(&w, VIEW_CONTROLS, 233, 20);
    w.wipe_at = -9;
    w.app.ctl.battery = 82;
    save("30_controls", &w);

    /* the timer and the music showing round the rim at home */
    w = at(SCENE_NIGHT, 2.0);
    w.app.focus.run = true;
    w.app.focus.left = 900;
    music_play(1);
    pose("31_home_timer_and_music", w);
    music_pause();
    link_gone();
    return 0;
}
