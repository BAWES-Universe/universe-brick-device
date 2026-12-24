/*
 * The board keeps no whole picture: it paints each changed area in strips and sends those. Here
 * every screen and every reaction is played, and each strip is held against the whole picture
 * painted the old way. They must match to the pixel, through packing and turning too.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blur_rows.h"
#include "hands.h"
#include "pc.h"
#include "render.h"
#include "sound.h"

static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
static uint16_t strip[SCREEN_PX * STRIP_LINES] __attribute__((aligned(4)));
static uint8_t ink[INK_PX * INK_PX];
static render_t r;
static long checks, failed, pieces;

/* A second renderer that paints everything from nothing: what all of it should look like now. */
static uint16_t whole[SCREEN_PX * SCREEN_PX], whole_bg[SCREEN_PX * SCREEN_PX];
static render_t fresh;

static void check_area(const char *name, int frame, rect_t a, const uint16_t *picture)
{
    const int w = a.x1 - a.x0 + 1;
    for (int y = a.y0; y <= a.y1; y += STRIP_LINES) {
        const int h = a.y1 - y + 1 < STRIP_LINES ? a.y1 - y + 1 : STRIP_LINES;
        const rect_t piece = { a.x0, (int16_t)y, a.x1, (int16_t)(y + h - 1) };
        memset(strip, 0xA5, sizeof strip);
        render_strip(&r, piece, strip);
        bool same = true, outside = false;
        for (int j = 0; j < STRIP_LINES; j++)
            for (int x = 0; x < SCREEN_PX; x++) {
                const bool in = j < h && x >= a.x0 && x <= a.x1;
                if (in) same &= strip[j * SCREEN_PX + x] == picture[(y + j) * SCREEN_PX + x];
                else outside |= strip[j * SCREEN_PX + x] != 0xA5A5;
            }
        strip_pack(strip, a.x0, w, h);
        bool packed = true;
        for (int j = 0; j < h; j++)
            for (int x = 0; x < w; x++) {
                const uint16_t v = strip[j * w + x];
                packed &= (uint16_t)(v >> 8 | v << 8) == picture[(y + j) * SCREEN_PX + a.x0 + x];
            }
        checks += 3;
        pieces++;
        if (!same || outside || !packed) {
            if (failed++ < 10)
                printf("FAIL %s frame %d, piece %d,%d %dx%d: %s%s%s\n", name, frame, a.x0, y, w, h, same ? "" : "pixels differ ",
                       outside ? "painted outside itself " : "", packed ? "" : "packed wrong");
        }
    }
}

static const struct { const char *name; view_t view; hand_t hand; scene_t scene; } SCREEN[] = {
    { "home", VIEW_HOME, home_hand, SCENE_SUNSET }, { "night", VIEW_HOME, home_hand, SCENE_NIGHT },
    { "rain", VIEW_HOME, home_hand, SCENE_RAIN }, { "app menu", VIEW_APPS, menu_hand, SCENE_SUNSET },
    { "balance", VIEW_BALANCE, tilt_hand, SCENE_SUNSET }, { "draw", VIEW_DRAW, draw_hand, SCENE_SUNSET },
    { "music", VIEW_MUSIC, music_hand, SCENE_SUNSET }, { "calculator", VIEW_CALC, calc_hand, SCENE_SUNSET },
    { "focus", VIEW_FOCUS, focus_hand, SCENE_SUNSET }, { "spinner", VIEW_SPINNER, spin_hand, SCENE_SUNSET },
    { "spin slow", VIEW_SPINNER, spin_slow_hand, SCENE_SUNSET }, { "spin change", VIEW_SPINNER, spin_change_hand, SCENE_SUNSET },
    { "spin fast", VIEW_SPINNER, spin_fast_hand, SCENE_SUNSET },
    { "flappy", VIEW_FLAPPY, flappy_hand, SCENE_SUNSET }, { "bubbles", VIEW_BUBBLES, bubble_hand, SCENE_SUNSET },
    { "controls", VIEW_CONTROLS, controls_hand, SCENE_SUNSET }, { "home clock", VIEW_HOME, clock_hand, SCENE_SUNSET },
    { "wifi setup", VIEW_SETUP, setup_hand, SCENE_SUNSET }, { "charging", VIEW_HOME, charging_hand, SCENE_SUNSET },
    { "tickled", VIEW_HOME, tickle_hand, SCENE_SUNSET }, { "stroked", VIEW_HOME, stroke_hand, SCENE_SUNSET },
    { "poked", VIEW_HOME, poke_hand, SCENE_SUNSET }, { "thrown", VIEW_HOME, throw_hand, SCENE_SUNSET },
    { "shaken", VIEW_HOME, shake_hand, SCENE_SUNSET }, { "dozing", VIEW_HOME, NULL, SCENE_SUNSET },
    { "linking", VIEW_LINK, link_hand, SCENE_SUNSET },
};

/* the blur's table of row ends is what a square root says */
static void blur_rows(void)
{
    for (int k = 0; k < 196; k++)
        for (int edge = 0; edge < 20; edge++) {
            const double rad = 44 + edge * 8, dy = k + .5, in = rad * rad - dy * dy;
            checks++;
            if (BLUR_END[k][edge] != (in > 0 ? (int)floor(sqrt(in) + .5) : 0) && failed++ < 10)
                printf("FAIL blur row %d edge %d\n", k, edge);
        }
}

int main(void)
{
    static world_t w;
    blur_rows();
    music_play(0);
    for (size_t i = 0; i < sizeof SCREEN / sizeof SCREEN[0]; i++) {
        world_init(&w, SCREEN[i].scene, 0, 5);
        memset(ink, 0, sizeof ink);
        world_set_ink(&w, ink);
        render_init(&r, fb, bg, pc_load_scene);
        if (SCREEN[i].view != VIEW_HOME) world_go(&w, SCREEN[i].view, 233, SCREEN[i].view == VIEW_APPS ? 440 : 233);
        net_state(&w, SCREEN[i].view, SCREEN[i].hand == clock_hand);
        if (SCREEN[i].hand == charging_hand) world_set_charge(&w, 57, CHARGE_CABLE | CHARGE_BATTERY | CHARGE_CHARGING);
        if (!SCREEN[i].hand) world_doze(&w);
        static int16_t heard[512];
        for (int f = 0; f < 600; f++) {
            if (SCREEN[i].hand) SCREEN[i].hand(&w, f);
            sound_render(heard, 267, 16000);
            world_step(&w, 1.0f / 60);
            render_frame(&r, &w);
            /* a row said to be of one colour is filled and not copied, so it must be */
            for (int y = 0; y < SCREEN_PX; y++) {
                if (!r.flat[y]) continue;
                int x = 0;
                while (x < SCREEN_PX && bg[y * SCREEN_PX + x] == r.flat_color) x++;
                if (x < SCREEN_PX && failed++ < 10) printf("FAIL %s frame %d: row %d is not flat\n", SCREEN[i].name, f, y);
            }
            checks++;
            for (int k = 0; k < r.nrects; k++) check_area(SCREEN[i].name, f, r.rects[k], fb);
            /* and now and then all of it, as the board sends it after a nudge or a wake */
            if (f % 97 == 0) {
                render_init(&fresh, whole, whole_bg, pc_load_scene);
                render_frame(&fresh, &w);
                check_area(SCREEN[i].name, f, (rect_t){ 0, 0, SCREEN_PX - 1, SCREEN_PX - 1 }, whole);
            }
        }
    }
    printf("strips: %ld pieces, %ld checks, %ld failed\n", pieces, checks, failed);
    return failed != 0;
}
