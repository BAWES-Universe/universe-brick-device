/*
 * The board's side of the weather sheet (core/weather.h): one secure request to the address built
 * into this image, at most once an hour (and up to ten minutes later, by chance). With no address (CONFIG_BRICK_WEATHER_URL empty) nothing
 * is made and nothing is asked. The request carries no name, number or city.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "living.h"

/* From the net task. may: joined, the clock set and the screen on. */
void weather_net_tick(bool may);
/* The weather over this city now, if a fresh sheet says so. */
bool weather_net_read(int city, int64_t utc, weather_t *sky, int8_t *temp, int64_t *made);
