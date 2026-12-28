/*
 * The board keeps no whole picture: it paints each changed area in strips and sends those. Here
 * every screen and every reaction is played, and each strip is held against the whole picture
 * painted the old way. They must match to the pixel, through packing and turning too.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blur_rows.h"
#include "hands.h"
#include "pc.h"
#include "render.h"
#include "sound.h"

static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
/* the same screen drawn with every row of the still picture written out */
static uint16_t ref_fb[SCREEN_PX * SCREEN_PX], ref_bg[SCREEN_PX * SCREEN_PX];
static render_t ref;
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

/* Repaint the entire visible disc from the live list. A missing change in the margin
   of a tile would escape a test of just the strips that were sent. */
static void check_weather(const char *name, int frame)
{
    for (int k = 0; k < r.nrects; k++) {
        const rect_t a = r.rects[k];
        checks++;
        if ((a.x0 > a.x1 || a.y0 > a.y1 || ((a.x0 | a.y0 | (a.x1 + 1) | (a.y1 + 1)) & 1)) && failed++ < 10)
            printf("FAIL %s frame %d: bad panel window %d,%d to %d,%d\n", name, frame, a.x0, a.y0, a.x1, a.y1);
    }
    for (int y = 0; y < SCREEN_PX; y += STRIP_LINES) {
        const int end = y + STRIP_LINES < SCREEN_PX ? y + STRIP_LINES : SCREEN_PX;
        render_strip(&r, (rect_t){ 0, y, SCREEN_PX - 1, end - 1 }, strip);
        for (int j = y; j < end; j++) {
            const int dy = j - SCREEN_C, radius = SCREEN_C + 3;    /* include the burn-in nudge */
            const int reach = (int)sqrt(radius * radius - dy * dy);
            const int x = reach < SCREEN_C ? SCREEN_C - reach : 0;
            const int w = reach < SCREEN_C ? reach * 2 + 1 : SCREEN_PX;
            checks++;
            if (memcmp(&strip[(j - y) * SCREEN_PX + x], &fb[j * SCREEN_PX + x], w * sizeof *fb) && failed++ < 10)
                printf("FAIL %s frame %d: missed change on row %d\n", name, frame, j);
        }
    }
}

static const struct { const char *name; view_t view; hand_t hand; int sky; } SCREEN[] = {
    { "home", VIEW_HOME, home_hand, SKY_NONE }, { "night", VIEW_HOME, home_hand, SKY_NIGHT },
    { "rain", VIEW_HOME, home_hand, SKY_RAIN }, { "snow", VIEW_HOME, home_hand, SKY_SNOW },
    { "thunder", VIEW_HOME, home_hand, SKY_STORM }, { "new year", VIEW_HOME, home_hand, SKY_PARTY },
    { "noon", VIEW_HOME, home_hand, SKY_NOON }, { "thrown in snow", VIEW_HOME, throw_hand, SKY_SNOW },
    { "new picture", VIEW_HOME, repaint_hand, SKY_NOON }, { "app menu", VIEW_APPS, menu_hand, SKY_NONE },
    { "balance", VIEW_BALANCE, tilt_hand, SKY_NONE }, { "draw", VIEW_DRAW, draw_hand, SKY_NONE },
    { "music", VIEW_MUSIC, music_hand, SKY_NONE }, { "calculator", VIEW_CALC, calc_hand, SKY_NONE },
    { "focus", VIEW_FOCUS, focus_hand, SKY_NONE }, { "spinner", VIEW_SPINNER, spin_hand, SKY_NONE },
    { "spin slow", VIEW_SPINNER, spin_slow_hand, SKY_NONE }, { "spin change", VIEW_SPINNER, spin_change_hand, SKY_NONE },
    { "spin fast", VIEW_SPINNER, spin_fast_hand, SKY_NONE },
    { "flappy", VIEW_FLAPPY, flappy_hand, SKY_NONE }, { "bubbles", VIEW_BUBBLES, bubble_hand, SKY_NONE },
    { "controls", VIEW_CONTROLS, controls_hand, SKY_NONE }, { "home clock", VIEW_HOME, clock_hand, SKY_NONE },
    { "wifi setup", VIEW_SETUP, setup_hand, SKY_NONE }, { "charging", VIEW_HOME, charging_hand, SKY_NONE },
    { "tickled", VIEW_HOME, tickle_hand, SKY_NONE }, { "stroked", VIEW_HOME, stroke_hand, SKY_NONE },
    { "poked", VIEW_HOME, poke_hand, SKY_NONE }, { "thrown", VIEW_HOME, throw_hand, SKY_NONE },
    { "shaken", VIEW_HOME, shake_hand, SKY_NONE }, { "dozing", VIEW_HOME, NULL, SKY_NONE },
    { "linking", VIEW_LINK, link_hand, SKY_NONE },
    { "thrown in rain", VIEW_HOME, throw_hand, SKY_RAIN },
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

/*
 * An app opening from the ring sends only what changed on the black, so what the board has then
 * (fb, written only where rects say) must still be the whole of what there is to see.
 */
static long biggest;
static void opening(void)
{
    static world_t w, before;
    static const struct { float x, y; } FROM[] = { { 233, 70 }, { 386, 320 }, { 80, 140 } };
    for (size_t i = 0; i < sizeof SCREEN / sizeof SCREEN[0]; i++) {
        const view_t view = SCREEN[i].view;
        if (view == VIEW_HOME || view == VIEW_APPS || SCREEN[i].hand == spin_slow_hand || SCREEN[i].hand == spin_fast_hand
            || SCREEN[i].hand == spin_change_hand)
            continue;
        for (size_t from = 0; from < sizeof FROM / sizeof FROM[0]; from++)
            for (int slow = 0; slow < 2; slow++) {
                world_init(&w, 0, 5);
                memset(ink, 0, sizeof ink);
                for (int y = 120; y < 340; y++) memset(&ink[y * INK_PX + 200], 3, 60);     /* a drawing kept */
                world_set_ink(&w, ink);
                render_init(&r, fb, bg);
                render_init(&ref, ref_fb, ref_bg);
                ref.write_flat = true;
                world_go(&w, VIEW_APPS, 233, 440);
                net_state(&w, view, false);
                for (int f = 0; f < 45; f++) {
                    world_step(&w, 1.0f / 60);
                    before = w;
                    render_frame(&r, &w);
                    render_frame(&ref, &before);
                }
                world_go(&w, view, FROM[from].x, FROM[from].y);
                for (int f = 0; f < 24; f++) {
                    world_step(&w, slow ? .035f : 1.0f / 60);
                    before = w;
                    render_frame(&r, &w);
                    render_frame(&ref, &before);
                    if (memcmp(fb, ref_fb, sizeof fb) && failed++ < 10)
                        printf("FAIL opening %s frame %d: a row not kept is wrong\n", SCREEN[i].name, f);
                    checks++;
                    for (int k = 0; k < r.nrects; k++) check_area(SCREEN[i].name, f, r.rects[k], fb);
                    check_weather(SCREEN[i].name, f);
                    if (f) continue;
                    long sent = 0;
                    for (int k = 0; k < r.nrects; k++)
                        sent += (long)(r.rects[k].x1 - r.rects[k].x0 + 1) * (r.rects[k].y1 - r.rects[k].y0 + 1);
                    checks++;
                    if (sent > biggest) biggest = sent;
                    if (sent > SCREEN_PX * SCREEN_PX * 3 / 4 && failed++ < 10)
                        printf("FAIL opening %s: the first frame sends %ld pixels\n", SCREEN[i].name, sent);
                }
            }
    }
}

int main(void)
{
    static world_t w;
    blur_rows();
    music_play(0);
    for (size_t i = 0; i < sizeof SCREEN / sizeof SCREEN[0]; i++) {
        world_init(&w, 0, 5);
        set_sky(&w, SCREEN[i].sky);
        memset(ink, 0, sizeof ink);
        world_set_ink(&w, ink);
        render_init(&r, fb, bg);
        render_init(&ref, ref_fb, ref_bg);
        ref.write_flat = true;
        if (SCREEN[i].view != VIEW_HOME) world_go(&w, SCREEN[i].view, 233, SCREEN[i].view == VIEW_APPS ? 440 : 233);
        net_state(&w, SCREEN[i].view, SCREEN[i].hand == clock_hand);
        if (SCREEN[i].hand == charging_hand) world_set_charge(&w, 57, CHARGE_CABLE | CHARGE_BATTERY | CHARGE_CHARGING);
        if (!SCREEN[i].hand) world_doze(&w);
        static int16_t heard[512];
        for (int f = 0; f < 600; f++) {
            if (SCREEN[i].hand) SCREEN[i].hand(&w, f);
            sound_render(heard, 267, 16000);
            world_step(&w, 1.0f / 60);
            static world_t before;      /* drawing takes notes of what it has drawn */
            before = w;
            render_frame(&r, &w);
            /* a row said to be of one colour is filled and never written to the still picture: it
               must look as it would if it were */
            render_frame(&ref, &before);
            if (memcmp(fb, ref_fb, sizeof fb) && failed++ < 10) printf("FAIL %s frame %d: a flat row is wrong\n", SCREEN[i].name, f);
            checks++;
            for (int k = 0; k < r.nrects; k++) check_area(SCREEN[i].name, f, r.rects[k], fb);
            if (w.living.sky.weather == WX_SNOW || w.living.sky.weather == WX_RAIN || w.living.sky.weather == WX_STORM)
                check_weather(SCREEN[i].name, f);
            /* and now and then all of it, as the board sends it after a nudge or a wake */
            /* (not while a new sky is being painted in, a part at a time) */
            if (f % 97 == 0 && (w.view != VIEW_HOME || (r.made < 0 && r.have_picture == w.living.picture))) {
                render_init(&fresh, whole, whole_bg);
                render_frame(&fresh, &w);
                check_area(SCREEN[i].name, f, (rect_t){ 0, 0, SCREEN_PX - 1, SCREEN_PX - 1 }, whole);
            }
        }
    }
    opening();
    printf("opening: the most a first frame sends is %ld pixels\n", biggest);
    printf("strips: %ld pieces, %ld checks, %ld failed\n", pieces, checks, failed);
    return failed != 0;
}
