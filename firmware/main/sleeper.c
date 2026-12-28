#include "sleeper.h"

#include <stdatomic.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "bsp/esp-bsp.h"

#include "audio.h"
#include "touch.h"

static const char *TAG = "sleep";

static esp_pm_lock_handle_t s_awake;        /* held: no sleep */
static SemaphoreHandle_t s_mutex;
static nap_t s_nap;
static bool s_lit = true;
static bool s_touch_wakes;
static atomic_bool s_sleepy;
static atomic_uint s_slept_us_low;          /* added up in the sleep path, taken by the main task */

/* The pins that must stay as they are while the chip sleeps: the amplifier held off, the screen
   and touch chips' reset and select lines, the control wires, the two buttons, the touch chip's
   call. The USB pins are not touched: the framework looks after them. */
static const gpio_num_t s_keep[] = {
    BSP_POWER_AMP_IO, BSP_LCD_RST, BSP_LCD_CS, BSP_LCD_TOUCH_RST, BSP_LCD_TOUCH_INT,
    BSP_I2C_SCL, BSP_I2C_SDA, GPIO_NUM_0, GPIO_NUM_3,
};

/* Runs in the sleep path, with interrupts off: a few words only. */
static esp_err_t IRAM_ATTR woke(int64_t slept_us, void *arg)
{
    if (slept_us > 0) atomic_fetch_add(&s_slept_us_low, (unsigned)slept_us);
    touch_woke(slept_us > 0 && esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO);
    return ESP_OK;
}

void sleeper_start(void)
{
    s_mutex = xSemaphoreCreateMutex();
    esp_err_t err = esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "brick", &s_awake);
    if (err == ESP_OK) err = esp_pm_lock_acquire(s_awake);
    for (unsigned i = 0; err == ESP_OK && i < sizeof s_keep / sizeof *s_keep; i++) err = gpio_sleep_sel_dis(s_keep[i]);
    esp_pm_sleep_cbs_register_config_t cbs = { .exit_cb = woke };
    if (err == ESP_OK) err = esp_pm_light_sleep_register_cbs(&cbs);
    if (err == ESP_OK) err = esp_sleep_enable_gpio_wakeup();
    /* 80 MHz keeps every peripheral's clock as it is; a task or an interrupt runs at 240 as before */
    const esp_pm_config_t pm = { .max_freq_mhz = 240, .min_freq_mhz = 80, .light_sleep_enable = true };
    if (err == ESP_OK && s_mutex) err = esp_pm_configure(&pm);
    if (err != ESP_OK || !s_mutex) {
        ESP_LOGE(TAG, "Sleep could not be set up (%s): it stays awake", esp_err_to_name(err));
        s_awake = NULL;
    }
}

/* With the mutex held */
static void stay_awake(void)
{
    if (!atomic_load(&s_sleepy)) return;
    esp_pm_lock_acquire(s_awake);
    atomic_store(&s_sleepy, false);
    if (s_touch_wakes) touch_nap(false);
    s_touch_wakes = false;
    audio_rest(false);
}

void sleeper_lit(void)
{
    if (!s_awake) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_lit = true;
    stay_awake();
    xSemaphoreGive(s_mutex);
}

void sleeper_dark(void)
{
    if (!s_awake) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_lit = false;
    xSemaphoreGive(s_mutex);
}

void sleeper_power(bool ok, bool cable)
{
    if (!s_awake) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    nap_power(&s_nap, ok, cable);
    if (!ok || cable) stay_awake();
    xSemaphoreGive(s_mutex);
}

void sleeper_look(nap_in_t in, bool off)
{
    if (!s_awake) return;
    in.up_ms = (uint32_t)(esp_timer_get_time() / 1000 > UINT32_MAX ? UINT32_MAX : esp_timer_get_time() / 1000);
    in.usb_host = usb_serial_jtag_is_connected();
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    in.dark = !s_lit;       /* as the screen task last said, not as it looked a moment ago */
    if (!nap_may(&s_nap, &in)) {
        stay_awake();
    } else {
        const bool touch = !off;
        if (!atomic_load(&s_sleepy)) {
            audio_rest(true);       /* the sound hardware lets go by itself, and only then does sleep begin */
            if (touch) touch_nap(true);
            s_touch_wakes = touch;
            atomic_store(&s_sleepy, true);
            esp_pm_lock_release(s_awake);
        } else if (touch != s_touch_wakes) {
            touch_nap(touch);
            s_touch_wakes = touch;
        }
    }
    xSemaphoreGive(s_mutex);
}

bool sleeper_sleepy(void) { return atomic_load(&s_sleepy); }

uint32_t sleeper_take_slept(void)
{
    static uint32_t left_us;
    const uint32_t us = atomic_exchange(&s_slept_us_low, 0) + left_us;
    left_us = us % 1000;
    return us / 1000;
}
