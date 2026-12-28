/*
 * main/weather_net.c against a pretend web: what it takes, what it leaves, and how often it asks.
 * The sheet itself is read by core/weather.c (test_net.c).
 */
#include <assert.h>

#include "../main/weather_net.c"

char fake_log[4096];
int64_t fake_us = 5000000;
uint32_t fake_random;

static struct {
    int status;
    esp_err_t err;
    const char *body;
    size_t len;
    bool cut, silent;       /* cut: less arrived than was said; silent: never answers */
} web;
static esp_http_client_config_t asked_with;
static int requests, open_clients, watches, stops;
static bool sent_tag;

bool memwatch_start(void) { watches++; return true; }
void memwatch_stop(void) { stops++; }
size_t memwatch_window(void) { return 60000; }
size_t memwatch_lowest(void) { return 59000; }
esp_err_t esp_crt_bundle_attach(void *conf) { (void)conf; return ESP_OK; }
void fake_notify(void) { fetch(); atomic_store(&s_busy, false); }

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg)
{
    asked_with = *cfg;
    requests++, open_clients++, sent_tag = false;
    return &web;
}
esp_err_t esp_http_client_set_header(esp_http_client_handle_t h, const char *key, const char *value)
{
    (void)h, (void)value;
    if (!strcmp(key, "If-None-Match")) sent_tag = true;
    return ESP_OK;
}
esp_err_t esp_http_client_perform(esp_http_client_handle_t h)
{
    (void)h;
    if (web.silent) return ESP_ERR_HTTP_EAGAIN;
    esp_http_client_event_t e = { .event_id = HTTP_EVENT_ON_HEADER, .header_key = "ETag", .header_value = "\"a\"" };
    asked_with.event_handler(&e);
    for (size_t at = 0; at < web.len; at += 1000) {
        e = (esp_http_client_event_t){ .event_id = HTTP_EVENT_ON_DATA, .data = web.body + at,
                                       .data_len = (int)(web.len - at < 1000 ? web.len - at : 1000) };
        asked_with.event_handler(&e);
    }
    return web.err;
}
int esp_http_client_get_status_code(esp_http_client_handle_t h) { (void)h; return web.silent ? -1 : web.status; }
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t h) { (void)h; return !web.cut; }
void esp_http_client_cleanup(esp_http_client_handle_t h) { (void)h; open_clients--; }

static int failed;
#define CHECK(c) do { if (!(c)) { failed++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

#define MADE 1798200000
#define HOUR_US (3600 * 1000000LL)

static void answer(int status, const char *body)
{
    web = (typeof(web)){ .status = status, .err = ESP_OK, .body = body, .len = strlen(body) };
}

/* the next request that is allowed: seventy minutes on */
static void next(void)
{
    fake_us += HOUR_US * 7 / 6;
    weather_net_tick(true);
}

/* what city 30 has now */
static int degrees(void)
{
    weather_t sky;
    int8_t temp;
    int64_t made = 0;
    if (!weather_net_read(30, MADE + 60, &sky, &temp, &made)) return -100;
    CHECK(made == MADE);
    return temp;
}

int main(void)
{
    static const char GOOD[] = "brick-weather 1 1798200000\n30 24 clear\n";
    static const char NEWER[] = "brick-weather 1 1798200000\n30 19 rain\n";

    weather_net_tick(false);
    CHECK(requests == 0 && degrees() == -100);                 /* no Wi-Fi, no clock or screen off */

    answer(404, "<html>no such page</html>");                  /* no file */
    weather_net_tick(true);
    CHECK(requests == 1 && degrees() == -100);
    CHECK(asked_with.crt_bundle_attach == esp_crt_bundle_attach && !asked_with.skip_cert_common_name_check);
    CHECK(asked_with.disable_auto_redirect && !strncmp(asked_with.url, "https://", 8));

    answer(200, GOOD);
    fake_us += HOUR_US - 2000;
    weather_net_tick(true);
    CHECK(requests == 1);                                       /* not within the hour */
    fake_us += 2000;
    weather_net_tick(true);
    CHECK(requests == 2 && degrees() == 24 && !sent_tag);

    /* from here on there is a sheet, and nothing bad may touch it */
    answer(200, NEWER), web.cut = true;                        /* cut off, though no error was said */
    next();
    CHECK(requests == 3 && degrees() == 24 && sent_tag);
    answer(200, NEWER), web.err = ESP_FAIL;                    /* cut off with an error */
    next();
    CHECK(degrees() == 24);

    static char big[WEATHER_SHEET_MAX + 100];                  /* oversized */
    memset(big, '\n', sizeof big - 1);
    memcpy(big, NEWER, sizeof NEWER - 1);
    answer(200, big);
    next();
    CHECK(degrees() == 24);

    answer(200, "<html>a sign-in page</html>");
    next();
    CHECK(degrees() == 24);
    answer(302, "");
    next();
    CHECK(degrees() == 24);
    answer(304, "");
    next();
    CHECK(degrees() == 24);

    const int64_t before = fake_us;                            /* never answers */
    web.silent = true;
    fake_us += HOUR_US * 7 / 6;
    weather_net_tick(true);
    CHECK(degrees() == 24 && fake_us - before - HOUR_US * 7 / 6 < 11 * 1000000LL);
    CHECK(requests == 9);

    answer(200, "brick-weather 1 1798100000\n30 5 snow\n");     /* an old file: no weather */
    next();
    CHECK(degrees() == -100);
    answer(200, NEWER);
    next();
    CHECK(degrees() == 19);

    fake_random = WEATHER_SPREAD_MS - 1;                       /* chance puts the next one later */
    next();
    const int so_far = requests;
    fake_us += HOUR_US * 7 / 6 - 2000;
    weather_net_tick(true);
    CHECK(requests == so_far);
    fake_us += 2000;
    weather_net_tick(true);
    CHECK(requests == so_far + 1);

    CHECK(open_clients == 0 && watches == requests && stops == requests);
    CHECK(strstr(fake_log, "memory: internal free 100000 before, 100000 after, lowest while reading 60000"));
    CHECK(!strstr(fake_log, "weather.invalid"));               /* no address in the log */
    printf("weather requests %d, %d failed\n", requests, failed);
    return failed != 0;
}
