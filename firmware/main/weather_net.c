/*
 * The log gets words and numbers only. The connection's certificate is always checked, redirects
 * are not followed, and only an https address is taken.
 */
#include "weather_net.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "memwatch.h"
#include "weather.h"

#define WAIT_MS 10000               /* for the whole of one request */
#define TASK_STACK 12288            /* in the slow memory: this task never writes flash */
#define TASK_PRIORITY 2             /* below the screen and Wi-Fi */
#define TAG_MAX 72

static TaskHandle_t s_task;
static SemaphoreHandle_t s_lock;    /* guards the sheet in use */
static char *s_sheet, *s_in;        /* slow memory, WEATHER_SHEET_MAX each */
static size_t s_len;
static char *s_tag, *s_new_tag;     /* slow memory, TAG_MAX each: the sheet's ETag, the fetch task's */
static size_t s_in_len;
static bool s_in_bad;
static atomic_bool s_busy;

static void say(const char *words, int number)
{
    ESP_LOGI("weather", "%s %d", words, number);
}

static unsigned internal_free(void)
{
    return (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
}

static esp_err_t on_http(esp_http_client_event_t *e)
{
    if (e->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(e->header_key, "ETag")) {
        /* a tag too long to keep is not kept: half of one would be worse than none */
        if (strlen(e->header_value) < TAG_MAX) strcpy(s_new_tag, e->header_value);
    } else if (e->event_id == HTTP_EVENT_ON_DATA) {
        if ((size_t)e->data_len > WEATHER_SHEET_MAX - s_in_len) s_in_bad = true;
        if (!s_in_bad) {
            memcpy(s_in + s_in_len, e->data, (size_t)e->data_len);
            s_in_len += (size_t)e->data_len;
        }
    }
    return ESP_OK;
}

static void fetch(void)
{
    const esp_http_client_config_t cfg = {
        .url = CONFIG_BRICK_WEATHER_URL,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = WAIT_MS,
        .disable_auto_redirect = true,
        .user_agent = "Brick",
        .event_handler = on_http,
        .is_async = true,           /* so that the limit is on the whole request, not on each read */
    };
    /* for the log: how much internal memory the read takes, and whether all of it comes back */
    const unsigned before = internal_free();
    const bool watched = memwatch_start();
    const int64_t began = esp_timer_get_time();
    esp_http_client_handle_t http = esp_http_client_init(&cfg);
    if (!http) {
        if (watched) memwatch_stop();
        say("no memory to ask, internal free", (int)before);
        return;
    }
#if !BRICK_MEASURE      /* the timing build takes the whole sheet every time, to be measured */
    if (s_len && s_tag[0]) esp_http_client_set_header(http, "If-None-Match", s_tag);
#endif
    s_in_len = 0;
    s_in_bad = false;
    s_new_tag[0] = 0;
    const int64_t until = esp_timer_get_time() + WAIT_MS * 1000LL;
    esp_err_t err;
    while ((err = esp_http_client_perform(http)) == ESP_ERR_HTTP_EAGAIN && !s_in_bad) {
        if (esp_timer_get_time() > until) break;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    /* read even when the body was cut off: a "not found" page is longer than a sheet may be */
    const int status = esp_http_client_get_status_code(http);
    const bool whole = err == ESP_OK && esp_http_client_is_complete_data_received(http);
    esp_http_client_cleanup(http);
    ESP_LOGI("weather", "memory: internal free %u before, %u after, lowest %s %u, largest free piece %u, "
             "task stack to spare %u, took %u ms",
             before, internal_free(), watched ? "while reading" : "since start",
             (unsigned)(watched ? memwatch_window() : memwatch_lowest()),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)uxTaskGetStackHighWaterMark(NULL), (unsigned)((esp_timer_get_time() - began) / 1000));
    if (watched) memwatch_stop();
    if (whole && status == 200 && !s_in_bad && weather_made(s_in, s_in_len)) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        memcpy(s_sheet, s_in, s_in_len);
        s_len = s_in_len;
        xSemaphoreGive(s_lock);
        strcpy(s_tag, s_new_tag);
        say("new sheet, bytes", (int)s_in_len);
    } else if (err == ESP_OK && status == 304) {
        say("same sheet, status", status);
    } else {
        say("no sheet, status", status);
    }
}

static void fetch_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        fetch();
        atomic_store(&s_busy, false);
    }
}

static bool ready(void)
{
    if (s_task) return true;
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_sheet) s_sheet = heap_caps_malloc(WEATHER_SHEET_MAX, MALLOC_CAP_SPIRAM);
    if (!s_in) s_in = heap_caps_malloc(WEATHER_SHEET_MAX, MALLOC_CAP_SPIRAM);
    if (!s_tag) s_tag = heap_caps_calloc(2, TAG_MAX, MALLOC_CAP_SPIRAM);
    if (!s_lock || !s_sheet || !s_in || !s_tag) return false;
    s_new_tag = s_tag + TAG_MAX;
    if (xTaskCreatePinnedToCoreWithCaps(fetch_task, "weather", TASK_STACK, NULL, TASK_PRIORITY, &s_task, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
        s_task = NULL;
    return s_task != NULL;
}

void weather_net_tick(bool may)
{
    static int64_t next;            /* ms; the first request is made as soon as it may be */
    if (strncmp(CONFIG_BRICK_WEATHER_URL, "https://", 8) || !may || atomic_load(&s_busy)) return;
    const int64_t now = esp_timer_get_time() / 1000;
    if (now < next) return;
    if (!ready()) return;
#if BRICK_MEASURE
    next = now + 2 * 60 * 1000;     /* often enough to be caught with a song on */
#else
    next = now + weather_wait_ms(esp_random());
#endif
    atomic_store(&s_busy, true);
    xTaskNotifyGive(s_task);
}

bool weather_net_read(int city, int64_t utc, weather_t *sky, int8_t *temp, int64_t *made)
{
    if (!s_task) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool got = weather_read(s_sheet, s_len, city, utc, sky, temp);
    if (got) *made = weather_made(s_sheet, s_len);
    xSemaphoreGive(s_lock);
    return got;
}
