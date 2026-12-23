/* A pretend 466x466 screen and finger for running the board's screen code on a PC. */
#pragma once

#include "lvgl.h"
#include "render.h"

extern uint16_t pc_panel[SCREEN_PX * SCREEN_PX];   /* what the glass would be showing */

extern int pc_odd_windows;   /* windows the real panel would refuse */
void pc_load_scene(scene_t scene, uint16_t *dst);
/* Starts LVGL with the pretend screen and finger; call once. */
lv_display_t *pc_display_start(void);
/* Lets time pass, with the finger where it was last put. */
void pc_run(uint32_t ms);
void pc_finger(int x, int y, bool down);
