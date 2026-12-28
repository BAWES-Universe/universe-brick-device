/*
 * A hand for every screen, so that each can be played the same way again and again: by the speed
 * test on the PC (speed.c) and by the board's timing build (main/measure.c).
 */
#pragma once

#include <math.h>
#include <string.h>

#include "life.h"
#include "world.h"

typedef void (*hand_t)(world_t *w, int f);

/* What home has outside: nothing known yet, or a place, a moment and its weather. */
enum { SKY_NONE, SKY_NIGHT, SKY_RAIN, SKY_SNOW, SKY_STORM, SKY_PARTY, SKY_NOON };

static inline void set_sky(world_t *w, int sky)
{
    static const struct { place_t place; int16_t offset; int64_t utc; weather_t weather; int8_t temp; } AT[] = {
        [SKY_NIGHT] = { { 29.38f, 47.99f, LAND_KUWAIT, GROUND_SEA, 1 }, 180, 1798147800, WX_CLEAR, 17 },
        [SKY_RAIN] = { { 51.5f, -0.13f, LAND_LONDON, GROUND_GRASS, 0 }, 0, 1798124400, WX_RAIN, 8 },
        [SKY_SNOW] = { { 40.71f, -74.0f, LAND_NEWYORK, GROUND_SEA, 0 }, -300, 1798146000, WX_SNOW, -3 },
        [SKY_STORM] = { { 25.2f, 55.27f, LAND_DUBAI, GROUND_SEA, 1 }, 240, 1798140000, WX_STORM, 21 },
        [SKY_PARTY] = { { 48.85f, 2.35f, LAND_PARIS, GROUND_GRASS, 0 }, 60, 1798758000, WX_CLEAR, 4 },
        [SKY_NOON] = { { 30.04f, 31.24f, LAND_CAIRO, GROUND_SAND, 1 }, 120, 1798106400, WX_CLEAR, 38 },
    };
    if (!sky) return;
    const outside_t o = { .time_known = true, .utc = AT[sky].utc, .offset_min = AT[sky].offset,
                          .place = AT[sky].place, .weather_known = true, .weather = AT[sky].weather,
                          .temp = AT[sky].temp };
    world_set_outside(w, &o);
}

static inline void stroke(world_t *w, int f, float cx, float cy, float rx, float ry, int every, int down)
{
    const int at = f % every;
    const float a = 6.2831853f * (float)at / (float)down;
    const float x = cx + rx * sinf(a), y = cy + ry * cosf(a);
    if (at == 0) world_touch_down(w, x, y, w->now);
    else if (at < down) world_touch_move(w, x, y, w->now);
    else if (at == down) world_touch_up(w, w->now);
}

static inline void tap_at(world_t *w, float x, float y)
{
    world_touch_down(w, x, y, w->now);
    world_touch_up(w, w->now + .05);
}

/* the reference: home with the Brick picked up and carried slowly round, which sets nothing off */
static inline void home_hand(world_t *w, int f)
{
    if (f == 0) world_touch_down(w, 233, 262, w->now);
    else if (f < 6) world_touch_move(w, 233, 262 - 36.0f * f, w->now);
    else world_touch_move(w, 233 + 50 * sinf((f - 6) * .05f), 82 + 50 * (1 - cosf((f - 6) * .05f)), w->now);
}

/* playing with the Brick, the way the reaction mock's buttons act a finger out */
static inline void held_down(world_t *w, int f, int up, float x, float y)
{
    if (f == 0) world_touch_down(w, x, y, w->now);
    else if (f < up) world_touch_move(w, x, y, w->now);
    else if (f == up) world_touch_up(w, w->now);
}
static inline void tickle_hand(world_t *w, int f)
{
    const float t = f % 300 / 60.0f;
    held_down(w, f % 300, 144, 233 + 62 * sinf(t * 24), 262 + 10 * sinf(t * 5));
}
static inline void stroke_hand(world_t *w, int f)
{
    const float u = fmodf(f % 300 / 60.0f * .62f, 1), k = u < .5f ? u * 2 : 2 - u * 2;
    held_down(w, f % 300, 192, 167 + 132 * k, 228 + 8 * sinf(f % 300 / 20.0f));
}
static inline void poke_hand(world_t *w, int f)
{
    static const int at[4] = { 6, 39, 69, 99 };
    for (int i = 0; i < 4; i++) {
        if (f % 300 == at[i]) world_touch_down(w, 233 + (i * 70) % 50 - 20, 214, w->now);
        if (f % 300 == at[i] + 4) world_touch_up(w, w->now);
    }
}
static inline void throw_hand(world_t *w, int f)
{
    const int at = f % 150;
    if (at == 0) world_touch_down(w, 233, 262, w->now);
    else if (at < 15) world_touch_move(w, 233, 262, w->now);
    else if (at < 26) world_touch_move(w, 233 + 190 * (at - 15) / 10.0f, 262 - 150 * (at - 15) / 10.0f, w->now);
    else if (at == 26) world_touch_up(w, w->now);
}
static inline void shake_hand(world_t *w, int f) { if (f % 200 == 1) world_shake(w); }
static inline void menu_hand(world_t *w, int f) { stroke(w, f, 233, 233, 150, 150, 150, 90); }
static inline void tilt_hand(world_t *w, int f)
{
    const float x = .12f * sinf(f * .04f), y = .08f * sinf(f * .027f);
    world_set_gravity(w, x, y, sqrtf(1 - x * x - y * y), true);
}
static inline void draw_hand(world_t *w, int f) { stroke(w, f, 233, 233, 110, 80, 90, 75); }
static inline void music_hand(world_t *w, int f) { (void)w; (void)f; }
static inline void calc_hand(world_t *w, int f)
{
    static const float at[4][2] = { { 130, 200 }, { 233, 270 }, { 336, 200 }, { 233, 340 } };
    if (f % 30 == 0) tap_at(w, at[f / 30 % 4][0], at[f / 30 % 4][1]);
}
static inline void focus_hand(world_t *w, int f) { if (f == 10) tap_at(w, 233, 233); }
static inline void spin_hand(world_t *w, int f) { stroke(w, f, 233, 233, 120, 120, 100, 14); }
/* The spinner at set speeds, by the clock: a flick's speed depends on how fast frames come, so these
   are what runs are compared by. Sharp arms, blurred rings, and the change from one to the other and
   back (300 to 500 turns a minute, four seconds each way). */
static inline void spin_at(world_t *w, float rpm) { w->app.spin.v = rpm * (6.2831853f / 60); }
static inline void spin_slow_hand(world_t *w, int f) { (void)f; spin_at(w, 150); }
static inline void spin_change_hand(world_t *w, int f)
{
    const float u = fmodf(f / 240.0f, 2);
    spin_at(w, 300 + 200 * (u < 1 ? u : 2 - u));
}
static inline void spin_fast_hand(world_t *w, int f) { (void)f; spin_at(w, 900); }
static inline void flappy_hand(world_t *w, int f)
{
    if (f % 24 == 0 || (w->game.y > 260 && f % 8 == 0)) tap_at(w, 233, 233);
}
static inline void bubble_hand(world_t *w, int f) { stroke(w, f, 233, 233, 120, 90, 75, 45); }
static inline void controls_hand(world_t *w, int f) { stroke(w, f, 60, 233, 0, 90, 120, 60); }

/* what the board says about Wi-Fi: nothing, the time on home, or setup open with its code */
/* The sky changes under it every two seconds: the still picture is made again while home goes on. */
static inline void repaint_hand(world_t *w, int f)
{
    if (f % 120 == 5) set_sky(w, f % 240 == 5 ? SKY_SNOW : SKY_NOON);
}

static inline void net_state(world_t *w, view_t view, bool clock)
{
    netview_t v = { 0 };
    if (clock) { v.time_known = true; strcpy(v.time, "10:45"); }
    if (view == VIEW_SETUP) {
        v.stage = SETUP_SHOW;
        strcpy(v.name, "Brick-7F3K");
        strcpy(v.pass, "k7mx2qd9");
    }
    world_set_net(w, &v);
}
static inline void clock_hand(world_t *w, int f) { home_hand(w, f); }
static inline void charging_hand(world_t *w, int f) { home_hand(w, f); }
static inline void setup_hand(world_t *w, int f) { (void)w; (void)f; }

/* The link screen as a linking goes: the code, the question, then home with the Brick in front. */
static inline void link_hand(world_t *w, int f)
{
    if (f != 1 && f != 100 && f != 200) return;
    linkview_t v = w->link.v;
    if (f == 1) {
        v.stage = LINKV_CODE;
        strcpy(v.code, "482915");
        strcpy(v.url, "https://play.example.test/device#code=abcdefghijklmnopqrstuvwxyz012345");
    } else {
        v.stage = f == 100 ? LINKV_CONFIRM : LINKV_NONE;
        strcpy(v.owner, "Sam");
        v.n = 3;
        for (int i = 0; i < v.n; i++) {
            strcpy(v.brick[i].name, "Recipe Brick");
            v.brick[i].color = (uint8_t)i;
        }
        v.linked = v.online = f == 200;
        v.linked_rev += f == 200;
    }
    world_set_link(w, &v);
}
