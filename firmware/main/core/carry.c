#include "carry.h"

#include <stddef.h>
#include <string.h>

#include "weather.h"

#define MARK 0x6b726231u                        /* "1brk" */
#define SOONEST INT64_C(1767225600)             /* 1 January 2026: no time of ours is before it */
/* a restart takes seconds; anything longer than a day is a record from some other life */
#define LONGEST_US (UINT64_C(24) * 60 * 60 * 1000000)

static uint32_t sum_of(const carry_t *c)
{
    const uint8_t *p = (const uint8_t *)c + offsetof(carry_t, utc);
    uint32_t sum = 2166136261u;
    for (size_t i = 0; i < sizeof *c - offsetof(carry_t, utc); i++) sum = (sum ^ p[i]) * 16777619u;
    return sum;
}

static bool held(const carry_t *c) { return c->mark == MARK && c->sum == sum_of(c); }

static void start_over_if_noise(carry_t *c)
{
    if (held(c)) return;
    memset(c, 0, sizeof *c);
    c->mark = MARK;
}

void carry_note_time(carry_t *c, int64_t utc, uint64_t ticks_us)
{
    start_over_if_noise(c);
    c->utc = utc;
    c->ticks_us = ticks_us;
    c->sum = sum_of(c);
}

void carry_note_weather(carry_t *c, int city, int64_t made, uint8_t sky, int8_t temp)
{
    start_over_if_noise(c);
    c->city = (uint16_t)city;
    c->made = made;
    c->sky = sky;
    c->temp = temp;
    c->sum = sum_of(c);
}

bool carry_time(const carry_t *c, uint64_t ticks_us, int64_t *utc)
{
    if (!held(c) || c->utc < SOONEST) return false;
    /* a slow clock behind the noted one has started again: how long ago that was is not known */
    if (ticks_us < c->ticks_us || ticks_us - c->ticks_us > LONGEST_US) return false;
    *utc = c->utc + (int64_t)((ticks_us - c->ticks_us + 500000) / 1000000);
    return true;
}

bool carry_weather(const carry_t *c, int city, int64_t utc, uint8_t *sky, int8_t *temp)
{
    if (!held(c) || !c->made || c->city != city) return false;
    if (utc - c->made > WEATHER_OLD_S || c->made - utc > 60 * 60) return false;
    *sky = c->sky;
    *temp = c->temp;
    return true;
}
