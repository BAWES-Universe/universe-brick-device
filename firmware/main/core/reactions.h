/*
 * What the Brick on home does when it is played with: faces, squirming, big pixel stickers and
 * rings, as in the approved reaction mock. Plain C; the drawing is in draw_fun.c.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "brick_art.h"

#define FX_MAX 34           /* stickers on the screen at once */
#define RIPPLE_MAX 6
#define TRAIL 9             /* places remembered behind a thrown Brick */

typedef struct {
    uint8_t kind, ink, back, aim;       /* STICK_ and INK_; back: behind the Brick; aim: points where it goes */
    float x, y, z;                      /* z: the size of one of its pixels */
    float vx, vy, rot, vr, g, sway;
    float life, t;                      /* seconds; t below zero: not yet */
} sticker_fx_t;

typedef struct { float x, y, reach, width, life, t; uint32_t color; } ripple_t;

typedef struct {
    sticker_fx_t fx[FX_MAX];
    ripple_t ripple[RIPPLE_MAX];
    int nfx, nripple;
    float fit, roll, love;              /* seconds tickled; how much it is rolling; seconds stroked */
    double phew_at, flip_at, wink_at, poke_at;
    double next_ha, next_drop, next_love, next_spark, next_z;
    bool big, wow, flipping;            /* a real laughing fit; the huge heart has been; a somersault */
    uint8_t pokes, hits, turn;
    float trail[TRAIL][2];
    uint8_t ntrail;
} fun_t;

/* how the Brick looks this frame, filled by the world and changed by the reactions */
typedef struct {
    brick_face_t face;
    bool blink;
    float lean, squash, turn, side, hop;    /* squash is added to the body's, side and hop move it */
    float blush;                            /* 0 to 1 */
} look_t;

struct world;
void fun_clear(struct world *w);                            /* leaving home, or falling asleep */
void fun_react(struct world *w, float dt, look_t *o);       /* once a frame on home */
void fun_bounce(struct world *w, float nx, float ny, float speed);     /* thrown into the rim */
void fun_let_go(struct world *w);                           /* thrown */
void fun_settled(struct world *w);                          /* a throw has come to rest */
void fun_poke(struct world *w, float x, float y);
void fun_shaken(struct world *w);
