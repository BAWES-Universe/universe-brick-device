/*
 * The cities the living background knows: tools/cities.txt. A city has a number that is its own
 * for good; 0 is none chosen.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "living.h"

bool city_known(int number);
/* The city a phone in this time zone starts with, or 0 for a zone that is no place. */
int city_of_zone(const char *zone);
/*
 * Where the device is: the chosen city, else the zone's, else somewhere at the longitude that goes
 * with the clock's offset.
 */
void city_place(int number, const char *zone, int offset_min, place_t *out);
/* For the setup page: how many cities, and the i'th by name. */
int city_count(void);
const char *city_at(int i, int *number);
/* and what its picture is: a land_id_t and a ground_t. */
void city_drawn(int i, int *land, int *ground);
