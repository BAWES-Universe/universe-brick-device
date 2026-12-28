/*
 * What the touch chip said, kept until the drawing task asks. The chip is read in a task of its
 * own, and the drawing task looks once a frame: a finger that came and went in between is still
 * seen, press first, then where it moved to, then the lift. Plain C, no locking: the board file
 * holds one around each call.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define TOUCH_LATCH_ROOM 8
#define TOUCH_FAILS_UP 3        /* reads in a row that fail before a finger is taken to be gone */

typedef struct {
    int16_t x, y;
    bool down;
} touch_state_t;

typedef struct {
    struct {
        touch_state_t state;
        bool move;          /* a finger already down going somewhere else: a later one replaces it */
    } wait[TOUCH_LATCH_ROOM];       /* what has not been handed over, oldest first */
    int first, count;
    int fails;
    touch_state_t now;      /* as the chip last said */
    touch_state_t given;    /* as last handed over */
} touch_latch_t;

/* A good read: whether a finger is down, and where (ignored for a lift, which is where it was). */
void touch_latch_put(touch_latch_t *l, bool down, int x, int y);
/* A read that failed: nothing changes, until too many in a row lift the finger. */
void touch_latch_fail(touch_latch_t *l);
/* Worth reading again without waiting for the chip to call: a read has just failed. */
bool touch_latch_retry(const touch_latch_t *l);
/* The next thing to show the screen: the oldest not yet given, else the same as before. */
touch_state_t touch_latch_take(touch_latch_t *l);
bool touch_latch_waiting(const touch_latch_t *l);
