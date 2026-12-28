/*
 * What the battery did while the Brick was away from the cable: the level, how long the screen
 * was lit and how long the chip slept, every quarter of an hour. Kept in the settings, so that a
 * battery run flat still leaves its story. Plain C, tested on a computer.
 *
 * Nothing is added while the cable is in, so a night on the charger does not push out the day
 * before it.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DRAIN_MOST        128               /* 32 hours of quarters */
#define DRAIN_EVERY_MS    (15 * 60 * 1000)
#define DRAIN_LOW_MS      (5 * 60 * 1000)   /* closer together near the end */
#define DRAIN_LOW_PERCENT 10
#define DRAIN_RETRY_MS    (60 * 1000)       /* a line that could not be kept is tried again */
#define DRAIN_MARK        0x4452            /* the kept bytes are this list */

enum {                  /* why a line was written; the flags of drain_line_t */
    DRAIN_START = 1,    /* the first after a start */
    DRAIN_CABLE = 2,    /* the cable is in */
    DRAIN_TIME = 4,     /* "at" is the time in UTC; else seconds since the start */
    DRAIN_PLUGGED = 8,  /* the cable went in */
    DRAIN_PULLED = 16,  /* the cable came out */
    DRAIN_UNRATED = 32, /* its wake rate is not among the kept ones */
};

typedef struct {
    uint32_t at;
    uint8_t percent;
    uint8_t lit;        /* percent of the time since the line before with the screen lit */
    uint8_t slept;      /* and with the chip asleep */
    uint8_t flags;
} drain_line_t;

typedef struct {
    uint16_t mark, n;
    drain_line_t line[DRAIN_MOST];      /* oldest first */
} drain_t;

/*
 * How often the chip woke for each line, in tenths a second of the time it was allowed to sleep.
 * A list of its own, found by the line's time: a list of lines written by an earlier version, or
 * read by one, stays as it is.
 */
#define DRAIN_RATES_MARK     0x4457
#define DRAIN_NO_RATE        0xffff
#define DRAIN_RATE_AFTER_MS  10000      /* less time than this allowed to sleep says nothing */

typedef struct {
    uint32_t at;
    uint16_t tenths, spare;
} drain_rate_t;

typedef struct {
    uint16_t mark, n;
    drain_rate_t line[DRAIN_MOST];      /* oldest first */
} drain_rates_t;

/* What is being added up for the next line. Zeroed at the start. */
typedef struct {
    uint32_t ms, lit_ms, slept_ms;
    uint32_t sleepy_ms, wakes;
    uint16_t rate;          /* of the line just added, or DRAIN_NO_RATE */
    bool started, cable;
    bool unsaved;           /* a line is waiting to be kept */
    uint32_t waited_ms;     /* since it was last tried */
} drain_run_t;

typedef struct {
    uint32_t gap_ms;        /* since the last look */
    uint32_t slept_ms;      /* of it, asleep */
    uint32_t wakes;         /* and how often it woke */
    bool sleepy;            /* it is allowed to sleep */
    bool lit;
    bool cable;
    int percent;            /* -1: not known, and then nothing is written */
    uint32_t at;
    bool time_known;
} drain_in_t;

/* The kept bytes as read: false, and an empty list, when they are not one. */
bool drain_open(drain_t *d, size_t len);
/* The lines noted while the kept list could not be read go after it */
void drain_append(drain_t *kept, const drain_t *since);
/* The bytes of it worth keeping */
static inline size_t drain_len(const drain_t *d) { return offsetof(drain_t, line) + d->n * sizeof d->line[0]; }
/* One look. True when a line was added: the list is to be kept. */
bool drain_step(drain_t *d, drain_run_t *run, const drain_in_t *in);
/* After each look, with what drain_step said: true when the list is to be written now. A new line is,
   at once; one still unsaved is tried again every DRAIN_RETRY_MS. Clear "unsaved" once written. */
bool drain_due(drain_run_t *run, bool added, uint32_t gap_ms);
/* The kept rates as read, as drain_open reads the lines. */
bool drain_rates_open(drain_rates_t *r, size_t len);
static inline size_t drain_rates_len(const drain_rates_t *r) { return offsetof(drain_rates_t, line) + r->n * sizeof r->line[0]; }
void drain_rate_add(drain_rates_t *r, uint32_t at, uint16_t tenths);
/* The rates noted while the kept ones could not be read go after them, as their lines do */
void drain_rates_append(drain_rates_t *kept, const drain_rates_t *since);
/* The rate of line i of d, or DRAIN_NO_RATE; r may be NULL. Lines can share a time (two in one second,
   or seconds since a start, which come round again), so a rate is noted for every line, "none"
   included, and they are matched in order, newest first. A line marked DRAIN_UNRATED has none there: it
   is given none and takes none from another. */
uint16_t drain_rate_of(const drain_rates_t *r, const drain_t *d, int i);
/* The rates of the newest n lines are kept: the mark comes off them */
void drain_rated(drain_t *d, int n);
/* One line in words, for the log; tenths as drain_rate_of says */
void drain_words(const drain_line_t *l, uint16_t tenths, char *out, size_t cap);
/* The time since the cable last came out, in one sentence. False when there is nothing to say. */
bool drain_summary(const drain_t *d, char *out, size_t cap);
