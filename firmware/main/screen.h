/*
 * Puts the Brick on an LVGL display: one full-screen canvas, the finger, and a frame timer.
 * Uses only LVGL, so the tests run this same file on a pretend screen.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "power.h"
#include "render.h"
#include "world.h"

#define SCREEN_FRAME_MS 16

/* What the board tells each frame */
typedef struct {
    float tilt_x, tilt_y;   /* -1..1 */
    bool shaken;            /* true once per shake */
    bool moved;             /* true if it moved since the last frame */
    bool button;            /* the side button is down */
    double seconds;         /* a steady clock, for telling a short press from a long one */
    float level_x, level_y; /* true tilt from level, -1..1 */
    float face_z;           /* gravity across the screen, in g */
    int battery;            /* percent, -1 if it cannot be read; only when has_battery */
    bool has_battery;
} screen_in_t;

/* What the board does for the screen. Called from the LVGL task only. */
typedef struct {
    void (*input)(screen_in_t *in);
    void (*brightness)(int percent);
    bool (*panel)(panel_cmd_t cmd);     /* false: the screen chip did not take it */
} screen_board_t;

typedef struct {
    world_t *world;
    render_t *render;
    lv_obj_t *canvas;
    lv_timer_t *timer;
    uint32_t last_tick;
    screen_board_t board;   /* any of these may be NULL */
    power_t power;
    int lit;                /* the brightness last sent */
    bool finger_down, touched;      /* touched: a finger arrived or moved since the last frame */
    bool pressed;                   /* a finger arrived since the last frame */
    int finger_x, finger_y;         /* where it last moved to */
    uint32_t finger_still_ms;
    bool touch_swallowed;           /* this finger only woke it */
    bool button_swallowed;          /* this press only woke it */
    bool alarm_due;                 /* the timer ended and the screen is not yet lit for it */
    uint32_t nudge_ms;
    int nudge;                      /* which of four places the picture sits in */
    /* counted since the last screen_take_stats */
    uint32_t frames, updates, worst_ms;
} screen_t;

/* fb must be SCREEN_PX * SCREEN_PX * 2 bytes. Call with the LVGL lock held. */
void screen_start(screen_t *s, lv_obj_t *parent, world_t *w, render_t *r, const screen_board_t *board);
/* Call with the LVGL lock held. */
void screen_take_stats(screen_t *s, uint32_t *frames, uint32_t *updates, uint32_t *worst_ms);
