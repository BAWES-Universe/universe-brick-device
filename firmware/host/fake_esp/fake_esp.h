/* Just enough of the board's libraries to run main/weather_net.c on a PC (test_weather.c). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define CONFIG_BRICK_WEATHER_URL "https://weather.invalid/weather.txt"

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL (-1)
#define ESP_ERR_HTTP_EAGAIN 0x7007

#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_INTERNAL 2
#define MALLOC_CAP_8BIT 4
#define heap_caps_malloc(n, c) malloc(n)
#define heap_caps_calloc(n, m, c) calloc(n, m)
#define heap_caps_get_free_size(c) ((size_t)100000)
#define heap_caps_get_largest_free_block(c) ((size_t)50000)

extern char fake_log[4096];
#define ESP_LOGI(tag, ...) do { size_t n_ = strlen(fake_log); \
    snprintf(fake_log + n_, sizeof fake_log - n_, __VA_ARGS__); \
    n_ = strlen(fake_log); snprintf(fake_log + n_, sizeof fake_log - n_, "\n"); (void)(tag); } while (0)

extern int64_t fake_us;
extern uint32_t fake_random;
#define esp_timer_get_time() (fake_us)
#define esp_random() (fake_random)

typedef void *TaskHandle_t;
typedef void *SemaphoreHandle_t;
#define portMAX_DELAY 0
#define pdTRUE 1
#define pdPASS 1
#define pdMS_TO_TICKS(ms) (ms)
#define vTaskDelay(ms) (fake_us += (ms) * 1000LL)
#define xSemaphoreCreateMutex() ((void *)1)
#define xSemaphoreTake(s, t) ((void)(s))
#define xSemaphoreGive(s) ((void)(s))
#define xTaskCreatePinnedToCoreWithCaps(f, n, s, a, p, h, c, m) ((void)(f), *(h) = (void *)1, pdPASS)
#define ulTaskNotifyTake(a, b) ((void)0)
void fake_notify(void);
#define xTaskNotifyGive(t) fake_notify()
#define uxTaskGetStackHighWaterMark(t) 4000

esp_err_t esp_crt_bundle_attach(void *conf);

typedef enum { HTTP_EVENT_ON_HEADER, HTTP_EVENT_ON_DATA } esp_http_client_event_id_t;
typedef struct {
    esp_http_client_event_id_t event_id;
    const char *header_key, *header_value;
    const void *data;
    int data_len;
} esp_http_client_event_t;
typedef struct {
    const char *url, *user_agent;
    esp_err_t (*crt_bundle_attach)(void *);
    esp_err_t (*event_handler)(esp_http_client_event_t *);
    int timeout_ms;
    bool disable_auto_redirect, is_async, skip_cert_common_name_check;
} esp_http_client_config_t;
typedef void *esp_http_client_handle_t;
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg);
esp_err_t esp_http_client_set_header(esp_http_client_handle_t h, const char *key, const char *value);
esp_err_t esp_http_client_perform(esp_http_client_handle_t h);
int esp_http_client_get_status_code(esp_http_client_handle_t h);
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t h);
void esp_http_client_cleanup(esp_http_client_handle_t h);
