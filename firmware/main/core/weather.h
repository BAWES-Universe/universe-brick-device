/*
 * The one weather sheet every Brick reads: the same file for all cities, so reading it says nothing
 * about where the reader is. Made by weather/ in the source folder. Plain C.
 *
 *   brick-weather 1 1766570000        version, and when it was made (seconds since 1970, UTC)
 *   30 24 clear                       city number, whole degrees, sky
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "living.h"

#define WEATHER_SHEET_MAX 8192              /* a longer sheet is not taken */
#define WEATHER_OLD_S (9 * 60 * 60)         /* older than this is no weather at all */
#define WEATHER_EVERY_MS (60 * 60 * 1000)   /* never two requests closer together than this */
#define WEATHER_SPREAD_MS (10 * 60 * 1000)  /* and up to this much later, by chance */

/* How long after one request the next may be made. Each Brick drifts to minutes of its own. */
uint32_t weather_wait_ms(uint32_t random);

/* When the sheet was made, or 0 for something that is not such a sheet. */
int64_t weather_made(const char *sheet, size_t len);
/* The line for this city, if the sheet is fresh at this moment. A line that cannot be read is skipped. */
bool weather_read(const char *sheet, size_t len, int city, int64_t utc, weather_t *sky, int8_t *temp);
