#include "city.h"

#include <string.h>

#include "cities.h"

static int of_number(int number)
{
    for (int i = 0; i < CITY_COUNT; i++)
        if (CITIES[i].number == number) return i;
    return -1;
}

static int of_zone(const char *zone)
{
    int lo = 0, hi = CITY_ZONE_COUNT - 1;
    while (zone && lo <= hi) {
        const int mid = (lo + hi) / 2, at = strcmp(zone, CITY_ZONES[mid].zone);
        if (!at) return CITY_ZONES[mid].city;
        if (at < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return -1;
}

bool city_known(int number) { return number > 0 && of_number(number) >= 0; }

int city_of_zone(const char *zone)
{
    const int i = of_zone(zone);
    return i < 0 ? 0 : CITIES[i].number;
}

void city_place(int number, const char *zone, int offset_min, place_t *out)
{
    int i = number ? of_number(number) : -1;
    if (i < 0) i = of_zone(zone);
    if (i < 0) {
        *out = (place_t){ 30, offset_min / 4.0f, LAND_TOWN, GROUND_GRASS, 0 };
        return;
    }
    *out = (place_t){ CITIES[i].lat / 100.0f, CITIES[i].lon / 100.0f, CITIES[i].land, CITIES[i].ground,
                      CITIES[i].ramadan };
}

int city_count(void) { return CITY_COUNT; }

const char *city_at(int i, int *number)
{
    if (i < 0 || i >= CITY_COUNT) return NULL;
    *number = CITIES[i].number;
    return CITIES[i].name;
}

void city_drawn(int i, int *land, int *ground)
{
    const bool known = i >= 0 && i < CITY_COUNT;
    *land = known ? CITIES[i].land : LAND_TOWN;
    *ground = known ? CITIES[i].ground : GROUND_GRASS;
}
