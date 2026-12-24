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
#define BAL_TRAIL 16
#define BUBBLE_MAX 40
#define CALC_DIGITS 9

/* calculator signs */
typedef enum { CALC_NONE, CALC_DIV, CALC_MUL, CALC_SUB, CALC_ADD } calc_op_t;

typedef struct {
    float x, y, vx, vy;             /* from the middle of the screen */
    float hold, best, won_ago;      /* seconds */
    float deg;                      /* how far from level, for the number at the top */
    struct { float x, y; } trail[BAL_TRAIL];
    int ntrail;
} balance_t;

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
    double end_at;                  /* on the steady clock, while running */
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

typedef struct {
    float need[3];                  /* food, play, clean: .05..1 */
    float q, qv;
    bool food;
    float fy, fv;
    int food_kind, say;
} pet_t;

typedef struct {
    int n;
    struct { int16_t x, y; float popped; bool gone; } b[BUBBLE_MAX];   /* popped: seconds ago */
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
    calc_t calc;
    focus_t focus;
    draw_t draw;
    pet_t pet;
    bubbles_t bubbles;
    controls_t ctl;
    ink_t ink;
} apps_t;

/* What is kept over a restart */
typedef struct {
    uint32_t balance_best_ms;
    uint8_t pet[3];                 /* percent */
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
