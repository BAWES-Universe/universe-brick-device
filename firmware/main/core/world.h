/*
 * The living Brick: movement, moods and gestures. Plain C, no board or screen code, so the
 * same file runs on the device and in the tests. Ported from the approved mock (mock-v6).
 * Coordinates are screen pixels on the 466x466 round screen, times are seconds.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "brick_art.h"

#define SCREEN_PX 466
#define SCREEN_C 233
#define HOME_X 233.0f
#define HOME_Y 318.0f
#define BRICK_PX 6          /* screen pixels per Brick pixel */
#define BOUNCE_R 140.0f     /* how far the Brick's middle may go from the screen's middle */
#define BRICK_MID 66.0f     /* the Brick's middle is this far above where it stands */
#define MAX_BITS 48
#define WALLS 3
#define FLAPPY_X 160.0f     /* where the flying Brick stays, left to right */
#define APPS_R 168.0f       /* radius of the app ring */
#define APP_COUNT 1         /* only what is built: Flappy Brick */
#define SEL_NONE (-1)
#define SEL_HOME (-2)       /* the middle of the ring */

typedef enum { SCENE_SUNSET, SCENE_NIGHT, SCENE_RAIN, SCENE_BLACK, SCENE_COUNT } scene_t;

typedef enum { VIEW_HOME, VIEW_APPS, VIEW_FLAPPY } view_t;

typedef struct {
    float x, y, vx, vy;
    float q, qv;            /* squash and its speed */
    float pet, tk;          /* how petted and how tickled */
    int dir;                /* direction of the last fast stroke */
    bool held, free, grab;
} brick_body_t;

typedef struct {
    bool on;
    float x, y, sx, sy, vx, vy, moved;
    double t_down, t_move;
} brick_pointer_t;

/* a falling square: a heart while petted, or confetti when the flying Brick hits something */
typedef struct {
    float x, y, vx, vy, life, size;
    uint8_t color;          /* 0..5, see render.c; 0 is the heart pink, 5 the sleep square */
} brick_bit_t;

typedef struct {
    float y, v;
    bool run, dead;
    double dead_at;
    int score, best;
    struct { float x, gap; } wall[WALLS];
} flappy_t;

typedef struct {
    brick_body_t b;
    brick_pointer_t p;
    brick_bit_t bits[MAX_BITS];
    int nbits;

    view_t view;
    scene_t scene;
    int color;              /* index into BRICK_PAL */

    double now;             /* animation clock */
    float tilt_x, tilt_y;   /* smoothed tilt, -1..1 */
    float tilt_tx, tilt_ty; /* tilt asked for by the motion sensor */
    float dizzy;            /* seconds of dizziness left */
    bool dozing;            /* eyes shut, little squares drifting up: the screen is dimmed or off */
    float blink_t;
    uint32_t rng;

    flappy_t game;
    int sel;                /* what the finger is over on the app ring */
    double ring_at;         /* when the ring opened, for its little entrance */
    float wipe_x, wipe_y;   /* a new screen opens as a circle from here */
    double wipe_at;

    bool button_seen_up, button_down;
    double button_since;

    /* what to draw this frame, worked out by world_step */
    struct {
        brick_face_t face;
        float x, y, q, lean;
        int dx, dy;
    } pose;
} world_t;

void world_init(world_t *w, scene_t scene, int color, uint32_t seed);
void world_step(world_t *w, float dt);

/* t is any steadily rising clock in seconds, used to tell taps and flings apart. */
void world_touch_down(world_t *w, float x, float y, double t);
void world_touch_move(world_t *w, float x, float y, double t);
void world_touch_up(world_t *w, double t);

void world_set_tilt(world_t *w, float x, float y);
void world_shake(world_t *w);
/* The screen is about to dim: go home and fall asleep. */
void world_doze(world_t *w);
/* Eyes open with a small bounce. Does nothing if it was not dozing. */
void world_wake(world_t *w);
/* The side button, read every frame. A short press moves between home, the ring and the game. */
void world_button(world_t *w, bool pressed, double t);
/* Where an app sits on the ring. */
void world_app_spot(int i, float *x, float *y);
bool world_on_brick(const world_t *w, float x, float y);
