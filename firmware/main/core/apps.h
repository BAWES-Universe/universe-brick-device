/*
 * The apps from the approved mock: what each one remembers and how it behaves. Plain C.
 * Drawing is in draw_apps.c.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define INK_PX 466
#define INK_COLORS 9                /* 1..8 are the mock's pens, 9 the soft fill of the sample drawing */
#define BUBBLE_MAX 40
#define CALC_DIGITS 9

/* calculator signs */
typedef enum { CALC_NONE, CALC_DIV, CALC_MUL, CALC_SUB, CALC_ADD } calc_op_t;

typedef enum { LEVEL_QUIET, LEVEL_SET, LEVEL_RESET, LEVEL_RETRY } level_say_t;

typedef struct {
    float x, y, vx, vy;             /* the ball, from the middle of the screen */
    float tx, ty;                   /* where the angle says it belongs */
    float g[3];                     /* gravity, smoothed; all zero before the first reading */
    float deg;                      /* how far from the set level, in degrees */
    int shown_tenths;               /* the number at the top, in tenths of a degree */
    float shown_wait;               /* seconds before it may change again */
    float hold, hand;               /* seconds in the middle, and of those in a hand */
    bool won;                       /* the confetti for this stay in the middle has been thrown */
    float best;                     /* longest time in the middle in a hand */
    bool zeroed;                    /* near enough level to read 0 */
    float press;                    /* seconds the finger has rested; under zero: not counting */
    float take;                     /* seconds of readings still to average for a new level */
    bool starting;                  /* just opened: the ball waits in the middle while the way it is held is read */
    bool own_set;                   /* this visit's level is own, how it was held on opening; never kept */
    float own[3];
    float out;                      /* seconds the ball has been out of the middle */
    bool shown_how;                 /* it has stayed in the middle once this visit: the hint has done its work */
    float sum[3];
    level_say_t say;
    float say_left, ring_age;
} balance_t;

/* The level a tap sets. Kept over a restart, apart from kept_t. */
typedef struct {
    uint8_t used;                   /* a tap has set it at least once: no more "Tap to set level" */
    uint8_t set;                    /* g is the level; else true level */
    int16_t g[3];                   /* gravity when it was set, in ten-thousandths */
    uint32_t best_ms;               /* the best time of the level as it is now */
} level_kept_t;

typedef struct {
    double a;
    calc_op_t op;
    char s[16];
    bool fresh, error;
    int hot;                        /* key under the finger, or -1 */
} calc_t;

typedef struct {
    float left, total;              /* seconds */
    bool run, rim;                  /* rim: the finger is setting the time */
    union {
        double end_at;              /* on the steady clock, while running */
        float dial;                 /* finger position in minutes, while setting */
    };
} focus_t;

/* The drawing, one byte a pixel: 0 nothing, else a pen. Lives in the host's memory. */
typedef struct {
    uint8_t *px;                    /* INK_PX * INK_PX, or NULL: then drawing is off */
    int16_t x0, y0, x1, y1;         /* changed since last shown; empty if x0 > x1 */
    uint32_t edits;                 /* goes up with every change */
    uint32_t left_at;               /* edits when Draw was last left or dozed: this much is to be kept */
    uint8_t *left_px;               /* the page as it was then, if the host gave room for it */
} ink_t;

typedef struct {
    int color;                      /* pen, 1..8 */
    bool pen, any;
    float lx, ly;
    bool live;                      /* woken up */
    double woke;
    int bx, by, bw, bh;             /* what was woken */
    float empty_msg;                /* seconds left of "Draw something first" */
    bool offered;                   /* the sample drawing has had its turn: an empty page stays empty */
} draw_t;

#define SPIN_SAMPLES 8

typedef struct {
    float a, v;                     /* turned by (radians, clockwise), and how fast (rad/s) */
    bool touch, grab;               /* a finger is on it; and it is being turned by it */
    float finger;                   /* the finger's angle when last heard from */
    float before;                   /* the speed when the finger arrived */
    float turned;                   /* how far this finger has turned it */
    struct { float turned; double t; } past[SPIN_SAMPLES];
    int npast;
    float spun_for, dizzy;          /* seconds of a long spin; seconds still dizzy */
    int third;                      /* which third of a turn it is in, for the tick */
    float streak;                   /* where the streaks of the blur have got to */
} spinner_t;

typedef struct {
    int n;
    /* popped: seconds ago; back: seconds until it returns, in a new sheet */
    struct { int16_t x, y; float popped, back; bool gone; } b[BUBBLE_MAX];
    uint64_t redo;                  /* bubbles whose place in the still picture must be painted again */
    float lx, ly;                   /* where the finger last was */
    bool coming;                    /* a new sheet is on its way */
} bubbles_t;

typedef struct {
    int bright;                     /* percent, never under 25 */
    int volume;                     /* percent */
    bool quiet;
    int zone;                       /* 1 the finger is on the light, 2 on the volume */
    int battery;                    /* percent, or -1 if there is none to show */
    int up_votes;                   /* which way the sensor reads face up: the sign, once enough touches agree */
} controls_t;

typedef struct {
    balance_t bal;
    float level[3];                 /* gravity as it was at the tap, unit length */
    bool level_set, level_used;
    calc_t calc;
    focus_t focus;
    draw_t draw;
    spinner_t spin;
    uint8_t old_pet[3];             /* the Pet app's three numbers, kept as they were saved */
    uint32_t old_best_ms;           /* Balance's best where the older app saved it, likewise */
    bubbles_t bubbles;
    controls_t ctl;
    ink_t ink;
} apps_t;

/* What is kept over a restart */
typedef struct {
    uint32_t balance_best_ms;
    uint8_t pet[3];                 /* not used any more; kept so that nothing saved is lost */
    uint8_t bright, volume, quiet, track;
    int8_t up_votes;
} kept_t;

/* Squashes the drawing to runs of (count, pen). Returns bytes written, or 0 if it does not fit. */
/*
 * The Music screen's song list. It asks only these two, so real songs can replace the three tunes
 * without the screen changing. Track numbers are those of sound.h.
 */
typedef struct {
    const char *name, *about;
    uint32_t color;
} song_t;

/* turns a minute, either way */
float spin_rpm(const spinner_t *s);
#define BAL_EDGE      196.0f    /* the ball at the rim */
/* px from the middle that an angle from level puts the ball */
float bal_reach(float deg);

int songs_count(void);
song_t song_at(int i);

size_t ink_pack(const uint8_t *ink, uint8_t *out, size_t room);
/* Returns false, leaving the ink blank, if the data is not a whole drawing. */
/* What the saving task holds of the drawing: the page as it was when Draw was last left, packed,
   until it has been written. Later edits do not change what gets written. */
typedef struct {
    uint32_t taken;         /* ink_t.left_at as of the last packing */
    size_t len;             /* bytes of held still to be written, or 0 */
    int64_t retry_at;       /* not before this, after a write that failed */
    uint8_t *held, *spare;  /* room bytes each, from the host */
} ink_keep_t;

#define INK_RETRY_US 10000000

/* Packs the copy of the page that was left, if Draw was left since it was last packed; call with the
   world held still. Without room for a copy (world_set_ink_copy) nothing is packed. Returns false only
   if it was due and is too busy to fit: what was held before stays. */
bool ink_take(ink_keep_t *k, const ink_t *ink, size_t room);
bool ink_write_due(const ink_keep_t *k, int64_t now_us);
void ink_wrote(ink_keep_t *k, bool ok, int64_t now_us);

bool ink_unpack(const uint8_t *data, size_t len, uint8_t *ink);
