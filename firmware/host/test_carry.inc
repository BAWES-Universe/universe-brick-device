/* What is carried over a restart: the time, the weather and why it happened. */
#define SECOND_US 1000000ull

static void test_carry(void)
{
    const int64_t noon = 1798200000;
    const uint64_t ticks = 500 * SECOND_US;
    carry_t c;
    int64_t utc = 0;
    uint8_t sky = 9;
    int8_t temp = 99;

    memset(&c, 0xA5, sizeof c);     /* as at power-on */
    CHECK(!carry_time(&c, ticks, &utc) && !carry_weather(&c, 30, noon, &sky, &temp), "noise was believed");

    carry_note_time(&c, noon, ticks);
    CHECK(carry_time(&c, ticks, &utc) && utc == noon, "the time was not kept");
    CHECK(carry_time(&c, ticks + 7 * SECOND_US, &utc) && utc == noon + 7, "a restart of 7 s: %lld", (long long)(utc - noon));
    CHECK(!carry_time(&c, ticks - 1, &utc), "a clock that started again was believed");
    CHECK(!carry_time(&c, ticks + 25 * 3600 * SECOND_US, &utc), "a day-old record was believed");
    CHECK(!carry_weather(&c, 30, noon, &sky, &temp), "weather from nowhere");

    carry_note_weather(&c, 30, noon - 3600, WX_RAIN, -4);
    CHECK(carry_weather(&c, 30, noon, &sky, &temp) && sky == WX_RAIN && temp == -4, "the weather was not kept");
    CHECK(carry_time(&c, ticks, &utc) && utc == noon, "noting the weather lost the time");
    CHECK(!carry_weather(&c, 31, noon, &sky, &temp), "another city's weather");
    CHECK(carry_weather(&c, 30, noon - 3600 + WEATHER_OLD_S, &sky, &temp), "nine hours old is still weather");
    CHECK(!carry_weather(&c, 30, noon - 3600 + WEATHER_OLD_S + 1, &sky, &temp), "a second older is not");

    ((uint8_t *)&c.utc)[0] ^= 1;    /* cut off half way through a write */
    CHECK(!carry_time(&c, ticks, &utc) && !carry_weather(&c, 30, noon, &sky, &temp), "a torn record was believed");
    carry_note_time(&c, noon, ticks);
    CHECK(!carry_weather(&c, 30, noon, &sky, &temp), "the torn record's weather came back");

    carry_note_time(&c, 1000, ticks);
    CHECK(!carry_time(&c, ticks, &utc), "a time before the Brick was made");
}

/* A place is shown without the time: at sunset, as the small town is. */
static void test_place_without_time(void)
{
    world_t w;
    world_init(&w, 0, 3);
    outside_t o = { 0 };
    world_set_outside(&w, &o);
    CHECK(w.living.sky.land == LAND_TOWN, "nowhere is the small town");
    const unsigned picture = w.living.picture;
    o = (outside_t){ .place_known = true, .place = KUWAIT_PLACE };
    world_set_outside(&w, &o);
    CHECK(w.living.sky.land == LAND_KUWAIT && w.living.sky.ground == GROUND_SEA && w.living.sky.sun == 30, "not the place at sunset");
    CHECK(w.living.picture != picture && w.living.temp == TEMP_UNKNOWN && !w.living.sky.crescent, "no new picture, or too much on it");
    living_run(&w, 60);
    CHECK(!w.living.asleep && w.living.mood == MOOD_DAY, "dozed with no clock");
}

static void test_restarts(void)
{
    static restarts_t list;
    char line[160];
    memset(&list, 0xFF, sizeof list);
    restart_t one = { .why = 9, .setup = SETUP_SHOW, .battery = 34 };
    restarts_add(&list, &one);
    CHECK(list.n == 1 && list.at[0].why == 9, "a list that did not read was not started again");
    for (int i = 0; i < 20; i++) {
        one = (restart_t){ .why = 3, .setup = RESTART_UNKNOWN, .battery = (uint8_t)i };
        restarts_add(&list, &one);
    }
    CHECK(list.n == RESTARTS_KEPT && list.at[0].battery == 19 && list.at[RESTARTS_KEPT - 1].battery == 20 - RESTARTS_KEPT,
          "not the newest %d", RESTARTS_KEPT);

    one = (restart_t){ .why = 9, .setup = SETUP_SHOW, .battery = 34, .flags = RESTART_SONG };
    restart_line(&one, line, sizeof line);
    CHECK(!strcmp(line, "supply voltage dropped; setup waiting; battery 34%, no cable, a song playing"), "%s", line);
    one = (restart_t){ .why = 1, .setup = RESTART_UNKNOWN, .battery = RESTART_UNKNOWN };
    restart_line(&one, line, sizeof line);
    CHECK(!strcmp(line, "power came on"), "%s", line);
    one.why = 200;
    restart_line(&one, line, sizeof line);
    CHECK(!strcmp(line, "unknown reason"), "%s", line);
    for (size_t room = 1; room < 40; room++) {
        char *small = malloc(room);
        one = (restart_t){ .why = 9, .setup = SETUP_TRYING, .battery = 100, .flags = 7 };
        restart_line(&one, small, room);
        CHECK(strlen(small) < room, "ran over");
        restart_power_line(0xFF, 0xFF, small, room);
        CHECK(strlen(small) < room, "ran over");
        free(small);
    }
    restart_power_line(0x01, 0x08, line, sizeof line);
    CHECK(!strcmp(line, "turned on by the button, last turned off by a low battery voltage"), "%s", line);
    restart_power_line(0, 0, line, sizeof line);
    CHECK(!strcmp(line, "turned on by nothing it noted, last turned off by nothing it noted"), "%s", line);
}
