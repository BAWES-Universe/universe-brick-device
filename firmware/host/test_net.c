/*
 * Tests for what needs no radio: Wi-Fi setup's steps and every way it fails, what the phone
 * sends and is sent, the code on the screen, the clock, and the screens themselves.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "clock.h"
#include "pc.h"
#include "city.h"
#include "portal.h"
#include "weather.h"
#include "qrcodegen.h"
#include "render_int.h"
#include "setup.h"
#include "world.h"

static int failures, checks;
#define CHECK(cond, ...)                                    \
    do {                                                    \
        checks++;                                           \
        if (!(cond)) {                                      \
            failures++;                                     \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);     \
            printf(__VA_ARGS__);                            \
            printf("\n");                                   \
        }                                                   \
    } while (0)

static const uint8_t RANDOM[12] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
static const char SECRET_NAME[] = "Test Network 9", SECRET_PASS[] = "correct horse 77";

static wifi_creds_t creds(void)
{
    wifi_creds_t c = { 0 };
    strcpy(c.ssid, SECRET_NAME);
    strcpy(c.pass, SECRET_PASS);
    strcpy(c.zone, "Asia/Kuwait");
    c.offset_min = 180;
    return c;
}

/* every line the board would log while these steps run */
static char said[8192];
static void note_line(const setup_t *s)
{
    char line[80];
    setup_line(s, line, sizeof line);
    static char last[80];
    if (!strcmp(line, last)) return;
    strcpy(last, line);
    if (strlen(said) + strlen(line) + 2 < sizeof said) {
        strcat(said, line);
        strcat(said, "\n");
    }
}

static setup_t shown(void)
{
    setup_t s = { 0 };
    CHECK(setup_open(&s, RANDOM) == ACT_START && s.stage == SETUP_STARTING, "did not open");
    note_line(&s);
    setup_started(&s);
    CHECK(s.stage == SETUP_SHOW, "no code shown");
    note_line(&s);
    return s;
}

static int rejoins;             /* tries at the remembered network, told apart from the rest */

static int after(setup_t *s, uint32_t ms)
{
    int what = 0;
    for (uint32_t t = 0; t < ms; t += 50) {
        const int now = setup_tick(s, 50);
        if (now & ACT_REJOIN) rejoins++;
        what |= now & ~ACT_REJOIN;
        note_line(s);
    }
    return what;
}

/* how many times the remembered network is tried in this long */
static int tries_in(setup_t *s, uint32_t ms)
{
    const int before = rejoins;
    after(s, ms);
    return rejoins - before;
}

static bool all_in(const char *s, const char *signs)
{
    for (; *s; s++)
        if (!strchr(signs, *s)) return false;
    return true;
}

static void test_name_and_password(void)
{
    setup_t s = shown();
    CHECK(!strncmp(s.name, "Brick-", 6) && strlen(s.name) == 10, "name %s", s.name);
    CHECK(strlen(s.pass) == 8 && all_in(s.pass, "23456789abcdefghjkmnpqrstuvwxyz"), "password %s", s.pass);
    CHECK(all_in(s.name + 6, "23456789ABCDEFGHJKMNPQRSTUVWXYZ"), "name %s", s.name);
    CHECK(setup_open(&s, RANDOM) == 0, "opened twice");
    setup_t other = { 0 };
    const uint8_t more[12] = { 200, 100, 50, 25, 12, 66, 77, 88, 99, 111, 122, 133 };
    setup_open(&other, more);
    CHECK(strcmp(other.pass, s.pass) && strcmp(other.name, s.name), "not new each time");
}

static void test_it_works(void)
{
    setup_t s = shown();
    setup_station(&s, true);
    setup_requested(&s, true);
    CHECK(s.stage == SETUP_PAGE, "page not noticed");
    const wifi_creds_t c = creds();
    CHECK(setup_submit(&s, &c) == ACT_CONNECT && s.stage == SETUP_TRYING, "not tried");
    CHECK(!strcmp(s.trial.ssid, SECRET_NAME), "tried the wrong network");
    note_line(&s);
    CHECK(setup_submit(&s, &c) == 0, "a second send while trying was taken");
    CHECK(setup_got_address(&s) == ACT_CHECK && s.stage == SETUP_CHECKING, "no check for internet");
    CHECK(after(&s, 3000) == 0, "gave up too soon");
    CHECK(setup_internet(&s) == ACT_SAVE && s.stage == SETUP_DONE, "not saved");
    note_line(&s);
    CHECK(after(&s, 4900) == 0, "closed before 5 s");
    CHECK(after(&s, 200) == ACT_STOP && s.stage == SETUP_OFF, "did not close after 5 s");
    CHECK(!s.trial.pass[0] && !s.pass[0], "passwords kept after closing");
}

static void fails_with(int reason, int times, setup_fail_t why, const char *what)
{
    setup_t s = shown();
    setup_station(&s, true);
    const wifi_creds_t c = creds();
    setup_submit(&s, &c);
    for (int i = 1; i < times; i++) CHECK(setup_lost(&s, reason) == ACT_CONNECT, "%s: not tried again", what);
    CHECK(setup_lost(&s, reason) == ACT_DROP && s.stage == SETUP_FAILED && s.fail == why, "%s: stage %d fail %d", what,
          s.stage, s.fail);
    note_line(&s);
    CHECK(!s.trial.pass[0] && !s.trial.ssid[0], "%s: the failed password was kept", what);
    CHECK(setup_submit(&s, &c) == ACT_CONNECT && s.fail == FAIL_NONE, "%s: could not try again", what);
}

static void test_it_fails(void)
{
    fails_with(15, 2, FAIL_PASSWORD, "4-way handshake");
    fails_with(202, 2, FAIL_PASSWORD, "auth failed");
    fails_with(204, 2, FAIL_PASSWORD, "handshake");
    fails_with(201, 3, FAIL_NOT_FOUND, "no such network");
    fails_with(212, 3, FAIL_NOT_FOUND, "too weak");
    fails_with(210, 3, FAIL_OTHER, "wrong kind of security");
    fails_with(203, 3, FAIL_OTHER, "refused");

    /* however long the tick that ends a try, the wait for the remembered network starts after it */
    setup_t late = shown();
    wifi_creds_t mine = creds();
    mine.who = 77;
    setup_submit(&late, &mine);
    CHECK(setup_tick(&late, SETUP_TRY_MS + 2000) == ACT_DROP, "tried again as it failed");
    CHECK(late.who == 77 && !late.trial.who, "whose try it was is not kept");

    setup_t s = shown();
    const wifi_creds_t c = creds();
    setup_submit(&s, &c);
    CHECK(after(&s, SETUP_TRY_MS - 100) == 0 && s.stage == SETUP_TRYING, "gave up early");
    CHECK(after(&s, 200) == ACT_DROP && s.fail == FAIL_OTHER, "silence: fail %d", s.fail);

    s = shown();
    setup_submit(&s, &c);
    setup_got_address(&s);
    CHECK(after(&s, SETUP_CHECK_MS - 100) == 0, "gave up on the time server early");
    CHECK(after(&s, 200) == ACT_DROP && s.fail == FAIL_NO_INTERNET, "no internet: fail %d", s.fail);
    note_line(&s);
    CHECK(setup_internet(&s) == 0 && s.stage == SETUP_FAILED, "a late answer saved a failed network");

    /* the time server is blocked but names resolve: saved, and said */
    s = shown();
    setup_submit(&s, &c);
    setup_got_address(&s);
    setup_named(&s);
    CHECK(after(&s, SETUP_CHECK_MS - 100) == 0, "saved before the time server had its time");
    CHECK(after(&s, 200) == ACT_SAVE && s.stage == SETUP_DONE && s.fail == FAIL_NO_INTERNET, "not saved without a clock");
    note_line(&s);
    CHECK(after(&s, SETUP_DONE_MS + 1000) == 0, "closed before it could be read");
    CHECK(after(&s, SETUP_UNTIMED_MS) == ACT_STOP, "did not close");

    s = shown();
    setup_submit(&s, &c);
    setup_got_address(&s);
    setup_named(&s);
    after(&s, SETUP_CHECK_MS + 100);
    CHECK(setup_internet(&s) == 0 && s.fail == FAIL_NONE, "a late answer did not clear the warning");

    /* names resolved on the last try say nothing about this one */
    s = shown();
    setup_submit(&s, &c);
    setup_got_address(&s);
    setup_named(&s);
    setup_lost(&s, 8 + 195);
    setup_got_address(&s);
    CHECK(after(&s, SETUP_CHECK_MS + 100) == ACT_DROP && s.fail == FAIL_NO_INTERNET, "an old lookup counted");

    s = shown();
    setup_submit(&s, &c);
    setup_got_address(&s);
    CHECK(setup_lost(&s, 8 + 195) == ACT_CONNECT && s.stage == SETUP_TRYING, "dropped while checking: not rejoined");
    CHECK(setup_got_address(&s) == ACT_CHECK, "not checked again");

    /* events that arrive when nothing is being tried change nothing */
    s = shown();
    CHECK(setup_lost(&s, 15) == 0 && setup_got_address(&s) == 0 && setup_internet(&s) == 0 && s.stage == SETUP_SHOW,
          "an old event moved the screen");
    setup_t off = { 0 };
    CHECK(setup_submit(&off, &c) == 0 && setup_tick(&off, 1000) == 0 && setup_close(&off) == 0, "closed setup acted");
}

static void test_waiting(void)
{
    setup_t s = shown();
    CHECK(after(&s, SETUP_MANUAL_MS - 100) == 0 && !setup_show_manual(&s), "name and password shown early");
    after(&s, 200);
    CHECK(setup_show_manual(&s) && !setup_show_address(&s), "no name and password for a phone that cannot scan");
    CHECK(after(&s, SETUP_ALONE_MS - SETUP_MANUAL_MS - 200) == 0, "closed before 5 minutes alone");
    CHECK(after(&s, 200) == ACT_STOP, "not closed after 5 minutes alone");

    s = shown();
    after(&s, SETUP_ALONE_MS - 5000);
    setup_station(&s, true);
    CHECK(!setup_show_manual(&s), "the joined phone was not noticed");
    CHECK(after(&s, SETUP_ADDRESS_MS - 100) == 0 && !setup_show_address(&s), "address shown early");
    after(&s, 200);
    CHECK(setup_show_address(&s), "no address after 20 s without the page");
    setup_requested(&s, true);
    CHECK(s.stage == SETUP_PAGE && !setup_show_address(&s), "address left up");
    CHECK(after(&s, SETUP_QUIET_MS - 200) == 0, "closed on a phone that is there");
    CHECK(after(&s, 400) == ACT_STOP, "a phone that asks nothing kept it open");

    s = shown();
    setup_station(&s, true);
    setup_requested(&s, true);
    after(&s, 1000);
    setup_station(&s, false);
    CHECK(s.stage == SETUP_SHOW, "the code did not come back when the phone left");
    CHECK(after(&s, SETUP_ALONE_MS - 100) == 0, "the 5 minutes did not start again");
    CHECK(after(&s, 200) == ACT_STOP, "not closed");

    setup_t stuck = { 0 };
    setup_open(&stuck, RANDOM);
    CHECK(after(&stuck, SETUP_TRY_MS + 100) == ACT_STOP, "a network that never came up was waited on for ever");

    s = shown();
    CHECK(setup_close(&s) == ACT_STOP && s.stage == SETUP_OFF, "BOOT did not close");
}

/* The old network stays the Brick's until a new one works. */
static void test_remembered(void)
{
    setup_t s = shown();
    CHECK(!tries_in(&s, SETUP_REJOIN_FIRST_MS - 100), "tried before the networks were looked for");
    CHECK(tries_in(&s, 200) == 1, "not tried while nobody has joined");
    CHECK(!tries_in(&s, SETUP_REJOIN_MS - 200), "tried again too soon for a phone to get in");
    CHECK(tries_in(&s, 200) == 1, "not tried again");

    /* a phone on the Brick's network: the radio stays with it */
    setup_station(&s, true);
    CHECK(!tries_in(&s, 2 * SETUP_REJOIN_MS), "tried with a phone there");
    setup_requested(&s, true);
    CHECK(!tries_in(&s, 2 * SETUP_REJOIN_MS), "tried while the page is open");
    setup_station(&s, false);
    CHECK(!tries_in(&s, SETUP_REJOIN_MS - 100), "tried at once when the phone left");
    CHECK(tries_in(&s, 200) == 1, "not tried after the phone left");

    /* a new network that does not work: back to the old one at once, phone or not */
    s = shown();
    setup_station(&s, true);
    setup_requested(&s, true);
    wifi_creds_t c = { .ssid = "Home", .pass = "wrong one" };
    CHECK(setup_submit(&s, &c) == ACT_CONNECT, "not tried");
    CHECK(!tries_in(&s, 1000), "the old one was tried during a try of the new");
    CHECK(setup_lost(&s, 202) == ACT_CONNECT && setup_lost(&s, 202) == ACT_DROP, "did not fail");
    CHECK(!tries_in(&s, SETUP_BACK_MS - 100), "the phone was given no time to hear it");
    CHECK(tries_in(&s, 200) == 1, "not back to the old one at once");
    CHECK(!tries_in(&s, 2 * SETUP_REJOIN_MS), "tried again with the phone there");
    setup_station(&s, false);
    CHECK(tries_in(&s, SETUP_REJOIN_MS + 100) == 1, "not tried once the phone left");

    /* sending another one in the pause calls the return off */
    s = shown();
    setup_station(&s, true);
    setup_submit(&s, &c);
    setup_lost(&s, 202);
    setup_lost(&s, 202);
    CHECK(setup_submit(&s, &c) == ACT_CONNECT && !tries_in(&s, SETUP_BACK_MS + 100), "the old one cut into the new try");

    /* never while joining the new one, once it worked, or before the Brick's network is up */
    after(&s, 0);
    CHECK(setup_got_address(&s) == ACT_CHECK && !tries_in(&s, 1000), "tried while checking");
    CHECK(setup_internet(&s) == ACT_SAVE && !tries_in(&s, SETUP_DONE_MS - 100), "tried once the new one worked");
    setup_t starting = { 0 };
    setup_open(&starting, RANDOM);
    CHECK(!tries_in(&starting, SETUP_REJOIN_FIRST_MS + 100), "tried while the Brick's network came up");

    /* and nothing after setup has closed */
    s = shown();
    setup_close(&s);
    CHECK(!tries_in(&s, SETUP_REJOIN_MS), "tried after setup closed");
}

static void test_pauses(void)
{
    const uint32_t want[] = { 2000, 4000, 8000, 16000, 32000, 64000, 128000, 256000, 300000, 300000 };
    for (int i = 0; i < 10; i++) CHECK(net_pause_ms(i) == want[i], "pause %d is %u", i, net_pause_ms(i));
    CHECK(net_pause_ms(1000000) == 300000 && net_pause_ms(-4) == 2000, "out of range pause");
}

/* the source files that run only on the board */
static char *source(const char *name)
{
    char path[600];
    snprintf(path, sizeof path, "%s/%s", MAIN_DIR, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    static char text[2][128 * 1024];
    static int which;
    which ^= 1;
    const size_t n = fread(text[which], 1, sizeof text[0] - 1, f);
    text[which][n] = 0;
    fclose(f);
    return text[which];
}

static int count(const char *text, const char *what)
{
    int n = 0;
    for (const char *p = text; (p = strstr(p, what)) != NULL; p += strlen(what)) n++;
    return n;
}

static void test_nothing_secret_in_the_log(void)
{
    /* everything above logged through setup_line while it held these */
    CHECK(strstr(said, "failed, password") && strstr(said, "failed, nointernet") && strstr(said, "setup: done"),
          "the lines did not cover every stage");
    CHECK(!strstr(said, SECRET_NAME) && !strstr(said, SECRET_PASS), "a network name or password reached a log line");
    setup_t s = shown();
    CHECK(!strstr(said, s.pass) && !strstr(said, s.name), "the Brick's own name or password reached a log line");

    /* net.c logs through say() alone, and only words are handed to it */
    const char *net = source("net.c"), *page = source("setup_page.c");
    CHECK(net && page, "sources not found");
    if (!net || !page) return;
    CHECK(count(net, "ESP_LOG") - count(net, "ESP_LOG_NONE") == 1, "net.c logs outside say()");
    CHECK(count(page, "ESP_LOG") == 0, "setup_page.c logs");
    CHECK(count(net, "printf(") == count(net, "snprintf(") && count(page, "printf(") == count(page, "snprintf("),
          "printed to the console");
    for (const char *p = net; (p = strstr(p, "say(")) != NULL; p += 4) {
        const char *arg = p + 4;
        CHECK(*arg == '"' || !strncmp(arg, "line)", 5) || !strncmp(arg, "words)", 6) || !strncmp(arg, "const char", 10)
              || !strncmp(arg, "m->type == MSG_PHONE_CAME ? \"", 29), "say() given %.30s", arg);
    }
    for (const char *p = net; (p = strstr(p, "say_number(")) != NULL; p += 11) {
        const char *arg = p + 11;
        CHECK(*arg == '"' || !strncmp(arg, "const char", 10), "say_number() given %.30s", arg);
    }
    const char *quiet = strstr(net, "static const char *const tags[]");
    CHECK(quiet && strstr(quiet, "\"wifi\"") && strstr(quiet, "esp_log_level_set(tags[i], ESP_LOG_NONE)"),
          "the radio's own log is not switched off");
}

static void test_weather(void)
{
    static const char SHEET[] = "brick-weather 1 1000000\n30 24 clear\n3 -7 snow\r\n31 x rain\n32 100 rain\n"
                                "33 12 hail\n34 12 rain extra\n\nrubbish\n35 0 fog\n36 41 clouds\n37 30 storm";
    const size_t len = sizeof SHEET - 1;
    weather_t sky = WX_CLEAR;
    int8_t temp = 0;
    CHECK(weather_made(SHEET, len) == 1000000, "when it was made");
    CHECK(weather_read(SHEET, len, 30, 1000000, &sky, &temp) && sky == WX_CLEAR && temp == 24, "city 30");
    CHECK(weather_read(SHEET, len, 3, 1000000, &sky, &temp) && sky == WX_SNOW && temp == -7, "city 3, not 30 or 33");
    CHECK(weather_read(SHEET, len, 35, 1000000, &sky, &temp) && sky == WX_FOG && temp == 0, "after bad lines");
    CHECK(weather_read(SHEET, len, 36, 1000000, &sky, &temp) && sky == WX_CLOUDS && temp == 41, "clouds");
    CHECK(weather_read(SHEET, len, 37, 1000000, &sky, &temp) && sky == WX_STORM, "a last line with no end");
    for (int city = 31; city <= 34; city++)
        CHECK(!weather_read(SHEET, len, city, 1000000, &sky, &temp), "the bad line of city %d was read", city);
    CHECK(!weather_read(SHEET, len, 38, 1000000, &sky, &temp), "a city that is not there");
    CHECK(!weather_read(SHEET, len, 0, 1000000, &sky, &temp), "no city");
    CHECK(weather_read(SHEET, len, 30, 1000000 + 9 * 60 * 60, &sky, &temp), "nine hours old is still weather");
    CHECK(!weather_read(SHEET, len, 30, 1000000 + 9 * 60 * 60 + 1, &sky, &temp), "a second older is not");
    CHECK(weather_wait_ms(0) == 60 * 60 * 1000, "never sooner than an hour");
    CHECK(weather_wait_ms(10 * 60 * 1000 - 1) == 70 * 60 * 1000 - 1, "nor later than seventy minutes");
    for (uint32_t r = 0, x = 1; r < 1000; r++, x = x * 1664525u + 1013904223u)
        CHECK(weather_wait_ms(x) >= 3600000u && weather_wait_ms(x) < 4200000u, "a wait out of range");
    CHECK(weather_read(SHEET, len, 30, 1000000 - 600, &sky, &temp), "a clock a little behind");
    CHECK(!weather_read(SHEET, len, 30, 1000000 - 7200, &sky, &temp), "a sheet from the future");
    static const char *const not_one[] = { "", "brick-weather 2 1000000\n30 24 clear", "<html>", "brick-weather 1 \n",
                                           "brick-weather 1 10x\n30 24 clear" };
    for (size_t i = 0; i < sizeof not_one / sizeof *not_one; i++)
        CHECK(!weather_made(not_one[i], strlen(not_one[i])), "taken for a sheet: %s", not_one[i]);
    CHECK(!weather_made(SHEET, WEATHER_SHEET_MAX + 1) && !weather_made(NULL, 100), "too long, or nothing");

    /* noise: nothing may run over (checked with the address checker) */
    uint32_t r = 99;
    for (int i = 0; i < 20000; i++) {
        r = r * 1664525u + 1013904223u;
        const size_t cut = (r >> 8) % len;
        char *copy = malloc(cut + 1);
        memcpy(copy, SHEET, cut);
        if (cut) copy[(r >> 3) % cut] = (char)(r >> 24);
        weather_read(copy, cut, 30, 1000000, &sky, &temp);
        free(copy);
    }
}

static bool form_ok(const char *body, wifi_creds_t *c) { return portal_form(body, strlen(body), c) == NULL; }

static void test_form(void)
{
    wifi_creds_t c;
    CHECK(form_ok("ssid=Home+Net&pass=p%40ss%26word1&tz=Asia%2FKuwait&off=180", &c), "a plain form refused");
    CHECK(!strcmp(c.ssid, "Home Net") && !strcmp(c.pass, "p@ss&word1") && !strcmp(c.zone, "Asia/Kuwait")
          && c.offset_min == 180, "read wrong: %s %s %s %d", c.ssid, c.pass, c.zone, c.offset_min);
    CHECK(form_ok("ssid=Cafe&pass=&tz=&off=-300", &c) && !c.pass[0] && c.offset_min == -300, "an open network refused");
    CHECK(form_ok("ssid=%D8%A8%D9%8A%D8%AA&pass=12345678", &c) && !strcmp(c.ssid, "\xd8\xa8\xd9\x8a\xd8\xaa"),
          "an Arabic name");
    CHECK(form_ok("ssid=a&tz=%3Cscript%3E&off=99999", &c) && !c.zone[0] && !c.offset_min, "rubbish zone kept");
    const int london = city_of_zone("Europe/London");
    char with_city[64];
    snprintf(with_city, sizeof with_city, "ssid=a&city=%d", london);
    CHECK(form_ok(with_city, &c) && c.city == london, "the chosen city was not read: %d", c.city);
    static const char *const no_city[] = { "ssid=a", "ssid=a&city=", "ssid=a&city=0", "ssid=a&city=9999",
                                           "ssid=a&city=3x", "ssid=a&city=-3" };
    for (size_t i = 0; i < sizeof no_city / sizeof *no_city; i++)
        CHECK(form_ok(no_city[i], &c) && !c.city, "%s gave city %d", no_city[i], c.city);

    CHECK(form_ok("ssid=a&id=4294967295", &c) && c.who == 4294967295u, "the page's number: %u", (unsigned)c.who);
    CHECK(form_ok("ssid=a", &c) && !c.who && form_ok("ssid=a&id=4294967296", &c) && !c.who
          && form_ok("ssid=a&id=12x", &c) && !c.who, "a number that is none was kept");

    char body[1200];
    snprintf(body, sizeof body, "ssid=%.*s&pass=12345678", 32, "abcdefghijklmnopqrstuvwxyz0123456789");
    CHECK(form_ok(body, &c) && strlen(c.ssid) == 32, "a 32 letter name refused");
    snprintf(body, sizeof body, "ssid=%.*s&pass=12345678", 33, "abcdefghijklmnopqrstuvwxyz0123456789");
    CHECK(!form_ok(body, &c), "a 33 letter name taken");
    const char *hex64 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    snprintf(body, sizeof body, "ssid=a&pass=%s", hex64);
    CHECK(form_ok(body, &c) && strlen(c.pass) == 64, "a 64 digit key refused");
    snprintf(body, sizeof body, "ssid=a&pass=%sa", hex64);
    CHECK(!form_ok(body, &c), "65 letters taken");
    snprintf(body, sizeof body, "ssid=a&pass=%.*sz", 63, hex64);
    CHECK(!form_ok(body, &c), "64 letters that are no key taken");
    snprintf(body, sizeof body, "ssid=a&pass=%.*s", 63, hex64);
    CHECK(form_ok(body, &c), "63 letters refused");

    static const char *const bad[] = {
        "", "ssid=", "pass=12345678", "ssid=a&pass=1234567", "ssid=a%00b", "ssid=a&pass=1234%0012345678",
        "ssid=a%2", "ssid=a%zz", "ssid=a&ssid=b", "ssid=a&admin=1", "ssid", "&&", "ssid=a&pass=12345678%0A",
        "ssid=a&tz=xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx",
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) CHECK(!form_ok(bad[i], &c), "taken: %s", bad[i]);
    memset(body, 'a', sizeof body);
    memcpy(body, "ssid=", 5);
    CHECK(portal_form(body, 600, &c) != NULL, "a long form taken");
    CHECK(portal_form(NULL, 4, &c) != NULL, "no body taken");

    /* noise: nothing may run over, whatever arrives (checked with the address checker) */
    static const char bits[] = "ssid=pass&tz%0123456789abcdef+off-";
    uint32_t r = 7;
    for (int i = 0; i < 20000; i++) {
        r = r * 1103515245u + 12345u;
        const size_t len = (r >> 8) % 600;
        char *noise = malloc(len + 1);
        for (size_t k = 0; k < len; k++) {
            r = r * 1103515245u + 12345u;
            noise[k] = (r >> 30) ? bits[(r >> 8) % (sizeof bits - 1)] : (char)(r >> 16);
        }
        if (!portal_form(noise, len, &c))
            CHECK(strlen(c.ssid) >= 1 && strlen(c.ssid) <= 32 && strlen(c.pass) <= 64, "lengths after noise");
        free(noise);
    }
}

static void test_networks(void)
{
    portal_net_t l[40] = { { "Home", -70, false, false }, { "", -20, false, false }, { "Cafe", -80, true, false },
                           { "Home", -50, false, false }, { "bad\xff", -10, false, false }, { "tab\t", -10, false, false } };
    const int n = portal_sort(l, 6);
    CHECK(n == 2 && !strcmp(l[0].name, "Home") && l[0].rssi == -50 && !strcmp(l[1].name, "Cafe"), "sorted: %d %s", n, l[0].name);
    for (int i = 0; i < 40; i++) {
        memset(&l[i], 0, sizeof l[i]);
        snprintf(l[i].name, sizeof l[i].name, "n%d", i);
        l[i].rssi = (int8_t)(-90 + i);
    }
    CHECK(portal_sort(l, 40) == PORTAL_NETWORKS && !strcmp(l[0].name, "n39"), "not the 20 strongest");

    portal_net_t odd[2] = { { "a\"b\\<img src=x>", -40, false, false }, { "Office", -60, false, true } };
    char json[512];
    portal_networks_json(odd, 2, json, sizeof json);
    CHECK(!strcmp(json, "[{\"name\":\"a\\\"b\\\\\\u003cimg src=x\\u003e\",\"bars\":4,\"open\":false,\"unusable\":false},"
                        "{\"name\":\"Office\",\"bars\":3,\"open\":false,\"unusable\":true}]"), "json %s", json);
    for (size_t room = 3; room < sizeof json; room++) {
        char *small = malloc(room);
        const size_t len = portal_networks_json(odd, 2, small, room);
        CHECK(len < room && small[0] == '[' && small[len - 1] == ']' && (len == 2 || small[len - 2] == '}'),
              "cut list in %zu bytes: %s", room, small);
        free(small);
    }
}

static void test_names_and_routes(void)
{
    const uint8_t ip[4] = { 192, 168, 4, 1 };
    uint8_t q[64] = { 0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0 };
    static const char name[] = "\x07" "captive" "\x05" "apple" "\x03" "com";
    memcpy(q + 12, name, sizeof name);
    size_t len = 12 + sizeof name;
    q[len + 1] = 1;     /* type A */
    q[len + 3] = 1;     /* class IN */
    len += 4;
    uint8_t a[128];
    size_t n = portal_dns(q, len, a, sizeof a, ip);
    CHECK(n == len + 16 && a[0] == 0x12 && a[1] == 0x34 && (a[2] & 0x80) && !a[3] && a[7] == 1 && !memcmp(a + n - 4, ip, 4),
          "name not answered: %zu", n);
    q[len - 3] = 28;    /* type AAAA: no such address, but no error */
    n = portal_dns(q, len, a, sizeof a, ip);
    CHECK(n == len && !a[7], "v6 question: %zu", n);
    q[len - 3] = 1;
    CHECK(!portal_dns(q, len - 1, a, sizeof a, ip) && !portal_dns(q, 11, a, sizeof a, ip)
          && !portal_dns(q, len, a, len, ip), "a broken question was answered");
    q[12] = 200;
    CHECK(!portal_dns(q, len, a, sizeof a, ip), "a bad name was answered");
    q[12] = 7;
    q[2] = 0x80;
    CHECK(!portal_dns(q, len, a, sizeof a, ip), "an answer was answered");
    uint32_t r = 99;
    for (int i = 0; i < 20000; i++) {
        r = r * 1103515245u + 12345u;
        const size_t l = (r >> 8) % 300;
        uint8_t *noise = calloc(1, l + 1), *out = malloc(l + 16);
        for (size_t k = 0; k < l; k++) {
            r = r * 1103515245u + 12345u;
            noise[k] = (uint8_t)(r >> 24);
        }
        if (l > 6) noise[2] = 1, noise[4] = 0, noise[5] = 1;
        portal_dns(noise, l, out, l + 16, ip);
        free(noise);
        free(out);
    }

    /* the addresses phones ask to see whether they are online all lead to the page */
    static const char *const probes[] = { "/generate_204", "/gen_204", "/hotspot-detect.html", "/connecttest.txt",
                                          "/ncsi.txt", "/library/test/success.html", "/redirect", "/canonical.html",
                                          "/favicon.ico", "/networksx", "/status/x" };
    for (size_t i = 0; i < sizeof probes / sizeof *probes; i++)
        CHECK(portal_route(probes[i], false) == ROUTE_REDIRECT, "not redirected: %s", probes[i]);
    CHECK(portal_route("/", false) == ROUTE_PAGE && portal_route("/?x=1", false) == ROUTE_PAGE
          && portal_route("/networks", false) == ROUTE_NETWORKS && portal_route("/status?t=2", false) == ROUTE_STATUS
          && portal_route("/connect", true) == ROUTE_CONNECT && portal_route("/scan", true) == ROUTE_SCAN, "routes");
    CHECK(portal_route("/cities?tz=Asia%2FKuwait", false) == ROUTE_CITIES, "the city list's address");
    char zone[41];
    portal_query_zone("/cities?tz=America%2FNew_York", zone, sizeof zone);
    CHECK(!strcmp(zone, "America/New_York"), "zone from the address: %s", zone);
    portal_query_zone("/cities?tz=GMT%2B3&x=1", zone, sizeof zone);
    CHECK(!strcmp(zone, "GMT+3") || !strcmp(zone, "GMT 3") || !zone[0], "a plus in the zone: %s", zone);
    static const char *const no_zone[] = { "/cities", "/cities?", "/cities?x=1", "/cities?tz=", "/cities?tz=%3Cb%3E",
                                           "/cities?tz=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa" };
    for (size_t i = 0; i < sizeof no_zone / sizeof *no_zone; i++) {
        portal_query_zone(no_zone[i], zone, sizeof zone);
        CHECK(!zone[0], "%s gave a zone %s", no_zone[i], zone);
    }
    static char list[16 * 1024];
    const int london = city_of_zone("Europe/London");
    const size_t got = portal_cities_json(london, london, list, sizeof list);
    char mine[32];
    snprintf(mine, sizeof mine, "{\"mine\":%d,\"zone\":%d,", london, london);
    CHECK(got == strlen(list) && got > 5000 && !strncmp(list, mine, strlen(mine)) && !strcmp(list + got - 3, "]]}"),
          "the city list: %zu bytes, %.40s", got, list);
    CHECK(strstr(list, "\"Kuwait City\",0,0]") && !strchr(list, '\\'), "the city list's names");
    CHECK(strstr(list, "\"Abidjan\",9,0]") && strstr(list, "\"Tokyo\",8,"), "what a city's picture is");
    CHECK(!portal_cities_json(london, london, list, 200), "a list that does not fit was sent");
    CHECK(portal_cities_json(9999, 9999, list, sizeof list) && !strncmp(list, "{\"mine\":0,\"zone\":0,", 19),
          "an unknown city chosen");
    CHECK(portal_route("/connect", false) == ROUTE_REDIRECT && portal_route("/", true) == ROUTE_REDIRECT, "wrong method");

    CHECK(portal_header_exact("http://192.168.4.1", "http://192.168.4.1"), "our own page refused");
    CHECK(!portal_header_exact("http://192.168.4.1.example.org", "http://192.168.4.1")
          && !portal_header_exact("192.168.4.10", "192.168.4.1") && !portal_header_exact("192.168.4", "192.168.4.1"),
          "a header that only starts like ours is taken");
    CHECK(portal_form_type("application/x-www-form-urlencoded")
          && portal_form_type("application/x-www-form-urlencoded;charset=UTF-8")
          && !portal_form_type("application/x-www-form-urlencodedx")
          && !portal_form_type("application/x-www-form-urlencoded junk")
          && portal_form_type("application/x-www-form-urlencoded ; charset=UTF-8") && !portal_form_type("text/plain"), "form type");

    char text[64];
    CHECK(portal_wifi_text("Brick-7F3K", "abcd2345", text, sizeof text)
          && !strcmp(text, "WIFI:T:WPA;S:Brick-7F3K;P:abcd2345;;"), "code text %s", text);
    CHECK(portal_wifi_text("a;b,c:d", "x\\y\"z", text, sizeof text)
          && !strcmp(text, "WIFI:T:WPA;S:a\\;b\\,c\\:d;P:x\\\\y\\\"z;;"), "escaped %s", text);
    CHECK(!portal_wifi_text("Brick-7F3K", "abcd2345", text, 20), "cut short and kept");
}

static int64_t utc(int y, int mo, int d, int h, int mi)
{
    static const int before[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    int64_t days = 0;
    for (int k = 1970; k < y; k++) days += (k % 4 == 0 && k % 100) || k % 400 == 0 ? 366 : 365;
    days += before[mo - 1] + d - 1 + (mo > 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0));
    return days * 86400 + h * 3600 + mi * 60;
}

static void shows(const char *zone, int64_t at, const char *want)
{
    clock_rule_t r;
    char got[6] = "";
    CHECK(clock_find_zone(zone, &r), "no zone %s", zone);
    clock_text(&r, at, got, sizeof got);
    CHECK(!strcmp(got, want), "%s shows %s, wanted %s", zone, got, want);
}

static void test_clock(void)
{
    shows("Asia/Kuwait", utc(2026, 12, 23, 19, 45), "10:45");
    shows("Asia/Kuwait", utc(2026, 6, 1, 9, 5), "12:05");
    shows("Asia/Kolkata", utc(2027, 1, 1, 0, 0), "5:30");
    /* summer time starts and ends to the minute: London, 2027 */
    shows("Europe/London", utc(2027, 3, 28, 0, 59), "12:59");
    shows("Europe/London", utc(2027, 3, 28, 1, 0), "2:00");
    shows("Europe/London", utc(2027, 10, 31, 0, 59), "1:59");
    shows("Europe/London", utc(2027, 10, 31, 1, 0), "1:00");
    shows("America/New_York", utc(2027, 3, 14, 7, 0), "3:00");
    shows("America/New_York", utc(2027, 11, 7, 5, 59), "1:59");
    shows("America/New_York", utc(2027, 11, 7, 6, 0), "1:00");
    /* south of the equator summer runs over the new year */
    shows("Australia/Sydney", utc(2027, 1, 1, 0, 0), "11:00");
    shows("Australia/Sydney", utc(2027, 7, 1, 0, 0), "10:00");
    /* half an hour of summer time, and Ireland's "winter time" */
    shows("Australia/Lord_Howe", utc(2027, 1, 1, 0, 0), "11:00");
    shows("Australia/Lord_Howe", utc(2027, 7, 1, 0, 0), "10:30");
    shows("Europe/Dublin", utc(2027, 1, 1, 12, 0), "12:00");
    shows("Europe/Dublin", utc(2027, 7, 1, 12, 0), "1:00");

    /* changes the zone file still lists, which its closing rule does not know yet */
    shows("America/Havana", utc(2026, 12, 24, 12, 0), "8:00");
    shows("America/Havana", utc(2027, 7, 1, 12, 0), "8:00");
    shows("America/Havana", utc(2027, 12, 24, 12, 0), "7:00");
    shows("Asia/Gaza", utc(2036, 10, 20, 12, 0), "2:00");
    shows("Asia/Gaza", utc(2037, 10, 10, 12, 0), "2:00");

    clock_rule_t r;
    CHECK(!clock_find_zone("Mars/Olympus", &r) && !clock_find_zone("", &r) && !clock_find_zone(NULL, &r), "found nothing");
    CHECK(clock_find_zone("Africa/Abidjan", &r) && clock_find_zone("Etc/UTC", &r), "the ends of the table");
    r = clock_rule_for("Mars/Olympus", -210);
    CHECK(clock_offset_min(&r, utc(2027, 7, 1, 0, 0)) == -210, "unknown zone: the phone's offset");
    r = clock_rule_for("", 100000);
    CHECK(clock_offset_min(&r, 0) == 0, "a silly offset");
}

/* ---------------------------------------------------------------- the screens */

static uint16_t fb[SCREEN_PX * SCREEN_PX], bg[SCREEN_PX * SCREEN_PX];
static render_t ren;

static void frame(world_t *w)
{
    world_step(w, .016f);
    render_frame(&ren, w);
    CHECK(ren.nops[ren.cur] < MAX_OPS * 2 / 3, "drawing list %d of %d", ren.nops[ren.cur], MAX_OPS);
}

static int ops_of(int type)
{
    int n = 0;
    for (int i = 0; i < ren.nops[ren.cur]; i++) n += ren.ops[ren.cur][i].type == type;
    return n;
}

static void run_frames(world_t *w, float seconds)
{
    for (float t = 0; t < seconds; t += .016f) {
        w->clock += .016;
        world_step(w, .016f);
    }
    render_frame(&ren, w);
}

static void tap(world_t *w, float x, float y)
{
    world_touch_down(w, x, y, w->now);
    run_frames(w, .05f);
    world_touch_up(w, w->now);
}

static world_t fresh(void)
{
    world_t w;
    world_init(&w, 0, 3);
    render_init(&ren, fb, bg);
    frame(&w);
    return w;
}

static netview_t setting_up(int stage)
{
    netview_t v = { .stage = (uint8_t)stage };
    strcpy(v.name, "Brick-7F3K");
    strcpy(v.pass, "k7mx2qd9");
    return v;
}

/* the code on the glass is the code, square for square, with its white border */
static void check_code(void)
{
    static uint8_t code[NET_QR_BYTES], scratch[NET_QR_BYTES];
    CHECK(qrcodegen_encodeText("WIFI:T:WPA;S:Brick-7F3K;P:k7mx2qd9;;", scratch, code, qrcodegen_Ecc_MEDIUM, 1, 6,
                               qrcodegen_Mask_AUTO, true), "no code");
    const int side = qrcodegen_getSize(code), px = 6, box = (side + 8) * px, left = SCREEN_C - box / 2, top = 103;
    CHECK(side >= 21 && box <= 240, "code %d squares", side);
    int wrong = 0;
    for (int my = -4; my < side + 4; my++)
        for (int mx = -4; mx < side + 4; mx++) {
            const bool dark = mx >= 0 && my >= 0 && mx < side && my < side && qrcodegen_getModule(code, mx, my);
            const int x = left + (mx + 4) * px + px / 2, y = top + (my + 4) * px + px / 2;
            const bool corner = (mx < -2 || mx >= side + 2) && (my < -2 || my >= side + 2);
            if (!corner && fb[y * SCREEN_PX + x] != (dark ? 0 : 0xFFFF)) wrong++;
        }
    CHECK(!wrong, "%d squares of the code are wrong", wrong);
}

/* a code the board made off the drawing is shown pixel for pixel as the screen's own would be */
static void check_code_from_board(const netview_t *v)
{
    static uint8_t made[NET_QR_BYTES], scratch[NET_QR_BYTES];
    static uint16_t own[SCREEN_PX * SCREEN_PX];
    CHECK(net_code_make(v->name, v->pass, made, scratch), "the board's code was not made");
    for (int board = 0; board < 2; board++) {
        netview_t with = *v;
        with.qr = board ? made : NULL;
        world_t w = fresh();
        world_set_net(&w, &with);
        world_go(&w, VIEW_SETUP, SCREEN_C, 20);
        run_frames(&w, 1);
        if (!board) memcpy(own, fb, sizeof own);
    }
    check_code();
    CHECK(!memcmp(own, fb, sizeof own), "the board's code shows differently");
    CHECK(!net_code_make("", "", made, scratch), "a code with no name");
}

/* only the changed parts are drawn and sent: what that leaves must be what a full drawing gives */
static void whole(world_t *w, const char *what, int at)
{
    static uint16_t fb2[SCREEN_PX * SCREEN_PX], bg2[SCREEN_PX * SCREEN_PX], was[SCREEN_PX * SCREEN_PX];
    static render_t full;
    memcpy(was, fb, sizeof was);
    render_frame(&ren, w);
    render_init(&full, fb2, bg2);
    render_frame(&full, w);
    int stale = 0, unsent = 0;
    for (int y = 0; y < SCREEN_PX; y++)
        for (int x = 0; x < SCREEN_PX; x++) {
            const int i = y * SCREEN_PX + x, dx = x - SCREEN_C, dy = y - SCREEN_C;
            if (dx * dx + dy * dy > SCREEN_C * SCREEN_C) continue;      /* off the round glass */
            stale += fb[i] != fb2[i];
            if (fb[i] == was[i]) continue;
            bool sent = false;
            for (int j = 0; j < ren.nrects && !sent; j++)
                sent = x >= ren.rects[j].x0 && x <= ren.rects[j].x1 && y >= ren.rects[j].y0 && y <= ren.rects[j].y1;
            unsent += !sent;
        }
    CHECK(!stale && !unsent, "%s %d: %d pixels stale, %d not sent", what, at, stale, unsent);
    CHECK(!ren.dropped, "%s %d: the drawing list filled up", what, at);
}

static void test_redraw(void)
{
    world_t w = fresh();
    netview_t v = { .time_known = true, .time = "10:45" };
    world_set_net(&w, &v);
    world_step(&w, .016f);
    whole(&w, "time", 0);
    strcpy(v.time, "10:46");
    world_set_net(&w, &v);
    world_step(&w, .016f);
    whole(&w, "time", 1);
    v.missing = true;
    world_set_net(&w, &v);
    world_step(&w, .016f);
    whole(&w, "sign", 1);
    v = (netview_t){ 0 };
    world_set_net(&w, &v);
    world_step(&w, .016f);
    whole(&w, "sign", 0);

    world_go(&w, VIEW_CONTROLS, SCREEN_C, 20);
    for (int i = 0; i < 40; i++) {
        world_step(&w, .016f);
        whole(&w, "controls opening", i);
    }
    tap(&w, SCREEN_C, CONTROLS_WIFI_Y);
    for (int stage = SETUP_STARTING; stage <= SETUP_FAILED; stage++)
        for (int phone = 1; phone >= 0; phone--) {
            v = setting_up(stage);
            v.fail = FAIL_NOT_FOUND;
            v.phone = phone;
            world_set_net(&w, &v);
            for (int i = 0; i < 4; i++) {
                world_step(&w, .016f);
                whole(&w, "setup stage", stage);
            }
        }
    v = setting_up(SETUP_SHOW);
    world_set_net(&w, &v);
    world_step(&w, .016f);
    whole(&w, "code", 0);
    strcpy(v.pass, "zzzz2222");      /* a new password is a new code in the same place */
    world_set_net(&w, &v);
    world_step(&w, .016f);
    whole(&w, "code", 1);
    v = (netview_t){ 0 };
    world_set_net(&w, &v);
    for (int i = 0; i < 40; i++) {
        world_step(&w, .016f);
        whole(&w, "closing", i);
    }
}

static void test_screens(void)
{
    /* the time shows only once it is known, and the sign only when the network is missing */
    world_t w = fresh();
    frame(&w);
    CHECK(ops_of(OP_NETGLYPH) == 0, "a time shown before it is known");
    netview_t v = { .time_known = true, .time = "10:45" };
    world_set_net(&w, &v);
    frame(&w);
    CHECK(ops_of(OP_NETGLYPH) == 10, "no time: %d signs", ops_of(OP_NETGLYPH));    /* each with its shadow */
    const int rects = ops_of(OP_RECT);
    v.missing = true;
    world_set_net(&w, &v);
    frame(&w);
    CHECK(ops_of(OP_RECT) == rects + 9, "no signal sign");

    /* the pill says what is so */
    bool lit;
    netview_t p = { 0 };
    CHECK(!strcmp(netview_pill(&p, &lit), "Wi-Fi off") && !lit, "off");
    p.saved = true, p.link = LINK_CONNECTING;
    CHECK(!strcmp(netview_pill(&p, &lit), "Connecting") && !lit, "connecting");
    p.link = LINK_NO_INTERNET;
    CHECK(!strcmp(netview_pill(&p, &lit), "No internet") && !lit, "no internet");
    p.link = LINK_ON;
    CHECK(!strcmp(netview_pill(&p, &lit), "Wi-Fi on") && lit, "on");

    /* setup starts only when asked */
    w = fresh();
    run_frames(&w, 2);
    CHECK(!world_take_net_request(&w), "asked for Wi-Fi by itself");
    world_go(&w, VIEW_CONTROLS, SCREEN_C, 20);
    run_frames(&w, .5f);
    tap(&w, SCREEN_C, CONTROLS_QUIET_Y);
    CHECK(w.view == VIEW_CONTROLS && w.app.ctl.quiet && !world_take_net_request(&w), "Quiet moved and broke");
    tap(&w, SCREEN_C, CONTROLS_WIFI_Y);
    CHECK(w.view == VIEW_SETUP && world_take_net_request(&w) == NETREQ_SETUP, "the pill did not start setup");
    CHECK(world_busy(&w), "the screen would dim under the code");
    world_shake(&w);
    CHECK(w.view == VIEW_SETUP, "a shake closed setup");

    v = setting_up(SETUP_SHOW);
    world_set_net(&w, &v);
    run_frames(&w, .6f);
    CHECK(ops_of(OP_QR) == 1, "no code on the screen");
    check_code();
    {
        const world_t kept = w;
        check_code_from_board(&v);
        w = kept;                   /* the renderer starts afresh with it below */
        render_init(&ren, fb, bg);
        frame(&w);
    }
    for (int stage = SETUP_STARTING; stage <= SETUP_FAILED; stage++)
        for (int fail = 0; fail <= FAIL_OTHER; fail++)
            for (int flags = 0; flags < 8; flags++) {
                v = setting_up(stage);
                v.fail = (uint8_t)fail;
                v.phone = flags & 1;
                v.show_address = flags & 2;
                v.show_manual = flags & 4;
                world_set_net(&w, &v);
                frame(&w);
                frame(&w);
                CHECK(w.view == VIEW_SETUP, "left at stage %d", stage);
                const bool code = stage == SETUP_SHOW || (stage == SETUP_FAILED && !v.phone);
                CHECK(ops_of(OP_QR) == code, "stage %d: code %d", stage, ops_of(OP_QR));
            }
    /* it closes itself on the board: the screen goes home */
    v = (netview_t){ 0 };
    world_set_net(&w, &v);
    run_frames(&w, .1f);
    CHECK(w.view == VIEW_HOME && (world_take_net_request(&w) & NETREQ_CLOSE), "did not go home");

    /* worked: a hop and hearts */
    w = fresh();
    world_go(&w, VIEW_CONTROLS, SCREEN_C, 20);
    run_frames(&w, .5f);
    tap(&w, SCREEN_C, CONTROLS_WIFI_Y);
    v = setting_up(SETUP_DONE);
    world_set_net(&w, &v);
    run_frames(&w, .2f);
    CHECK(w.nbits > 0, "no hearts");

    /* BOOT, a swipe up and falling asleep all close it */
    for (int how = 0; how < 3; how++) {
        w = fresh();
        world_go(&w, VIEW_CONTROLS, SCREEN_C, 20);
        run_frames(&w, .5f);
        tap(&w, SCREEN_C, CONTROLS_WIFI_Y);
        world_take_net_request(&w);
        v = setting_up(SETUP_SHOW);
        world_set_net(&w, &v);
        run_frames(&w, .2f);
        if (how == 0) {
            world_button(&w, false, 1);
            world_button(&w, true, 1.1);
            world_button(&w, false, 1.2);
        } else if (how == 1) {
            world_touch_down(&w, 233, 400, w.now);
            world_touch_move(&w, 233, 250, w.now + .1);
            world_touch_up(&w, w.now + .12);
        } else {
            world_doze(&w);
        }
        CHECK(w.view == VIEW_HOME && world_take_net_request(&w) == NETREQ_CLOSE, "way %d did not close it", how);
    }

    /* no answer from the board at all: home again, not stuck */
    w = fresh();
    world_go(&w, VIEW_CONTROLS, SCREEN_C, 20);
    run_frames(&w, .5f);
    tap(&w, SCREEN_C, CONTROLS_WIFI_Y);
    run_frames(&w, 9);
    CHECK(w.view == VIEW_SETUP, "gave up early");
    run_frames(&w, 2);
    CHECK(w.view == VIEW_HOME, "stuck waiting for the board");

    /* forgetting: only with a network remembered, only after 2 seconds, only on Yes */
    for (int saved = 0; saved < 2; saved++) {
        w = fresh();
        v = (netview_t){ .saved = saved, .link = saved ? LINK_ON : LINK_OFF };
        world_set_net(&w, &v);
        world_go(&w, VIEW_CONTROLS, SCREEN_C, 20);
        run_frames(&w, .5f);
        world_touch_down(&w, SCREEN_C, CONTROLS_WIFI_Y, w.now);
        run_frames(&w, 1.8f);
        CHECK(w.view == VIEW_CONTROLS, "asked before 2 s");
        run_frames(&w, .4f);
        CHECK(w.view == (saved ? VIEW_SETUP : VIEW_CONTROLS), "hold, saved %d: view %d", saved, w.view);
        world_touch_up(&w, w.now);
        if (!saved) continue;
        CHECK(!world_take_net_request(&w) && ops_of(OP_QR) == 0, "the hold did something without asking");
        CHECK(!world_busy(&w), "the question stays up for ever");
        tap(&w, SCREEN_C - 78, 374);
        CHECK(w.view == VIEW_CONTROLS && !world_take_net_request(&w), "No forgot it");
        world_touch_down(&w, SCREEN_C, CONTROLS_WIFI_Y, w.now);
        run_frames(&w, 2.2f);
        world_touch_up(&w, w.now);
        run_frames(&w, .5f);
        tap(&w, SCREEN_C + 78, 374);
        CHECK(w.view == VIEW_CONTROLS && world_take_net_request(&w) == NETREQ_FORGET, "Yes did not forget");
    }
}

int main(void)
{
    test_name_and_password();
    test_it_works();
    test_it_fails();
    test_waiting();
    test_remembered();
    test_pauses();
    test_nothing_secret_in_the_log();
    test_form();
    test_weather();
    test_networks();
    test_names_and_routes();
    test_clock();
    test_screens();
    test_redraw();
    printf("network and clock: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
