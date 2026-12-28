#include <stdatomic.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_lv_adapter.h"

#include "touch.h"
#include "touch_latch.h"

#define TASK_STACK 4096
#define TASK_PRIORITY 5         /* above the song decoder (4), below the screen (6) on its own core */
#define GAP_MS 6                /* between two reads: the screen looks only once in 16 ms */
#define RETRY_MS 10             /* after a failed read */

static const char *TAG = "touch";

static esp_lcd_touch_handle_t s_chip;
static lv_indev_t *s_indev;
static TaskHandle_t s_task;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static touch_latch_t s_latch;
static atomic_bool s_several;
static atomic_bool s_napping;
static void (*s_on_news)(void);

static void IRAM_ATTR chip_calls(esp_lcd_touch_handle_t chip)
{
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_task, &woken);
    portYIELD_FROM_ISR(woken);
}

static void touch_task(void *arg)
{
    bool retry = false, following = false, was_down = false;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, retry ? pdMS_TO_TICKS(RETRY_MS) : portMAX_DELAY);
        esp_lcd_touch_point_data_t point[2] = {0};
        uint8_t n = 0;
        esp_err_t err = esp_lcd_touch_read_data(s_chip);
        if (err == ESP_OK) err = esp_lcd_touch_get_data(s_chip, point, &n, 2);
        if (err == ESP_OK && n > 1) atomic_store(&s_several, true);

        taskENTER_CRITICAL(&s_mux);
        if (err == ESP_OK) touch_latch_put(&s_latch, n > 0, point[0].x, point[0].y);
        else touch_latch_fail(&s_latch);
        retry = touch_latch_retry(&s_latch);
        /* a finger that came while napping, when the chip's call was off, is followed until it lifts */
        following = err == ESP_OK && n > 0 && (following || atomic_load(&s_napping));
        if (following) retry = true;
        const bool news = touch_latch_waiting(&s_latch);
        taskEXIT_CRITICAL(&s_mux);
        if (news) esp_lv_adapter_touch_notify_interrupt(s_indev);
        const bool down = err == ESP_OK ? n > 0 : was_down;
        /* the screen task looks seldom while the chip may sleep: a tap must not wait for it */
        if (down != was_down && atomic_load(&s_napping) && s_on_news) s_on_news();
        was_down = down;
        vTaskDelay(pdMS_TO_TICKS(GAP_MS));
    }
}

/* In the drawing task, when told there is news: a copy of what the chip said, and nothing more. */
static esp_err_t latest(esp_lcd_touch_handle_t chip, esp_lcd_touch_point_data_t *points, uint8_t *count,
                        uint8_t max_count, void *user_ctx)
{
    taskENTER_CRITICAL(&s_mux);
    const touch_state_t t = touch_latch_take(&s_latch);
    const bool more = touch_latch_waiting(&s_latch);
    taskEXIT_CRITICAL(&s_mux);
    if (more) esp_lv_adapter_touch_notify_interrupt(s_indev);     /* the rest at the next look */
    *count = t.down && max_count ? 1 : 0;
    if (*count) points[0] = (esp_lcd_touch_point_data_t){ .x = (uint16_t)t.x, .y = (uint16_t)t.y };
    return ESP_OK;
}

void touch_nap(bool on)
{
    if (!s_task || s_chip->config.int_gpio_num == GPIO_NUM_NC) return;
    const gpio_num_t pin = s_chip->config.int_gpio_num;
    if (on) {
        /* a sleeping chip wakes on a level only, and a level would call without end */
        gpio_intr_disable(pin);
        atomic_store(&s_napping, true);
        gpio_wakeup_enable(pin, GPIO_INTR_LOW_LEVEL);
    } else {
        gpio_wakeup_disable(pin);
        gpio_set_intr_type(pin, GPIO_INTR_NEGEDGE);
        atomic_store(&s_napping, false);
        gpio_intr_enable(pin);
    }
}

void IRAM_ATTR touch_woke(bool by_pin)
{
    BaseType_t woken = pdFALSE;
    /* or the call is still there: a sleep turned down for it, or one that came while awake */
    if (atomic_load(&s_napping) && (by_pin || gpio_get_level(s_chip->config.int_gpio_num) == 0))
        vTaskNotifyGiveFromISR(s_task, &woken);
}

lv_indev_t *touch_indev(void) { return s_indev; }

void touch_on_news(void (*call)(void)) { s_on_news = call; }

bool touch_several(void) { return atomic_exchange(&s_several, false); }

bool touch_start(lv_display_t *disp, esp_lcd_touch_handle_t chip)
{
    s_chip = chip;
    esp_lv_adapter_touch_config_t cfg = ESP_LV_ADAPTER_TOUCH_DEFAULT_CONFIG(disp, chip);
    cfg.callbacks.custom_touch_read = latest;
    /* the chip's interrupt is this file's, not the adapter's */
    esp_err_t err = esp_lv_adapter_touch_set_default_idf_interrupt_callback_registration_enabled(false);
    if (err == ESP_OK) s_indev = esp_lv_adapter_register_touch(&cfg);
    if (!s_indev) return false;
    if (xTaskCreatePinnedToCore(touch_task, "touch", TASK_STACK, NULL, TASK_PRIORITY, &s_task, 0) != pdPASS)
        return false;
    err = esp_lcd_touch_register_interrupt_callback(chip, chip_calls);
    if (err != ESP_OK) ESP_LOGE(TAG, "The touch chip cannot call: %s", esp_err_to_name(err));
    return err == ESP_OK;
}
