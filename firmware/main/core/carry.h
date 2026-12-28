/*
 * What a restart must not lose: the time and the last weather. They are noted in the part of the
 * memory that a restart leaves alone, so nothing is written to flash. A power cut empties it, and
 * then there is no time to trust: the screen shows the place and no clock. Plain C.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t mark;          /* says that this is a record at all: at power-on it is noise */
    uint32_t sum;           /* of everything below */
    int64_t utc;            /* the time when last noted, 0: none */
    uint64_t ticks_us;      /* and the chip's slow clock then, which runs on through a restart */
    int64_t made;           /* the last weather: when its sheet was made, 0: none */
    uint16_t city;
    uint8_t sky;            /* weather_t */
    int8_t temp;
    uint32_t spare;         /* keeps the size a whole number of words with nothing unnamed in it */
} carry_t;

void carry_note_time(carry_t *c, int64_t utc, uint64_t ticks_us);
void carry_note_weather(carry_t *c, int city, int64_t made, uint8_t sky, int8_t temp);
/* The time now, if the record held and the slow clock ran on from it. */
bool carry_time(const carry_t *c, uint64_t ticks_us, int64_t *utc);
/* The city's last weather, if it is no older at utc than a sheet may be. */
bool carry_weather(const carry_t *c, int city, int64_t utc, uint8_t *sky, int8_t *temp);
