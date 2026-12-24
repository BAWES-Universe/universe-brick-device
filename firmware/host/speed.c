/*
 * How fast is every screen? Plays each one for 5 s with a typical finger, with and without a
 * song, and prints the time to draw a frame (against a fixed yardstick) and the share of the screen
 * sent. It fails when a screen sends more than 40% on average or draws more than LIMIT times as
 * long as the yardstick.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "pc.h"
#include "render_int.h"
#include "sound.h"
#include "world.h"

#define FRAMES 300
#define RUNS 9              /* each frame's best of these, so that a busy PC does not count */
#define SENT_LIMIT 40.0
#define LIMIT 3.0
/* The spinner is one shape most of the screen wide that turns: all the rest of its screen costs
   2.5 times home by itself, so it is held to this instead */
#define SPIN_LIMIT 5.5
/* Held at the speed where the sharp arms fade into the blur, they jump half a turn of their own
   between frames: where they were and where they are now are both sent, and the rings with each
   step of the fade. It is measured here to be seen, at the figure it has always had. */
#define CHANGE_SENT 50.0
/* A Brick being played with has its own limits on what is sent, from the brief: under 45% on
   average, and no frame over 60%. */
#define FUN_SENT 45.0
#define FUN_WORST 60.0

static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
static render_t r;
static uint8_t ink[INK_PX * INK_PX];

static double ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

#include "hands.h"

static const struct { const char *name; view_t view; hand_t hand; double limit; bool fun; } SCREEN[] = {
    { "home", VIEW_HOME, home_hand, LIMIT, false }, { "app menu", VIEW_APPS, menu_hand, LIMIT, false }, { "balance", VIEW_BALANCE, tilt_hand, LIMIT, false },
    { "draw", VIEW_DRAW, draw_hand, LIMIT, false }, { "music", VIEW_MUSIC, music_hand, LIMIT, false }, { "calculator", VIEW_CALC, calc_hand, LIMIT, false },
    { "focus", VIEW_FOCUS, focus_hand, LIMIT, false }, { "spinner", VIEW_SPINNER, spin_hand, SPIN_LIMIT, false },
    { "spin slow", VIEW_SPINNER, spin_slow_hand, SPIN_LIMIT, false }, { "spin change", VIEW_SPINNER, spin_change_hand, SPIN_LIMIT, false },
    { "spin fast", VIEW_SPINNER, spin_fast_hand, SPIN_LIMIT, false }, { "flappy", VIEW_FLAPPY, flappy_hand, LIMIT, false },
    { "bubbles", VIEW_BUBBLES, bubble_hand, LIMIT, false }, { "controls", VIEW_CONTROLS, controls_hand, LIMIT, false },
    { "home clock", VIEW_HOME, clock_hand, LIMIT, false }, { "wifi setup", VIEW_SETUP, setup_hand, LIMIT, false },
    { "charging", VIEW_HOME, charging_hand, LIMIT, false },
    { "tickled", VIEW_HOME, tickle_hand, LIMIT, true }, { "stroked", VIEW_HOME, stroke_hand, LIMIT, true },
    { "poked", VIEW_HOME, poke_hand, LIMIT, true }, { "thrown", VIEW_HOME, throw_hand, LIMIT, true },
    { "shaken", VIEW_HOME, shake_hand, LIMIT, true },
};

typedef struct { double draw, draw_worst, sent, sent_worst; } cost_t;

/*
 * The yardstick: a fixed piece of work of the painters' kind, about what home took to draw in 0.5.4.
 * Screens are held against this and not against home itself, which has since become several times
 * quicker and would make every other screen look slow.
 */
#define YARD_PIXELS 32000
static double yardstick(void)
{
    static uint16_t px[YARD_PIXELS];
    static volatile float at = 3.5f;
    double best = 1e9;
    for (int run = 0; run < 200; run++) {
        const double began = ms();
        const float dy = at;
        for (int i = 0; i < YARD_PIXELS; i++) {
            const float dx = (float)(i & 511) - 233, d = sqrtf(dx * dx + dy * dy);
            blend(&px[i], 0x7BEF, (int)d & 255);
        }
        const double took = ms() - began;
        if (took < best) best = took;
    }
    return best;
}

static cost_t play(view_t view, hand_t hand, bool song)
{
    static double best[FRAMES];
    cost_t c = { 0 };
    for (int f = 0; f < FRAMES; f++) best[f] = 1e9;
    for (int run = 0; run < RUNS; run++) {
        static world_t w;
        static int16_t heard[512];
        world_init(&w, SCENE_SUNSET, 0, 5);
        memset(ink, 0, sizeof ink);
        world_set_ink(&w, ink);
        sound_reset();
        sound_set_volume(.5f);
        if (song) music_play(0);
        if (view != VIEW_HOME) world_go(&w, view, 233, view == VIEW_APPS ? 440 : 233);
        net_state(&w, view, hand == clock_hand);
        if (hand == charging_hand) world_set_charge(&w, 57, CHARGE_CABLE | CHARGE_BATTERY | CHARGE_CHARGING);
        for (int f = 0; f < 60; f++) {      /* past the way in */
            sound_render(heard, 267, 16000);
            world_step(&w, 1.0f / 60);
        }
        render_init(&r, fb, bg, pc_load_scene);
        render_frame(&r, &w);
        double sent = 0, most = 0;
        for (int f = 0; f < FRAMES; f++) {
            hand(&w, f);
            sound_render(heard, 267, 16000);
            world_step(&w, 1.0f / 60);
            const double a = ms();
            render_frame(&r, &w);
            const double d = ms() - a;
            if (d < best[f]) best[f] = d;
            double s = 0;
            for (int i = 0; i < r.nrects; i++)
                s += (double)(r.rects[i].x1 - r.rects[i].x0 + 1) * (r.rects[i].y1 - r.rects[i].y0 + 1);
            s = 100 * s / (SCREEN_PX * SCREEN_PX);
            sent += s / FRAMES;
            /* a screen opened by the finger itself is one whole picture, not this screen's pace */
            if (s > most && w.view == view) most = s;
        }
        c.sent = sent;
        c.sent_worst = most;
    }
    for (int f = 0; f < FRAMES; f++) {
        c.draw += best[f] / FRAMES;
        if (best[f] > c.draw_worst) c.draw_worst = best[f];
    }
    return c;
}

int main(int argc, char **argv)     /* a screen's name plays only that one, for profiling */
{
    play(VIEW_HOME, home_hand, false);      /* a cold processor would flatter every screen */
    int failed = 0;
    printf("%-11s %-5s | drawing ms: average  worst  x yard | screen sent: average  worst\n", "screen", "");
    for (size_t i = 0; i < sizeof SCREEN / sizeof SCREEN[0]; i++)
        for (int song = 0; song < 2; song++) {
            if (argc > 1 && strcmp(argv[1], SCREEN[i].name)) continue;
            /* the yardstick again for each, so that both are timed at the same speed of this PC */
            const double yard = yardstick();
            const cost_t c = play(SCREEN[i].view, SCREEN[i].hand, song);
            const double times = c.draw / yard;
            const bool over = c.sent > (SCREEN[i].fun ? FUN_SENT : SCREEN[i].hand == spin_change_hand ? CHANGE_SENT : SENT_LIMIT) || times > SCREEN[i].limit
                              || (SCREEN[i].fun && c.sent_worst > FUN_WORST);
            failed += over;
            printf("%-11s %-5s |             %7.3f %6.3f  %6.1f |              %6.1f%% %5.0f%%%s\n", SCREEN[i].name,
                   song ? "song" : "quiet", c.draw, c.draw_worst, times, c.sent, c.sent_worst, over ? "  TOO SLOW" : "");
        }
    printf("%d over the limits (%.0f%% sent on average, %.0f times the yardstick, spinner %.1f)\n", failed, SENT_LIMIT,
           LIMIT, SPIN_LIMIT);
    return failed != 0;
}
