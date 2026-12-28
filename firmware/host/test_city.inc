/* The city table and what a time zone leads to. */
static void test_city(void)
{
    CHECK(city_count() >= 300, "%d cities", city_count());
    const char *before = "";
    uint8_t seen[8192] = { 0 };
    int twice = 0, order = 0;
    for (int i = 0; i < city_count(); i++) {
        int number = 0;
        const char *name = city_at(i, &number);
        CHECK(name && *name && number > 0 && number < 8192, "city %d has number %d", i, number);
        if (number <= 0 || number >= 8192) continue;
        twice += seen[number]++ > 0;
        order += strcmp(before, name) > 0;
        before = name;
        place_t p;
        city_place(number, "", 0, &p);
        CHECK(p.lat >= -90 && p.lat <= 90 && p.lon >= -180 && p.lon <= 180 && p.land < LAND_COUNT,
              "%s: %f %f land %d", name, p.lat, p.lon, p.land);
    }
    CHECK(!twice && !order, "%d numbers used twice, %d names out of order", twice, order);
    int number = 0;
    CHECK(!city_at(-1, &number) && !city_at(city_count(), &number), "past the ends");

    static const struct { const char *zone; land_id_t land; float lat; } PHONE[] = {
        { "Asia/Kuwait", LAND_KUWAIT, 29.4f }, { "Asia/Dubai", LAND_DUBAI, 25.2f }, { "Asia/Riyadh", LAND_RIYADH, 24.7f },
        { "Africa/Cairo", LAND_CAIRO, 30.0f }, { "Europe/London", LAND_LONDON, 51.5f }, { "Europe/Paris", LAND_PARIS, 48.9f },
        { "America/New_York", LAND_NEWYORK, 40.7f }, { "US/Eastern", LAND_NEWYORK, 40.7f },
        { "Asia/Shanghai", LAND_TOWN, 31.2f }, { "Asia/Tokyo", LAND_TOKYO, 35.7f }, { "Europe/Kiev", LAND_TOWN, 50.4f },
        { "Asia/Calcutta", LAND_TOWN, 22.6f }, { "Asia/Rangoon", LAND_TOWN, 16.8f },
    };
    for (unsigned i = 0; i < sizeof PHONE / sizeof *PHONE; i++) {
        place_t p;
        city_place(0, PHONE[i].zone, 0, &p);
        CHECK(city_of_zone(PHONE[i].zone) > 0 && p.land == PHONE[i].land && fabsf(p.lat - PHONE[i].lat) < .2f,
              "%s: city %d land %d at %.1f", PHONE[i].zone, city_of_zone(PHONE[i].zone), p.land, p.lat);
    }
    place_t p;
    city_place(0, "Etc/UTC", 180, &p);
    CHECK(!city_of_zone("Etc/UTC") && !city_of_zone("") && !city_of_zone(NULL) && p.land == LAND_TOWN && p.lon == 45,
          "no place: land %d at %.1f", p.land, p.lon);
    /* a chosen city wins over the phone's zone; a number nobody has does not */
    city_place(city_of_zone("Europe/London"), "Asia/Kuwait", 0, &p);
    CHECK(p.land == LAND_LONDON, "chosen city: land %d", p.land);
    city_place(8000, "Asia/Kuwait", 180, &p);
    CHECK(p.land == LAND_KUWAIT, "unknown number: land %d", p.land);
}
