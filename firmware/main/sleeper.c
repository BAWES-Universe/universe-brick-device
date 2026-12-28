#include "sleeper.h"

#include <stdatomic.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "soc/soc_caps.h"
#include "sdkconfig.h"
#include "bsp/esp-bsp.h"

#include "audio.h"
#include "touch.h"

static const char *TAG = "sleep";

/* Light sleep is switched on only while the Brick may sleep. With it on, the framework holds about
   12 KB of internal memory to keep the processor's state through a sleep, and talking and the
   secure link need that memory while the Brick is in use. It takes two pieces (ESP-IDF 5.5.5,
   sleep_cpu.c): the processor's state, and the cache tags, each with a 16 byte link. */
#define CPU_PIECE (SOC_RTC_CNTL_CPU_PD_RETENTION_MEM_SIZE + 16)
#define TAG_PIECE (3072 + 16)
_Static_assert(CONFIG_ESP32S3_INSTRUCTION_CACHE_SIZE == 0x4000 && CONFIG_ESP32S3_DATA_CACHE_SIZE == 0x8000
               && CONFIG_ESP32S3_DATA_CACHE_LINE_SIZE == 64, "TAG_PIECE is worked out for these caches");
#define SLEEP_LEFT (32 * 1024)      /* internal memory that must stay free with both held */

static esp_pm_lock_handle_t s_awake;        /* held: no sleep */
static SemaphoreHandle_t s_mutex;
static nap_t s_nap;
static bool s_lit = true;
static bool s_touch_wakes;
static atomic_bool s_sleepy;
/* under s_mutex: the time sleep was allowed that has not been asked for, and when it was last added up */
static int64_t s_allowed_us, s_allowed_from;
static atomic_uint s_slept_us_low;          /* added up in the sleep path, taken by the main task */
static atomic_uint s_wakes;
static atomic_uint s_phase;                 /* when a beat fell, in ms */

/* high when pressed or low when pressed, as the board has them (main.c) */
static const struct { gpio_num_t pin; gpio_int_type_t down; } s_button[SLEEPER_BUTTONS] = {
    [SLEEPER_BOOT] = { GPIO_NUM_0, GPIO_INTR_LOW_LEVEL }, [SLEEPER_PWR] = { GPIO_NUM_3, GPIO_INTR_HIGH_LEVEL },
};
static atomic_bool s_pressed[SLEEPER_BUTTONS];      /* caught, not yet asked for */
static atomic_bool s_caught[SLEEPER_BUTTONS];       /* its call is off until it has been let go */
static bool s_armed;                                /* under s_mutex */
static void (*s_on_press)(void);
/* under s_mutex: sleep turned down for want of memory, for the log */
static bool s_told;                         /* in this spell of darkness */
static unsigned s_refused, s_free, s_piece;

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
    if (slept_us > 0) {
        atomic_fetch_add(&s_slept_us_low, (unsigned)slept_us);
        atomic_fetch_add(&s_wakes, 1);
    }
    touch_woke(slept_us > 0 && esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO);
    return ESP_OK;
}

/* 80 MHz keeps every peripheral's clock as it is; a task or an interrupt runs at 240 as before.
   Call with s_awake held: nothing may sleep while the memory is taken or given back. */
static bool light_sleep(bool on)
{
    const esp_pm_config_t pm = { .max_freq_mhz = 240, .min_freq_mhz = 80, .light_sleep_enable = on };
    return esp_pm_configure(&pm) == ESP_OK;
}

static void press_told(void *unused, uint32_t none)
{
    (void)unused, (void)none;
    if (s_on_press) s_on_press();
}

/* A level calls for as long as it lasts: its call is turned off at once. */
static void button_down(void *arg)
{
    const unsigned i = (unsigned)(uintptr_t)arg;
    gpio_intr_disable(s_button[i].pin);
    gpio_wakeup_disable(s_button[i].pin);       /* or a button held down would end every sleep */
    atomic_store(&s_caught[i], true);
    atomic_store(&s_pressed[i], true);
    BaseType_t woken = pdFALSE;
    xTimerPendFunctionCallFromISR(press_told, NULL, 0, &woken);
    portYIELD_FROM_ISR(woken);
}

/* With the mutex held */
static void button_arm(unsigned i)
{
    atomic_store(&s_caught[i], false);
    gpio_wakeup_enable(s_button[i].pin, s_button[i].down);
    gpio_intr_enable(s_button[i].pin);
}

/* With the mutex held */
static void buttons_nap(bool on)
{
    if (on == s_armed) return;
    s_armed = on;
    for (unsigned i = 0; i < SLEEPER_BUTTONS; i++) {
        if (on) {
            button_arm(i);
        } else {
            gpio_intr_disable(s_button[i].pin);
            gpio_wakeup_disable(s_button[i].pin);
            gpio_set_intr_type(s_button[i].pin, GPIO_INTR_DISABLE);
            atomic_store(&s_caught[i], false);      /* nothing left to arm: no lit frame need look */
        }
    }
}

bool sleeper_button(sleeper_button_t which, bool level_down)
{
    const bool pressed = atomic_exchange(&s_pressed[which], false);
    if (!level_down && atomic_load(&s_caught[which]) && s_mutex) {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        if (s_armed && atomic_load(&s_caught[which])) button_arm(which);
        xSemaphoreGive(s_mutex);
    }
    return level_down || pressed;
}

void sleeper_on_press(void (*call)(void)) { s_on_press = call; }

void sleeper_start(void)
{
    s_mutex = xSemaphoreCreateMutex();
    esp_err_t err = esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "brick", &s_awake);
    if (err == ESP_OK) err = esp_pm_lock_acquire(s_awake);
    for (unsigned i = 0; err == ESP_OK && i < sizeof s_keep / sizeof *s_keep; i++) err = gpio_sleep_sel_dis(s_keep[i]);
    esp_pm_sleep_cbs_register_config_t cbs = { .exit_cb = woke };
    if (err == ESP_OK) err = esp_pm_light_sleep_register_cbs(&cbs);
    if (err == ESP_OK) err = esp_sleep_enable_gpio_wakeup();
    /* the call's service is there already: the screen's sync line and the touch chip use it */
    for (unsigned i = 0; err == ESP_OK && i < SLEEPER_BUTTONS; i++) {
        err = gpio_set_intr_type(s_button[i].pin, GPIO_INTR_DISABLE);
        if (err == ESP_OK) err = gpio_isr_handler_add(s_button[i].pin, button_down, (void *)(uintptr_t)i);
    }
    if (err == ESP_OK && !light_sleep(false)) err = ESP_FAIL;
    /* each switch would add lines to the log: the framework's, under these names */
    esp_log_level_set("pm", ESP_LOG_WARN);
    esp_log_level_set(TAG, ESP_LOG_WARN);
    if (err != ESP_OK || !s_mutex) {
        ESP_LOGE(TAG, "Sleep could not be set up (%s): it stays awake", esp_err_to_name(err));
        s_awake = NULL;
    }
}

/* The framework says yes even when it could not take its memory, so both pieces are taken and
   given back first, the same way it takes them. */
static bool room_to_sleep(void)
{
    void *cpu = heap_caps_aligned_alloc(SOC_RTC_CNTL_CPU_PD_DMA_ADDR_ALIGN, CPU_PIECE, MALLOC_CAP_RETENTION);
    void *tags = heap_caps_aligned_alloc(SOC_RTC_CNTL_TAGMEM_PD_DMA_ADDR_ALIGN, TAG_PIECE, MALLOC_CAP_RETENTION);
    const bool room = cpu && tags && heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >= SLEEP_LEFT;
    heap_caps_free(tags);
    heap_caps_free(cpu);
    return room;
}

/* With the mutex held. Said once in each spell of darkness. */
static void turned_down(void)
{
    if (s_told) return;
    s_told = true;
    s_refused++;
    s_free = (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    s_piece = (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_RETENTION);
    ESP_LOGW(TAG, "No sleep: internal free %u, largest piece %u", s_free, s_piece);
}

/* With the mutex held */
static void stay_awake(void)
{
    if (!atomic_load(&s_sleepy)) return;
    esp_pm_lock_acquire(s_awake);
    light_sleep(false);
    atomic_store(&s_sleepy, false);
    s_allowed_us += esp_timer_get_time() - s_allowed_from;
    buttons_nap(false);
    if (s_touch_wakes) touch_nap(false);
    s_touch_wakes = false;
    audio_rest(false);
}

void sleeper_lit(void)
{
    if (!s_awake) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_lit = true;
    s_told = false;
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
            /* without room, or if it is refused, the Brick stays awake and tries at the next look */
            if (!room_to_sleep() || !light_sleep(true)) {
                turned_down();
                xSemaphoreGive(s_mutex);
                return;
            }
            audio_rest(true);       /* the sound hardware lets go by itself, and only then does sleep begin */
            if (touch) touch_nap(true);
            s_touch_wakes = touch;
            atomic_store(&s_sleepy, true);
            s_allowed_from = esp_timer_get_time();
            buttons_nap(true);
            esp_pm_lock_release(s_awake);
        } else if (touch != s_touch_wakes) {
            touch_nap(touch);
            s_touch_wakes = touch;
        }
    }
    xSemaphoreGive(s_mutex);
}

bool sleeper_sleepy(void) { return atomic_load(&s_sleepy); }

void sleeper_say(void)
{
    if (!s_awake) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (s_refused)
        ESP_LOGW(TAG, "No sleep in %u dark spells since the start; last: internal free %u, largest piece %u",
                 s_refused, s_free, s_piece);
    xSemaphoreGive(s_mutex);
}

uint32_t sleeper_take_allowed(uint32_t *wakes)
{
    *wakes = 0;
    if (!s_awake) return 0;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (atomic_load(&s_sleepy)) {
        const int64_t now = esp_timer_get_time();
        s_allowed_us += now - s_allowed_from;
        s_allowed_from = now;
    }
    *wakes = atomic_exchange(&s_wakes, 0);
    const uint32_t ms = (uint32_t)(s_allowed_us / 1000);
    s_allowed_us %= 1000;
    xSemaphoreGive(s_mutex);
    return ms;
}

uint32_t sleeper_beat_ms(uint32_t period_ms)
{
    return nap_beat_wait((uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS), atomic_load(&s_phase), period_ms);
}

TickType_t sleeper_beat(uint32_t period_ms) { return pdMS_TO_TICKS(sleeper_beat_ms(period_ms)); }

void sleeper_phase(uint32_t at_ms) { atomic_store(&s_phase, at_ms); }

uint32_t sleeper_take_slept(void)
{
    static uint32_t left_us;
    const uint32_t us = atomic_exchange(&s_slept_us_low, 0) + left_us;
    left_us = us % 1000;
    return us / 1000;
}
