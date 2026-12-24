/*
 * The time on the Brick's face: the phone's time zone turned into local time, and whether the
 * time is known at all. Plain C. The zone table comes from the IANA data (tools/gen_zones.py);
 * the rules are worked out here, so the board and the PC tests agree to the minute.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* When summer time starts or ends: the week'th dow of a month (week 5: the last), at a minute of
   the day that may lie before midnight or past it. */
typedef struct {
    uint8_t month, week, dow;       /* month 1..12, dow 0 is Sunday */
    int16_t minute;
} clock_change_t;

typedef struct {
    int16_t std_min, dst_min;       /* minutes east of UTC */
    bool has_dst;
    clock_change_t start, end;      /* start in standard time, end in summer time */
    uint16_t ex_first, ex_n;        /* stretches of years where the rule does not hold yet, in the table */
} clock_rule_t;

#define CLOCK_ZONE_MAX 40           /* longest zone name taken, without the end byte */

/* Fills *rule and returns true if the IANA name is in the table. */
bool clock_find_zone(const char *name, clock_rule_t *rule);
/* A zone that is only a number of minutes east of UTC, for a name we do not know. */
clock_rule_t clock_fixed_zone(int offset_min);
/* The rule for what the phone said: its zone's name if known, else its present offset. */
clock_rule_t clock_rule_for(const char *name, int offset_min);
/* Minutes east of UTC at this moment (seconds since 1970, UTC). */
int clock_offset_min(const clock_rule_t *rule, int64_t utc);
/* "10:45": 12-hour, no leading zero. out needs 6 bytes. */
void clock_text(const clock_rule_t *rule, int64_t utc, char *out, size_t room);
