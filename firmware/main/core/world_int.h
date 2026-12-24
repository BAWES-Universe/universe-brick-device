/* Shared between world.c and apps.c, not for anyone else. */
#pragma once

#include "world.h"

#define BIT_RAINBOW (-1)
#define BIT_SLEEP 5         /* the squares that drift up from a sleeping Brick */
#define BIT_WATER 6         /* the pale blue of a popped bubble */

float world_rnd(world_t *w);        /* 0..1 */
void world_burst(world_t *w, float x, float y, int n, float speed, int color);

void apps_init(world_t *w);
void apps_enter(world_t *w, view_t view);
void apps_leave(world_t *w, view_t view);
void apps_step(world_t *w, float dt);
void apps_down(world_t *w, float x, float y);
void apps_move(world_t *w, float x, float y);
void apps_up(world_t *w, bool tap);
