/*
 * Draws fixed moments with the board's own drawing code, one PPM each. tools/compare.js sets
 * up the same moments in the mock. Usage: brick_snap <out dir>
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "pc.h"
#include "world.h"

static const char *out_dir;

static void save(const char *name, const world_t *w)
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

    w = at(SCENE_SUNSET, 5.0);
    w.view = VIEW_APPS;
    w.ring_at = 0;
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
    return 0;
}
