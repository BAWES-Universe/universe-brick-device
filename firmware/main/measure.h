/*
 * The timing build only (idf.py -DBRICK_MEASURE=1): the board plays every screen by itself and writes
 * one line about each. It is never part of the Brick's normal program.
 */
#pragma once

#include <stdbool.h>

#include "esp_lcd_panel_ops.h"
#include "screen.h"

#define MEASURE_BRIGHT 20

/* Call once, with the screen's lock held, after screen_start(). */
void measure_start(screen_t *screen, esp_lcd_panel_handle_t panel);
/* The end of the board's input reader: starts each screen, moves its hand and writes its line. */
void measure_input(screen_in_t *in);
/* While this is true, nothing is saved. */
bool measure_running(void);
