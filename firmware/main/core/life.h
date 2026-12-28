/*
 * The living background's clock: what the sky shows now, what the Brick has on, and its nights.
 * The board (or a test) says what it is like outside; world_step does the rest. Plain C.
 */
#pragma once

#include "world.h"

/* What it is like outside, as often as the board likes. Turns the living background on. */
void world_set_outside(world_t *w, const outside_t *o);
/*
 * Something happened to the Brick: it is awake, and its time alone starts again. Whatever it was
 * also does what it always does: no touch is spent on waking. Hold-to-talk will call this too.
 */
void life_wake(world_t *w);
/* Every step, on every screen. */
void life_step(world_t *w, float dt);
