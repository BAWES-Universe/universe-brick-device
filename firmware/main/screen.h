/*
 * Puts the Brick on an LVGL display: one full-screen canvas, the finger, and a frame timer.
 * Uses only LVGL, so the tests run this same file on a pretend screen.
 */
#pragma once

#include <stdint.h>

#include "lvgl.h"
#include "render.h"
#include "world.h"

#define SCREEN_FRAME_MS 16

typedef struct {
    world_t *world;
    render_t *render;
    lv_obj_t *canvas;
    uint32_t last_tick;
    /* called before each frame, to pass in tilt and shakes */
    void (*before_frame)(world_t *w);
    /* counted since the last screen_take_stats */
    uint32_t frames, updates, worst_ms;
} screen_t;

/* fb must be SCREEN_PX * SCREEN_PX * 2 bytes. Call with the LVGL lock held. */
void screen_start(screen_t *s, lv_obj_t *parent, world_t *w, render_t *r,
                  void (*before_frame)(world_t *));
/* Call with the LVGL lock held. */
void screen_take_stats(screen_t *s, uint32_t *frames, uint32_t *updates, uint32_t *worst_ms);
