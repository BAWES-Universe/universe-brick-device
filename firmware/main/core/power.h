/*
 * The screen looks after itself: dim, then sleep, then wake. Plain C, so the same file runs on
 * the device and in the tests. All the times and levels are here.
 *
 * Phones use times of this size: Google's Pixel help offers 15 and 30 seconds as its two
 * shortest screen timeouts (https://support.google.com/pixelphone/answer/2818748).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* ---- times, in milliseconds */
#define POWER_DIM_AFTER_MS    20000   /* no touch, button or movement for this long: dim */
#define POWER_SLEEP_AFTER_MS  10000   /* dim for this long: fade out and put the screen to sleep */
#define POWER_DIM_FADE_MS       500
#define POWER_OFF_FADE_MS       500
#define POWER_PANEL_WAIT_MS     130   /* the screen chip's settle time both ways: its driver's 120, plus a margin */

#define FINGER_STILL_MS       60000   /* a "finger" that has not moved for this long stops counting: a lift
                                         the touch chip never reported must not hold the screen on */
#define FINGER_MOVED_PX           8

/* ---- brightness, percent */
#define POWER_BRIGHT             95
#define POWER_DIM                20

/* ---- what counts as real movement (see motion.c). A desk buzzing or typing does not. */
#define MOVE_G                 0.08f  /* this far from how it was lying, in g */
#define MOVE_SMOOTH_S          0.20f  /* after smoothing over this long, which cancels vibration */
#define MOVE_REST_S            1.0f   /* "how it was lying" follows along this slowly */

/* ---- turned on its face: sleep at once; turned back: wake */
#define FACE_DOWN_G            0.8f   /* this much of gravity pointing out through the back */
#define FACE_DOWN_AFTER_MS    1000
#define FACE_VOTES_NEEDED        2    /* touches on a flat screen before it trusts which way is up */
#define FACE_VOTES_MAX           5

/* ---- the power button (PWR). Holding it for about 10 s cuts the power, which the power chip does
   on its own; the software only ever listens. */
#define POWER_KEY_SHORT_MS    1000    /* let go sooner than this: sleep or wake. Longer does nothing. */
#define POWER_KEY_STUCK_MS   15000    /* down this long without a break: not a button, stop listening */

/* ---- how often things run */
#define MOTION_READ_AWAKE_MS     10
#define MOTION_READ_ASLEEP_MS    37   /* not a multiple of mains hum, so it does not alias to a steady push */
#define MOTION_READ_OFF_MS      500   /* put off and the chip asleep, should the batches not work */
/* With the chip asleep the sensor keeps its readings and hands several over at once (core/batch.h). */
#define MOTION_BATCH_MS         200   /* a lift is heard of this much later at most */
#define MOTION_BATCH_OFF_MS     600   /* put off: only "on its face" is left to know */
#define SCREEN_ASLEEP_FRAME_MS   50   /* and while the chip may sleep, only when something is going on */

/* ---- burn-in: shift the whole picture a little now and then */
#define NUDGE_EVERY_MS        60000
#define NUDGE_PX                  2

typedef enum {
    POWER_AWAKE,
    POWER_DIMMED,       /* fading down, then staying dim */
    POWER_FADING,       /* fading to black */
    POWER_ASLEEP,       /* screen off and asleep, nothing drawn */
    POWER_WAKING,       /* told to wake, waiting for the screen chip */
} power_state_t;

/* What the screen chip must be told this frame */
typedef enum {
    PANEL_NONE,
    PANEL_SLEEP,        /* display off, then sleep in */
    PANEL_SLEEP_OUT,    /* sleep out; wait before anything else */
    PANEL_ON,           /* display on. Draw the first picture, then raise the light. */
} panel_cmd_t;

typedef struct {
    power_state_t state;
    uint32_t idle_ms;       /* since the last activity, while awake */
    uint32_t t_ms;          /* in this state */
    int brightness;         /* what the light should be now, percent */
    bool wake_wanted;       /* something happened while the screen chip was still settling */
    int bright;             /* the brightness chosen in the controls */
    int fade_from;
    uint32_t down_ms;       /* how long it has been face down */
    bool face_down;
} power_t;

typedef struct {
    bool seen_up;       /* held since start-up does not count: switching on is done with it */
    bool down;
    bool deaf;          /* stuck down once, never listened to again */
    uint32_t held_ms;
} power_key_t;

typedef enum { KEY_NOTHING, KEY_SHORT, KEY_STUCK } key_event_t;

/* One frame. KEY_SHORT as a short press is let go; KEY_STUCK once, when it gives up on the pin. */
key_event_t power_key(power_key_t *k, uint32_t gap_ms, bool down);

void power_init(power_t *p);
/*
 * One frame. activity: a finger down (or one that came and went), the button held, or movement.
 * At most one change of state per call, so a long stall cannot skip a step.
 */
panel_cmd_t power_step(power_t *p, uint32_t gap_ms, bool activity);
/* The screen chip did not take `cmd`: go back a step, so that a wake is tried again. */
void power_panel_failed(power_t *p, panel_cmd_t cmd);
static inline bool power_is_awake(const power_t *p) { return p->state == POWER_AWAKE; }
/*
 * z: gravity across the screen, in g; up_sign: its sign with the screen facing up, 0 unknown,
 * which leaves this off. Returns +1 when it has just been turned on its face, -1 when it has
 * just been turned back, else 0. While face_down is set, movement should not count.
 */
int power_face(power_t *p, uint32_t gap_ms, float z, int up_sign);
/* Fade out and sleep now, without waiting. */
void power_sleep_now(power_t *p);
/* false while there is no picture to draw */
static inline bool power_draws(const power_t *p) { return p->state != POWER_ASLEEP && p->state != POWER_WAKING; }
const char *power_name(const power_t *p);
