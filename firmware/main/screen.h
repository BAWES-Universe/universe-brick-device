/*
 * Puts the Brick on the screen: LVGL gives the finger and the frame timer, and nothing else. The
 * picture is painted a strip at a time and handed to the board to send, without LVGL's drawing.
 * Uses only LVGL, so the tests run this same file on a pretend screen.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "power.h"
#include "render.h"
#include "te.h"
#include "world.h"

#define SCREEN_FRAME_MS 16
#define SCREEN_PIECES 96            /* more than this in a frame go out in two lots */
#define SCREEN_SYNC_WAIT_US 7000    /* the longest a frame waits for the panel's read to be out of the way */
#define SCREEN_SYNC_FRAME_US 20000  /* and never past this for the whole frame: 50 frames a second */

/* What the board tells each frame */
typedef struct {
    float tilt_x, tilt_y;   /* -1..1 */
    bool shaken;            /* true once per shake */
    bool moved;             /* true if it moved since the last frame */
    bool button;            /* the side button is down */
    bool power_button;      /* the power button is down */
    double seconds;         /* a steady clock, for telling a short press from a long one */
    float gravity_x, gravity_y;     /* gravity along the screen's x and y, in g */
    bool in_hand;           /* somebody is holding it */
    float face_z;           /* gravity across the screen, in g */
    int lift;               /* true once: just lifted to look, +1 or -1 for the side of z now up (wake.h) */
    bool jolted;            /* walking or the like: a jolt not long ago */
    bool several;           /* more than one finger on the glass since the last frame */
    int battery;            /* percent, -1 if it cannot be read; only when has_battery */
    unsigned charge;        /* CHARGE_ bits, likewise */
    bool has_battery;
    talkin_t talk;          /* what the board's voice and the turn under way have to say */
} screen_in_t;

/* What the board does for the screen. Called from the LVGL task only. */
typedef struct {
    void (*input)(screen_in_t *in);
    void (*brightness)(int percent);
    bool (*panel)(panel_cmd_t cmd);     /* false: the screen chip did not take it */
    void (*note)(const char *line);     /* a line for the log */
    int64_t (*micros)(void);            /* a clock fine enough to time drawing */
    /* A strip the panel is done with, SCREEN_PX * STRIP_LINES pixels; waits until there is one.
       NULL: none came free in time, and nothing may be painted. */
    uint16_t *(*strip)(void);
    /* Sends px, packed and byte-turned, to the window from (x0, y0) up to but not including
       (x1, y1), and takes the strip back. Pieces go out in the order they are handed over.
       false: it did not go out. */
    bool (*send)(int x0, int y0, int x1, int y1, uint16_t *px);
    /* How many writes to flash have ended since the last asking, and the longest of them. */
    void (*saves)(uint32_t *count, uint32_t *longest_ms);
    /* The panel's sync line, and waiting until a time on that clock. Both, or the write is not timed. */
    bool (*te)(te_t *out);
    void (*wait_until)(int64_t us);
    /* Hold to talk, every frame, asleep or not: what is asked of the board's voice. */
    void (*talk)(const talkask_t *ask);
    /* At the start of each frame while the screen sleeps: does what the board's own timers do while
       it is lit (the finger is read, the main task is answered). Returns how long the screen may
       wait for its next frame if nothing is going on, or 0 for SCREEN_ASLEEP_FRAME_MS. */
    uint32_t (*dark)(void);
} screen_board_t;

/* what the last frame cost, part by part */
typedef struct {
    uint32_t list_us;       /* working out what changed */
    uint32_t paint_us;      /* painting the pieces */
    uint32_t pack_us;       /* packing and turning their bytes */
    uint32_t wait_us;       /* waiting for a free strip and handing pieces over */
    uint32_t pieces, pixels;
} frame_cost_t;

/* what one visit to a screen cost, for the line written on leaving it */
typedef struct {
    view_t view;
    uint32_t frames, moving_ms, worst_ms;   /* frames that changed something, and the time they took */
    uint32_t sends;
    int64_t draw_us, send_us;
    bool drew;                              /* the last frame changed something */
    frame_cost_t worst;                     /* what the worst of them was made of */
    uint32_t worst_at;                      /* and which of them it was, the first being 1 */
    uint32_t first_ms;                      /* and the first: what opening or waking took */
    /* writes timed against the panel's read: how many would have crossed it sent at once, how many
       did all the same, and the waiting */
    uint32_t timed, would_cross, crossed, sync_max_us, period_us;
    uint64_t sync_us;
    uint32_t saves, save_ms;                /* writes to flash while it was up, and the longest */
} visit_t;

typedef struct {
    world_t *world;
    render_t *render;
    lv_obj_t *touch;                /* nothing to see: the whole screen, for the finger */
    lv_timer_t *timer;
    uint32_t last_tick;
    uint64_t clock_ms;              /* at last_tick, and never starting over */
    screen_board_t board;   /* any of these may be NULL */
    power_t power;
    power_key_t key;
    bool put_off;                   /* by the power button: only a button, the timer or the cable lights it */
    uint32_t touch_ms;              /* since a finger or a button was last used */
    /* a tap on the dark glass: down and up again soon, hardly moved, one finger */
    bool press_dark, strayed, several, tapped;
    int press_x, press_y;
    uint32_t press_tick;
    const char *woke_by;            /* what lit it, until it is off again: a line for the log */
    bool followed;                  /* and whether it was then used */
    bool unused_lift;               /* lit by a lift and not used yet: a resting finger is taken for cloth */
    bool used;                      /* a tap or a swipe has just shown a finger is meant */
    bool by_person;                 /* somebody is lighting it, not the cable or the timer */
    uint8_t idle_lifts;             /* lifts in a row that lit it for nothing */
    bool finger_old;                /* this finger was down when the power button was pressed */
    bool cable;                     /* it was in at the last frame */
    bool charge_seen;               /* and there has been one to compare with */
    uint32_t dark_ms;               /* how long the screen has been off */
    bool alarm_due;                 /* the timer ended and the screen is not yet lit for it */
    bool told_dropped;
    uint32_t menu_frames, menu_worst_ms;    /* the ring's entrance, while it plays */
    int lit;                /* the brightness last sent */
    bool finger_down, touched;      /* touched: a finger arrived or moved since the last frame */
    bool pressed;                   /* a finger arrived since the last frame */
    int finger_x, finger_y;         /* where it last moved to */
    uint32_t finger_still_ms;
    bool touch_swallowed;           /* this finger only woke it */
    bool button_swallowed;          /* this press woke it */
    bool button_dead;               /* down when the power button put it off: nothing until it is let go */
    bool button_was;
    double button_at;               /* when the side button last went down */
    bool key_dark;                  /* the power button went down with the screen off or going off */
    uint32_t nudge_ms;
    int nudge;                      /* which of four places the picture sits in */
    frame_cost_t cost;              /* of the last frame that was drawn */
    bool whole;                     /* all of it goes out next: the picture has moved */
    visit_t visit;
    bool lively;                    /* a finger or something fast since screen_take_lively */
    /* counted since the last screen_take_stats */
    uint32_t frames, updates, worst_ms;
    int64_t began;                  /* when this frame's drawing started */
    uint32_t paint_ns;              /* what painting a pixel has been costing */
    rect_t piece[SCREEN_PIECES];    /* this frame's, waiting to go out top to bottom */
    te_piece_t timing[SCREEN_PIECES];
    int pieces;
} screen_t;

/* From here on LVGL draws nothing on its display. Call with the LVGL lock held. */
void screen_start(screen_t *s, lv_obj_t *parent, world_t *w, render_t *r, const screen_board_t *board);
/* Whether there has been a finger, or something moving fast, since the last asking: a write to
   flash would have shown. Call with the LVGL lock held. */
bool screen_take_lively(screen_t *s);
/* Call with the LVGL lock held. */
void screen_take_stats(screen_t *s, uint32_t *frames, uint32_t *updates, uint32_t *worst_ms);
