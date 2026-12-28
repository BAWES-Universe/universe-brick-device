#include "life.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ramadan.h"
#include "sound.h"

/* Left this long at night, it yawns and falls asleep: well before the screen dims (power.h), as
   nobody sees it in the dark. */
#define ALONE_S 10.0f
#define YAWN_S 1.6f

/* days since 1970 of a date in the Gregorian calendar */
static int64_t days_of(int year, int month, int day)
{
    year -= month <= 2;
    const int era = year / 400, yoe = year - era * 400;
    const int doy = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    return (int64_t)era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

/* the last evening of the year, and its first hour of the next */
static bool new_year(int64_t day, int minute)
{
    for (int year = 2026; year <= 2100; year++) {
        const int64_t first = days_of(year, 1, 1);
        if (day == first) return minute < 60;
        if (day == first - 1) return minute >= 20 * 60;
    }
    return false;
}

/* An evening whose next day is a day of fasting: Ramadan's days, seen a day early. */
static bool ramadan_evening(int64_t day)
{
    for (int i = 0; i < (int)(sizeof RAMADAN / sizeof RAMADAN[0]); i++)
        if (day >= RAMADAN[i].first - 1 && day < RAMADAN[i].eid - 1) return true;
    return false;
}

static void look(world_t *w)
{
    const outside_t *o = &w->living.outside;
    const weather_t weather = o->weather_known ? (weather_t)o->weather : WX_CLEAR;
    const int temp = o->weather_known ? o->temp : TEMP_UNKNOWN;
    living_t sky;
    memset(&sky, 0, sizeof sky);
    uint16_t wear = 0;
    uint8_t mood = MOOD_DAY;
    bool party = false;
    if (!o->time_known) {      /* the place at sunset; with no place either, the small town */
        sky.land = o->place_known ? o->place.land : LAND_TOWN;
        sky.ground = o->place_known ? o->place.ground : GROUND_GRASS;
        sky.sun = 30;
        sky.along = 1000;
    } else {
        const int64_t local = o->utc + o->offset_min * 60, day = local / 86400;
        const int minute = (int)(local % 86400 / 60);
        living_sky(&sky, o->utc, &o->place);
        sky.weather = (uint8_t)weather;
        sky.crescent = o->place.ramadan && minute >= 12 * 60 && sky.sun < 0 && ramadan_evening(day);
        party = new_year(day, minute);
        if (party) w->living.asleep = false;
        mood = (uint8_t)living_mood(minute, weather, temp, !w->living.asleep, &wear);
        if (party) {
            mood = MOOD_PARTY;
            wear = 0;
        }
    }
    w->living.mood = mood;
    w->living.wear = wear;
    w->living.temp = (int8_t)temp;
    w->living.party = party;

    /* the still picture changes when the sky has visibly changed: every few minutes round sunrise
       and sunset, every quarter of an hour otherwise, and at once for anything else */
    const living_t *shown = &w->living.sky;
    const bool other = !w->living.have_sky || sky.land != shown->land || sky.ground != shown->ground
                       || sky.weather != shown->weather || sky.crescent != shown->crescent || sky.moon != shown->moon
                       || o->place.lat != w->living.lat || o->place.lon != w->living.lon
                       || o->time_known != w->living.timed;
    const int64_t every = abs(sky.sun) < 300 ? 180 : 900;
    if (!other && llabs(o->utc - w->living.sky_at) < every) return;
    if (other || memcmp(&sky, shown, sizeof sky)) {
        w->living.sky = sky;
        w->living.picture++;
    }
    w->living.have_sky = true;
    w->living.sky_at = o->utc;
    w->living.lat = o->place.lat;
    w->living.lon = o->place.lon;
    w->living.timed = o->time_known;
}

void world_set_outside(world_t *w, const outside_t *o)
{
    w->living.outside = *o;
    look(w);
}

void life_wake(world_t *w)
{
    const bool slept = w->living.asleep;
    w->living.alone = 0;
    w->living.yawn = 0;
    w->living.asleep = false;
    if (slept) look(w);
}

/* what it never dozes off during */
static bool stirred(const world_t *w)
{
    return w->p.on || w->b.free || w->b.held || w->b.grab || w->in_hand || w->dizzy > 0
           || fabsf(w->tilt_x) > .25f || fabsf(w->tilt_y) > .25f || w->view != VIEW_HOME || music_playing()
           || w->app.focus.run;
}

void life_step(world_t *w, float dt)
{
    if (stirred(w)) {
        life_wake(w);
    } else if (!w->living.asleep) {
        const outside_t *o = &w->living.outside;
        const int minute = (int)((o->utc + o->offset_min * 60) % 86400 / 60);
        const bool night = o->time_known && (minute >= 22 * 60 || minute < 6 * 60);
        w->living.alone = night ? w->living.alone + dt : 0;
        if (!night) w->living.yawn = 0;
        if (w->living.alone >= ALONE_S && !w->living.party) {
            w->living.yawn += dt / YAWN_S;
            if (w->living.yawn >= 1) {
                w->living.yawn = 0;
                w->living.asleep = true;
            }
        }
    }
    look(w);
}
