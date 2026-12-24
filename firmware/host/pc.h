/* A pretend 466x466 screen and finger for running the board's screen code on a PC. */
#pragma once

#include "lvgl.h"
#include "render.h"

extern uint16_t pc_panel[SCREEN_PX * SCREEN_PX];   /* what the glass would be showing */

extern int pc_odd_windows;   /* windows the real panel would refuse */
extern int pc_flushes;       /* pieces sent to the glass so far */
void pc_jump(uint32_t ms);   /* time passes with nothing running, as in a stall */
uint32_t pc_clock(void);
void pc_load_scene(scene_t scene, uint16_t *dst);
/* The board's two hooks for sending the picture, pretended: what is sent lands in pc_panel. */
uint16_t *pc_strip(void);
bool pc_send(int x0, int y0, int x1, int y1, uint16_t *px);
extern int pc_sends_to_fail, pc_strips_to_fail;    /* the next so many do not work */
/* Starts LVGL with the pretend screen and finger; call once. */
lv_display_t *pc_display_start(void);
/* Lets time pass, with the finger where it was last put. */
void pc_run(uint32_t ms);
void pc_finger(int x, int y, bool down);
