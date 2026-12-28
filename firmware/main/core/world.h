/*
 * The living Brick: movement, moods and gestures. Plain C, no board or screen code, so the
 * same file runs on the device and in the tests. Ported from the approved mock (mock-v6).
 * Coordinates are screen pixels on the 466x466 round screen, times are seconds.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "apps.h"
#include "brick_art.h"
#include "charge.h"
#include "reactions.h"
#include "netview.h"
#include "linkview.h"
#include "living.h"
#include "talkui.h"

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
#define APP_COUNT 8         /* in the mock's order, without what needs Universe */
/* the four pills of the controls screen, top to bottom */
#define CONTROLS_WIFI_Y 170
#define CONTROLS_QUIET_Y 232
#define CONTROLS_LINK_Y 294
#define SEL_NONE (-1)
#define SEL_HOME (-2)       /* the middle of the ring */

/* the apps are in ring order, starting at VIEW_FIRST_APP */
typedef enum {
    VIEW_HOME, VIEW_APPS,
    VIEW_BALANCE, VIEW_DRAW, VIEW_MUSIC, VIEW_CALC, VIEW_FOCUS, VIEW_SPINNER, VIEW_FLAPPY, VIEW_BUBBLES,
    VIEW_CONTROLS,
    VIEW_SETUP,             /* Wi-Fi setup by phone, and forgetting a network */
    VIEW_LINK,              /* linking to Universe */
    VIEW_COUNT
} view_t;
enum { ICONS_GONE, ICONS_IN, ICONS_HOME, ICONS_AWAY };     /* into the ring, back to the middle, past the rim */

#define ICONS_LEAVE_S .265f
#define BARS_MAX 64
#define BARS_SMALL 24
#define VIEW_FIRST_APP VIEW_BALANCE

typedef struct {
    float x, y, vx, vy;
    float q, qv;            /* squash and its speed */
    float pet, tk;          /* how petted and how tickled */
    bool held, free, grab;  /* free: flying after a throw */
    bool away, gliding;     /* off its place, by a finger or a tilt, until it has settled; then gliding back */
    float tilt_x, tilt_y;   /* the tilt as the Brick feels it */
    float held_s;           /* for how long a finger has had it */
    float loose;            /* how much of a tilt's pull it feels, 0 to 1: a first tilt starts gently */
    float thrown;           /* how much is left of a throw's speed, px/s */
    float rest_x, rest_y, rest_s;       /* where it has been staying, and for how long */
    double knock_at;        /* its last quiet knock on the rim */
} brick_body_t;

typedef struct {
    bool on, missed;         /* finger left the starting point */
    uint16_t reach_ms;      /* one jump per touch in the sky, zero when done */
    float x, y, sx, sy, vx, vy, moved;
    double t_down, t_move, t_up;
    float still;            /* seconds since it last moved */
    float go_x, go_y;       /* where it set off from: where it came down, or last rested */
    double go_at, there_at; /* and when; how long it has been about there */
    /* in an app, a touch that began at the bottom edge: undecided, or a swipe up that leaves the app */
    enum { EDGE_NONE, EDGE_WAIT, EDGE_SWIPE } edge;
    float edge_s;           /* how long undecided */
    /* what this touch has done to the Brick since then: see touch_on_brick */
    float ax, ay, gx, gy;   /* where its last straight stretch ended, and which way that went */
    float fx, fy;           /* its velocity the last time it was fast */
    bool bent, turned;      /* it has changed direction; it has done so fast, which is a tickle */
    bool talk, talk_spent;  /* began on a talk screen; and has done what it can there */
    double turned_at;       /* and when it last did */
    double held_at;         /* when it picked the Brick up, */
    float hx, hy;           /* where that was, */
    bool was_away;          /* and whether the Brick was off its place then */
} brick_pointer_t;

/* a falling square: a heart while petted, or confetti when the flying Brick hits something */
typedef struct {
    float x, y, vx, vy, life, size;
    uint8_t color;          /* see render.c; 0 is the heart pink, 5 the sleep square */
} brick_bit_t;

typedef struct {
    float y, v;
    bool run, dead;
    double dead_at;
    int score, best;
    struct { float x, gap; } wall[WALLS];
} flappy_t;

typedef struct world {
    brick_body_t b;
    brick_pointer_t p;
    brick_bit_t bits[MAX_BITS];
    int nbits;

    view_t view;
    int color;              /* index into BRICK_PAL: the Brick shown */
    int own_color;          /* the device's own, shown when it is not linked */

    double now;             /* animation clock */
    float tilt_x, tilt_y;   /* smoothed tilt, -1..1 */
    float tilt_tx, tilt_ty; /* tilt asked for by the motion sensor */
    float dizzy;            /* seconds of dizziness left */
    bool dozing;            /* eyes shut, little squares drifting up: the screen is dimmed or off */
    float blink_t;
    uint8_t doze_beat;      /* asleep: whose turn this frame is */
    float doze_dt;          /* and how long since the Zs last moved */
    uint32_t rng;

    flappy_t game;
    apps_t app;
    netui_t net;            /* Wi-Fi and the time: netview.c */
    linkui_t link;          /* linking to Universe: linkview.c */
    double clock;           /* steady seconds from the board, also while asleep */
    float gravity[3];       /* along the screen's x, y and out of its back, in g */
    /* the living background: off until the board (or a test) says what it is */
    struct {
        living_t sky;       /* what the still picture shows */
        uint16_t picture;   /* goes up when sky changes, so the picture is painted again */
        uint16_t wear;      /* what the Brick has on */
        uint8_t mood;       /* mood_t */
        int8_t temp;        /* outside, or TEMP_UNKNOWN */
        bool party;         /* the night of the new year */
        outside_t outside;  /* as last told: life.c works the rest out from it */
        bool have_sky, timed;
        int64_t sky_at;     /* when sky was worked out, and for where */
        float lat, lon;
        float alone, yawn;  /* seconds left alone at night; how far through the yawn, 0 to 1 */
        bool asleep;        /* dozed off for the night, the screen still on */
    } living;
    bool in_hand;

    view_t resume;          /* where to go back to on waking */
    int sel;                /* what the finger is over on the app ring */
    double ring_at;         /* when the ring opened, for its little entrance */
    float wipe_x, wipe_y;   /* a new screen opens as a circle from here */
    double wipe_at;

    bool button_seen_up, button_down;
    bool button_woke;               /* this press woke the screen: as a short one it does nothing more */
    double button_since;
    talkui_t talk;                  /* hold to talk: talkui.c */

    /* the app ring's icons on their way in or out; see world_icon() */
    struct {
        double at;
        uint8_t mode, chosen;
        float from_u[APP_COUNT], from_s[APP_COUNT];     /* where each stood when this began */
    } icons;
    double hop_at;          /* the Brick's one small hop after the icons have gone back into it */

    brick_face_t expression;    /* the face it wears between blinks, and for how long it has */
    float expression_s;

    /* the cable and the battery, as last told to world_set_charge (percent is in app.ctl) */
    struct {
        bool known, warned;         /* warned: the nearly-empty sound has played */
        uint8_t flags;              /* CHARGE_ bits */
        double in_at, full_at;      /* when the cable went in, and when it was full */
        double react_at;            /* when the Brick began to react to it */
        double asleep_in;           /* board clock of a cable put in while asleep */
    } power;

    /* the music bars round the rim: each half of them is worked out in turn */
    struct {
        float clock, small_clock;
        uint8_t half, small_half;
        uint8_t len[BARS_MAX], alpha[BARS_MAX];     /* Music screen: length in px */
        uint8_t small[BARS_SMALL];                  /* home and app menu: length in quarter px */
    } bars;

    fun_t fun;              /* what playing with it has set off: reactions.c */

    /* what to draw this frame, worked out by world_step */
    struct {
        brick_face_t face;
        float x, y, q, lean;
        int dx, dy;
        float turn, blush, shadow;      /* shadow: half its width */
    } pose;
} world_t;

void world_init(world_t *w, int color, uint32_t seed);
void world_step(world_t *w, float dt);

/* t is any steadily rising clock in seconds, used to tell taps and flings apart. */
void world_touch_down(world_t *w, float x, float y, double t);
void world_touch_move(world_t *w, float x, float y, double t);
void world_touch_up(world_t *w, double t);

void world_set_tilt(world_t *w, float x, float y);
void world_shake(world_t *w);
/* Percent (-1: no battery to show) and CHARGE_ bits, every frame, asleep or not. */
void world_set_charge(world_t *w, int percent, unsigned flags);
/* 15% or less and not charging: heavy eyes and a dimmer screen. */
bool world_low_battery(const world_t *w);
/* The screen is about to dim: go home and fall asleep. */
void world_doze(world_t *w);
/* Eyes open with a small bounce. Does nothing if it was not dozing. */
void world_wake(world_t *w);
/* The side button, read every frame. A short press moves between home, the ring and the game; held
   for TALKUI_HOLD_S, the Brick listens until it is let go. */
void world_button(world_t *w, bool pressed, double t);
/* The press the screen was woken by, still down: since when. */
void world_button_woke(world_t *w, double since);
/* This press of the side button is not to do anything more, not even when let go. */
void world_button_forget(world_t *w);
/* Hold to talk (talkui.c): what the board tells each frame, and what is asked of it in turn. */
void world_set_talk(world_t *w, const talkin_t *in);
void world_take_talk(world_t *w, talkask_t *out);
void world_talk_off(world_t *w);                /* the power button: nothing more of it */
bool world_talk_wants_wake(world_t *w);         /* true once: the answer is here and the screen dark */
bool world_talking(const world_t *w);           /* a talk screen is up */
/* Where an app sits on the ring. */
void world_app_spot(int i, float *x, float *y);
/* icon i of the app ring now: u is how far out it is (0 the middle, 1 its place) and size 0..1 and up */
void world_icon(const world_t *w, int i, float *u, float *size);
bool world_icons_leaving(const world_t *w);      /* still on the glass after the ring has closed */
const char *world_app_name(int i);
const char *world_view_name(view_t view);    /* for the log */
void world_set_gravity(world_t *w, float x, float y, float z, bool in_hand);
/*
 * Keeps going what keeps going behind other screens and while asleep: the focus timer and the
 * pet. Returns true when something should wake the screen.
 */
bool world_background(world_t *w, double clock, float dt);
/* True when the app itself is a reason to stay awake, though nobody touches the screen. */
bool world_busy(const world_t *w);
/* Something on the glass is moving fast enough that a held-up frame would show. */
bool world_moving_fast(const world_t *w);
/* The drawing's memory, INK_PX * INK_PX bytes, blank or holding a kept drawing. */
void world_set_ink(world_t *w, uint8_t *ink);
/* Room for INK_PX * INK_PX more, where the page is copied as Draw is left, for saving. */
void world_set_ink_copy(world_t *w, uint8_t *left);
/* Puts a kept drawing (ink_pack's bytes) back into the memory given to world_set_ink. */
bool world_load_ink(world_t *w, const uint8_t *data, size_t len);
void world_keep(const world_t *w, kept_t *k);       /* what to remember */
void world_restore(world_t *w, const kept_t *k);
void world_keep_level(const world_t *w, level_kept_t *k);
void world_restore_level(world_t *w, const level_kept_t *k);    /* after world_init; zeros mean never saved */
void world_go(world_t *w, view_t view, float x, float y);
bool world_on_brick(const world_t *w, float x, float y);
