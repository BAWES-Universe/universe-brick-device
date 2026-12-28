/*
 * The living background: what follows the hour, the weather and the city, as in the approved
 * mock. Nobody picks it. This paints the still picture (sky, sun or moon, clouds, landmark, sea
 * or land, mound) and says what the Brick does about it. Plain C.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    LAND_KUWAIT, LAND_DUBAI, LAND_RIYADH, LAND_CAIRO, LAND_LONDON, LAND_PARIS, LAND_NEWYORK, LAND_BEIJING,
    LAND_TOKYO, LAND_TOWN,      /* the small town: everywhere else */
    LAND_COUNT
} land_id_t;
typedef enum { GROUND_SEA, GROUND_SAND, GROUND_GRASS } ground_t;
typedef enum { WX_CLEAR, WX_CLOUDS, WX_RAIN, WX_STORM, WX_SNOW, WX_FOG } weather_t;

/* Where a city is, for its sun. */
typedef struct { float lat, lon; uint8_t land, ground, ramadan; } place_t;

/* Everything the still picture depends on: two equal ones give the same picture. */
typedef struct {
    uint8_t land, ground, weather;
    uint8_t crescent;       /* a Ramadan evening */
    int16_t sun;            /* the sine of the sun's height, in thousandths */
    int16_t along;          /* how far along its arc the sun or the moon is, in thousandths */
    uint8_t moon;           /* the arc is the moon's */
} living_t;

/* What the Brick has on. */
enum { WEAR_SCARF = 1, WEAR_BEANIE = 2, WEAR_SHADES = 4, WEAR_NIGHTCAP = 8, WEAR_UMBRELLA = 16, WEAR_TEA = 32 };

typedef enum {
    MOOD_DAY, MOOD_MORNING, MOOD_EVENING, MOOD_SLEEP, MOOD_WOKEN, MOOD_COOL, MOOD_COLD, MOOD_HOT, MOOD_RAIN,
    MOOD_STORM, MOOD_PARTY
} mood_t;

#define TEMP_UNKNOWN (-128)

/* What it is like where the device is. */
typedef struct {
    bool time_known;        /* false: nothing below is, but for the place */
    bool place_known;       /* the place is, whether or not the time is */
    int64_t utc;            /* seconds since 1970 */
    int16_t offset_min;     /* local time less UTC */
    place_t place;
    bool weather_known;     /* false: no sheet, or one too old */
    uint8_t weather;        /* weather_t */
    int8_t temp;
} outside_t;

/* The sun and the moon at this moment (seconds since 1970, UTC) over a place. */
void living_sky(living_t *s, int64_t utc, const place_t *at);
/* minute: of the local day. awake: woken at night, and not yet dozed off again. */
mood_t living_mood(int minute, weather_t weather, int temp, bool awake, uint16_t *wear);
/* How dark it is, 0 to 1. */
float living_night(const living_t *s);
/* Lines y0 to y1 of the picture, both inside, into the whole picture at dst. */
void living_paint(const living_t *s, uint16_t *dst, int y0, int y1);
/* Is this point of the sky behind the landmark or the moon? For the stars. */
bool living_covered(const living_t *s, int x, int y);
/* Would a box of this size, its corner here, lie under the time or the temperature? */
bool living_under_words(float x, float y, float w, float h);
