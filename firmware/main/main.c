/*
 * First Brick home screen for the Waveshare ESP32-S3-Touch-AMOLED-1.75C.
 * Wi-Fi is in net.c. No eFuse writes, and nothing is written to the power chip.
 */
#include <stdatomic.h>
#include <string.h>
#include <time.h>

#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "bsp/touch.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_commands.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "qmi8658.h"

#include "audio.h"
#include "batch.h"
#include "imu_batch.h"
#include "boot_log.h"
#include "sleeper.h"
#include "keep.h"
#include "link_net.h"
#include "motion.h"
#include "life.h"
#include "wake.h"
#include "net.h"
#include "power.h"
#include "render.h"
#include "screen.h"
#if BRICK_MEASURE
#include "measure.h"
#endif
#include "songfiles.h"
#include "sound.h"
#include "talk_board.h"
#include "touch.h"
#include "world.h"
#include "memwatch.h"

static const char *TAG = "brick";

#define SCREEN_TASK_STACK (12 * 1024)
#define LVGL_LINES 2        /* LVGL draws one black screen at start-up and nothing after it */
#define SIDE_BUTTON GPIO_NUM_0     /* BOOT; low while pressed */
#define POWER_BUTTON GPIO_NUM_3    /* PWR; high while pressed, the board has its own resistor */
#define PANEL_TE GPIO_NUM_13       /* the panel's sync line; only ever an input */

/* ------------------------------------------------------------ memory while starting up */

#define WATCH_EVERY_US 20000
#define WATCH_FOR_US (60 * 1000000LL)

/* What is left of the internal memory after a step of starting up, and the lowest it has been. */
static void started(const char *what)
{
    ESP_LOGI(TAG, "start: %s: internal free %u, lowest %u", what,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)memwatch_lowest());
}

/* Much of starting up happens on other tasks, at once. So the lowest point is also watched: a line
   each time it goes down, whose time in the log stands among the other tasks' lines. */
static void watch_low(void *timer)
{
    static size_t low = SIZE_MAX;
    const size_t now = memwatch_lowest();
    if (now < low) {
        low = now;
        ESP_LOGI(TAG, "start: lowest internal now %u, free %u", (unsigned)now,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }
    if (esp_timer_get_time() > WATCH_FOR_US) esp_timer_stop(*(esp_timer_handle_t *)timer);
}

static void watch_memory(void)
{
    static esp_timer_handle_t timer;
    const esp_timer_create_args_t args = { .callback = watch_low, .arg = &timer, .name = "memory" };
    if (esp_timer_create(&args, &timer) == ESP_OK) esp_timer_start_periodic(timer, WATCH_EVERY_US);
}

/* ------------------------------------------------------------ motion sensor */

static _Atomic int s_tilt_x, s_tilt_y;     /* thousandths */
static atomic_bool s_shaken, s_moved, s_jolted;
static atomic_int s_lift;      /* +1 or -1 until the screen has heard of a lift */
static _Atomic int s_gravity_x, s_gravity_y, s_face_z;  /* thousandths, along the screen */
static _Atomic int s_raw_x, s_raw_y, s_raw_z;            /* thousandths, as the chip says: for the log */
static atomic_bool s_in_hand;
static atomic_bool s_asleep;               /* the screen is off: read the sensor less often */
static atomic_bool s_put_off;              /* and by the power button: movement cannot light it */

static TaskHandle_t s_motion_task;         /* told when the screen lights, not to wait out a sleepy look */
static void screen_poke(void);

/* One reading, in g, dt seconds after the one before. True when it completed a lift. */
static bool motion_take(motion_t *motion, wake_t *wake, float x, float y, float z, float dt)
{
    if (motion_feed(motion, x, y, z, dt)) s_shaken = true;
    if (motion->moving) s_moved = true;
    const int lift = wake_feed(wake, x, y, z, dt);
    if (lift) s_lift = lift;
    s_jolted = wake_jolted(wake);
    s_tilt_x = (int)(motion->tilt_x * 1000);
    s_tilt_y = (int)(motion->tilt_y * 1000);
    s_gravity_x = (int)(motion->gravity_x * 1000);
    s_gravity_y = (int)(motion->gravity_y * 1000);
    s_in_hand = motion->in_hand;
    s_raw_x = (int)(x * 1000);
    s_raw_y = (int)(y * 1000);
    s_raw_z = (int)(z * 1000);
    s_face_z = (int)(motion->face_z * 1000);
    return lift != 0;
}

static void motion_lost(void)
{
    ESP_LOGW(TAG, "Motion sensor stopped answering");
    s_tilt_x = 0;
    s_tilt_y = 0;
    s_gravity_x = 0;
    s_gravity_y = 0;
    s_in_hand = false;
    s_face_z = 0;
}

#define BATCH_TRIES 5           /* batches in a row that bring nothing, and they are given up */
#define BATCH_ORDER_TRIES 25    /* more for telling the byte order, which wants a moment of stillness */

/* Runs on its own, so a missing or stuck sensor never holds up the screen. */
static void motion_task(void *arg)
{
    (void)arg;
    static qmi8658_dev_t imu;
    static motion_t motion;
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();

    esp_err_t err = qmi8658_init(&imu, bus, QMI8658_ADDRESS_HIGH);
    if (err == ESP_OK) {
        /* mg units; the gyroscope is not used, so it stays off to save power */
        qmi8658_set_accel_unit_mg(&imu, true);
        err = qmi8658_enable_sensors(&imu, QMI8658_ENABLE_ACCEL);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Motion sensor did not start (%s): no tilt or shake", esp_err_to_name(err));
        vTaskSuspend(NULL);     /* not deleted: the screen still notifies this handle as it lights */
        return;
    }
    motion_init(&motion);
    started("motion");
    static wake_t wake;
    wake_init(&wake);
    ESP_LOGI(TAG, "Motion sensor started");

    int64_t last = esp_timer_get_time();
    int failures = 0;
    bool slept = false;
    /* while the chip may sleep, the sensor keeps its own readings and they are fetched in batches */
    bool batching = false, no_batch = false;
    bool unrestored = false;    /* the sensor did not take its usual way of reading back */
    int order = -1, empty = 0, unsure = 0;
    for (;;) {
        const bool want = !no_batch && s_asleep && sleeper_sleepy();
        if (want != batching) {
            if (want && imu_batch_start(&imu)) {
                batching = true;
                unrestored = false;
                last = esp_timer_get_time();
            } else {
                unrestored = !imu_batch_stop(&imu);
                if (unrestored) ESP_LOGW(TAG, "Motion sensor did not take its usual rate back");
                if (want) {
                    no_batch = true;
                    ESP_LOGW(TAG, "Motion batches did not start: read one at a time");
                }
                batching = false;
                last = esp_timer_get_time();    /* what the batches brought is already counted */
            }
        }
        if (batching) {
            static uint8_t bytes[BATCH_MOST * BATCH_BYTES];
            static batch_raw_t got[BATCH_MOST];
            /* put off, movement lights nothing: less often still keeps "on its face" right */
            ulTaskNotifyTake(pdTRUE, sleeper_beat(s_put_off ? MOTION_BATCH_OFF_MS : MOTION_BATCH_MS));
            if (!s_asleep || !sleeper_sleepy()) continue;
            const int len = imu_batch_read(&imu, bytes, sizeof bytes);
            const int64_t now = esp_timer_get_time();
            if (order < 0 && len >= BATCH_BYTES) {
                int16_t x, y, z;
                if (imu_batch_now(&imu, &x, &y, &z))
                    order = batch_order(bytes + len - BATCH_BYTES, (batch_raw_t){ x, y, z });
            }
            if (len <= 0 || order < 0) {
                if (len <= 0 ? ++empty >= BATCH_TRIES : ++unsure >= BATCH_ORDER_TRIES) {
                    no_batch = true;
                    ESP_LOGW(TAG, "Motion batches cannot be used: read one at a time");
                }
                continue;
            }
            empty = 0;
            const int n = batch_parse(bytes, (size_t)len, order, got, BATCH_MOST);
            const float dt = batch_spacing((uint32_t)(now - last), n);
            last = now;
            slept = true;
            bool lifted = false;
            for (int i = 0; i < n; i++)     /* 8 g range: 4096 to the g */
                lifted |= motion_take(&motion, &wake, (float)got[i].x / 4096, (float)got[i].y / 4096,
                                      (float)got[i].z / 4096, dt);
            if (lifted) screen_poke();
            continue;
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(!s_asleep ? MOTION_READ_AWAKE_MS
                                               : s_put_off && sleeper_sleepy() ? MOTION_READ_OFF_MS
                                               : MOTION_READ_ASLEEP_MS));
        float x, y, z;
        if (unrestored) unrestored = !imu_batch_stop(&imu);
        if (unrestored || qmi8658_read_accel(&imu, &x, &y, &z) != ESP_OK) {
            if (++failures == 100) motion_lost();
            if (failures >= 100) vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        failures = 0;
        const int64_t now = esp_timer_get_time();
        const float dt = (float)(now - last) / 1e6f;
        last = now;
        if (slept && !s_asleep) motion_woken(&motion);
        slept = s_asleep;
        if (motion_take(&motion, &wake, x / 1000, y / 1000, z / 1000, dt)) screen_poke();
    }
}

static atomic_uint s_stack_spare;          /* of the task that draws */
static atomic_uint s_power;                 /* battery percent + 1, and the CHARGE_ bits above it */
static charge_t s_charge;

static void read_inputs(screen_in_t *in)
{
    s_stack_spare = (unsigned)uxTaskGetStackHighWaterMark(NULL);
    in->tilt_x = (float)s_tilt_x / 1000;
    in->tilt_y = (float)s_tilt_y / 1000;
    in->shaken = atomic_exchange(&s_shaken, false);
    in->moved = atomic_exchange(&s_moved, false);
    in->lift = atomic_exchange(&s_lift, 0);
    in->jolted = s_jolted;
    in->several = touch_several();
    in->button = sleeper_button(SLEEPER_BOOT, gpio_get_level(SIDE_BUTTON) == 0);
    in->power_button = sleeper_button(SLEEPER_PWR, gpio_get_level(POWER_BUTTON) == 1);
    in->seconds = (double)esp_timer_get_time() / 1e6;
    in->gravity_x = (float)s_gravity_x / 1000;
    in->gravity_y = (float)s_gravity_y / 1000;
    in->in_hand = s_in_hand;
    in->face_z = (float)s_face_z / 1000;
    const unsigned power = atomic_load(&s_power);
    in->battery = (int)(power & 0xff) - 1;
    in->charge = power >> 8;
    in->has_battery = true;
    talk_board_in(&in->talk);
#if BRICK_MEASURE
    measure_input(in);
#endif
}

static void say(const char *line)
{
    ESP_LOGI(TAG, "%s", line);
}

/* ------------------------------------------------------------ battery, read only */

#define AXP2101_ADDRESS 0x34
#define AXP2101_STATUS1 0x00        /* bit 5: the cable's power is good, bit 3: a battery is connected */
#define AXP2101_STATUS2 0x01        /* bits 6:5: charging or not, bits 2:0: the charger's step */
#define AXP2101_PERCENT 0xA4        /* the chip's own fuel gauge */
#define AXP2101_WHY_ON 0x20         /* what turned the chip on, and what last turned it off */
#define AXP2101_WHY_OFF 0x21

static i2c_master_dev_handle_t s_axp;

/* Sends which register it wants and reads one byte back. No register is ever written. */
static bool axp_read(uint8_t reg, uint8_t *value)
{
    return i2c_master_transmit_receive(s_axp, &reg, 1, value, 1, 100) == ESP_OK;
}

static void battery_start(void)
{
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = AXP2101_ADDRESS,
        .scl_speed_hz = 100000,
    };
    if (i2c_master_bus_add_device(bsp_i2c_get_handle(), &cfg, &s_axp) != ESP_OK) {
        ESP_LOGW(TAG, "Battery level not available");
        s_axp = NULL;
    }
}

/* The chip's own account of why it went on and off, for the list of starts. */
static void note_start(void)
{
    uint8_t on = 0, off = 0;
    if (!s_axp || !axp_read(AXP2101_WHY_ON, &on) || !axp_read(AXP2101_WHY_OFF, &off)) on = off = 0;
    boot_log_start(on, off);
    boot_log_say();
}

static void battery_look(void)
{
    uint8_t status = 0, charger = 0, percent = 0;
    if (!s_axp) return;
    const bool ok = axp_read(AXP2101_STATUS1, &status) && axp_read(AXP2101_STATUS2, &charger)
                    && axp_read(AXP2101_PERCENT, &percent);
    /* the chip's sleep goes by the reading as it comes: the cable must be seen at once */
    sleeper_power(ok, ok && (status & 0x20));
    const bool changed = charge_look(&s_charge, ok, status, charger, percent);
    atomic_store(&s_power, (unsigned)(s_charge.percent + 1) | (unsigned)s_charge.flags << 8);
    if (changed)
        ESP_LOGI(TAG, "Power: cable %s, %s, %d%%", s_charge.flags & CHARGE_CABLE ? "in" : "out",
                 s_charge.flags & CHARGE_FULL ? "full" : s_charge.flags & CHARGE_CHARGING ? "charging" : "not charging",
                 s_charge.percent);
}

/* ------------------------------------------------------------ the screen chip */

static esp_lcd_panel_handle_t s_panel;
static esp_lcd_panel_io_handle_t s_panel_io;

static void set_light(int percent)
{
    bsp_display_brightness_set(percent);
}

/*
 * The picture goes to the panel in strips, from two buffers in turn: one is painted while the
 * other is on the wire. A buffer is painted again only after the panel's link says it has left.
 * In internal memory on purpose: from PSRAM the SPI driver would make a temporary internal copy
 * of every piece anyway.
 */
#define STRIPS 2
static uint16_t *s_strip[STRIPS];
static int s_strip_next;
static SemaphoreHandle_t s_strips_free;

static IRAM_ATTR bool strip_left(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *event, void *ctx)
{
    BaseType_t woke = pdFALSE;
    xSemaphoreGiveFromISR(s_strips_free, &woke);
    return woke == pdTRUE;
}

static int s_strips_held;       /* taken and not yet handed over: both, while a write waits its time */

static uint16_t *strip_take(void)
{
    if (xSemaphoreTake(s_strips_free, pdMS_TO_TICKS(1000)) != pdTRUE) {
        ESP_LOGE(TAG, "The screen did not finish a piece");
        return NULL;        /* the panel may still be reading the next one */
    }
    uint16_t *strip = s_strip[s_strip_next];
    s_strip_next = (s_strip_next + 1) % STRIPS;
    s_strips_held++;
    return strip;
}

/* One SPI transfer carries 32 KB. A bigger strip would be split, and a failure part way through
 * would leave the panel reading a buffer that had been given back. */
_Static_assert(SCREEN_PX * STRIP_LINES * sizeof(uint16_t) <= 32768, "a strip must go out in one transfer");

static bool strip_send(int x0, int y0, int x1, int y1, uint16_t *px)
{
    s_strips_held--;
    const esp_err_t err = esp_lcd_panel_draw_bitmap(s_panel, x0, y0, x1, y1, px);
    if (err == ESP_OK) return true;
    ESP_LOGW(TAG, "A piece of the picture did not go out: %s", esp_err_to_name(err));
    /* it is the next free one again, unless the other is still waiting to be handed over */
    if (!s_strips_held) s_strip_next = (s_strip_next + STRIPS - 1) % STRIPS;
    xSemaphoreGive(s_strips_free);
    return false;
}

/*
 * The panel's sync line: it falls as the panel begins to read its memory, once a refresh. The
 * panel was told to use it by the board package's start-up commands.
 */
static te_t s_te;
static portMUX_TYPE s_te_lock = portMUX_INITIALIZER_UNLOCKED;

static void te_changed(void *arg)
{
    (void)arg;
    const bool level = gpio_get_level(PANEL_TE);
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL_ISR(&s_te_lock);
    te_edge(&s_te, level, now);
    portEXIT_CRITICAL_ISR(&s_te_lock);
}

static bool te_read(te_t *out)
{
    portENTER_CRITICAL(&s_te_lock);
    *out = s_te;
    portEXIT_CRITICAL(&s_te_lock);
    return true;
}

/* to within a few microseconds: asleep while there is a millisecond or more to go */
static void wait_until(int64_t us)
{
    int64_t left;
    while ((left = us - esp_timer_get_time()) > 1100) vTaskDelay(1);
    if (left > 0) esp_rom_delay_us((uint32_t)left);
}

/* Without it the screen is written as soon as it is painted, as before. */
static void te_start_listening(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << PANEL_TE,
        .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    esp_err_t err = gpio_config(&cfg);
    if (err == ESP_OK) {
        /* The touch chip's driver has installed the interrupt service by now, and asking for it twice
           logs an error: it is only asked for when there is none. */
        err = gpio_isr_handler_add(PANEL_TE, te_changed, NULL);
        if (err == ESP_ERR_INVALID_STATE) {
            err = gpio_install_isr_service(0);
            if (err == ESP_OK) err = gpio_isr_handler_add(PANEL_TE, te_changed, NULL);
        }
    }
    if (err != ESP_OK) ESP_LOGW(TAG, "The panel's sync line is not heard: %s", esp_err_to_name(err));
}

/* Takes the panel's link over from LVGL's adapter. Call with the screen's lock held. */
static bool strips_start(lv_display_t *disp)
{
    for (int i = 0; i < STRIPS; i++)
        s_strip[i] = heap_caps_aligned_alloc(16, SCREEN_PX * STRIP_LINES * sizeof(uint16_t),
                                             MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    s_strips_free = xSemaphoreCreateCounting(STRIPS, STRIPS);
    if (!s_strip[0] || !s_strip[STRIPS - 1] || !s_strips_free) return false;
    lv_refr_now(disp);                  /* LVGL's one black screen goes out, */
    vTaskDelay(pdMS_TO_TICKS(100));     /* and is on the glass before its "done" is taken from it */
    const esp_lcd_panel_io_callbacks_t done = { .on_color_trans_done = strip_left };
    return esp_lcd_panel_io_register_event_callbacks(s_panel_io, &done, NULL) == ESP_OK;
}

/* A plain command over the four data lines, the way the panel driver frames them */
static bool panel_sent(const char *what, esp_err_t err)
{
    if (err != ESP_OK) ESP_LOGW(TAG, "Screen %s failed: %s", what, esp_err_to_name(err));
    return err == ESP_OK;
}

static bool panel_send(uint8_t command)
{
    const int framed = (0x02 << 24) | (command << 8);
    return panel_sent("command", esp_lcd_panel_io_tx_param(s_panel_io, framed, NULL, 0));
}

/*
 * Display off and sleep in, never deep standby. The driver's esp_lcd_panel_disp_sleep() goes on
 * into deep standby when there is a reset pin, and coming back from that means a hardware reset
 * and the board package's start-up commands, which wait 1.2 s. The waits between these commands
 * are kept by power.c.
 */
static void screen_timers(bool lit);

static bool panel_command(panel_cmd_t cmd)
{
    if (cmd == PANEL_SLEEP) {
        const bool off = panel_sent("off", esp_lcd_panel_disp_on_off(s_panel, false));
        const bool in = panel_send(LCD_CMD_SLPIN);
        s_asleep = true;
        screen_timers(false);
        sleeper_dark();
        if (!talk_board_open()) net_sleep(true);    /* an open turn keeps the radio awake */
        return off && in;
    }
    if (cmd == PANEL_SLEEP_OUT) {
        sleeper_lit();
        if (!panel_send(LCD_CMD_SLPOUT)) return false;
        s_asleep = false;
        screen_timers(true);
        if (s_motion_task) xTaskNotifyGive(s_motion_task);
        net_sleep(false);
        return true;
    }
    if (cmd == PANEL_ON) return panel_sent("on", esp_lcd_panel_disp_on_off(s_panel, true));
    return true;
}

/* Only ever an input. It is set up after start-up, because at reset this pin picks download mode. */
static void button_start(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << SIDE_BUTTON,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    if (gpio_config(&cfg) != ESP_OK) ESP_LOGE(TAG, "Side button did not start");

    /* a plain input: no pull of ours, and the power chip is never written to */
    const gpio_config_t power = {
        .pin_bit_mask = 1ULL << POWER_BUTTON,
        .mode = GPIO_MODE_INPUT,
    };
    if (gpio_config(&power) != ESP_OK) ESP_LOGE(TAG, "Power button did not start");
}

/* ------------------------------------------------------------ what is remembered */

static nvs_handle_t s_nvs;
static bool s_nvs_ok;
static uint8_t s_saved_color;
static uint32_t s_saved_best;

static void settings_load(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        /* only the settings area of this image's own layout */
        if (nvs_flash_erase() == ESP_OK) err = nvs_flash_init();
    }
    if (err == ESP_OK) err = nvs_open("brick", NVS_READWRITE, &s_nvs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Settings not available (%s): the colour will not be kept", esp_err_to_name(err));
        return;
    }
    s_nvs_ok = true;
    nvs_get_u8(s_nvs, "color", &s_saved_color);   /* left at 0 if never saved */
    nvs_get_u32(s_nvs, "best", &s_saved_best);
}

/* Writes to flash stop both cores, so each is counted and timed for the line about the screen. */
static atomic_uint s_saves, s_save_longest_ms;

static void save_took(int64_t began)
{
    const unsigned ms = (unsigned)((esp_timer_get_time() - began + 999) / 1000);
    unsigned longest = atomic_load(&s_save_longest_ms);
    while (ms > longest && !atomic_compare_exchange_weak(&s_save_longest_ms, &longest, ms)) { }
    atomic_fetch_add(&s_saves, 1);
}

static void take_saves(uint32_t *count, uint32_t *longest_ms)
{
    *count = atomic_exchange(&s_saves, 0);
    *longest_ms = atomic_exchange(&s_save_longest_ms, 0);
}

static bool best_save(uint32_t best)
{
    if (!s_nvs_ok) return false;
    const int64_t began = esp_timer_get_time();
    if (nvs_set_u32(s_nvs, "best", best) != ESP_OK || nvs_commit(s_nvs) != ESP_OK) {
        ESP_LOGW(TAG, "Could not save the best score");
        return false;
    }
    save_took(began);
    s_saved_best = best;
    return true;
}

static bool settings_save(uint8_t color)
{
    if (!s_nvs_ok) return false;
    const int64_t began = esp_timer_get_time();
    if (nvs_set_u8(s_nvs, "color", color) != ESP_OK || nvs_commit(s_nvs) != ESP_OK) {
        ESP_LOGW(TAG, "Could not save the colour");
        return false;
    }
    save_took(began);
    s_saved_color = color;
    return true;
}

/* the apps: controls, track, and which way is up */
static kept_t s_kept;
static bool s_kept_held, s_level_held;     /* a record may be there that did not read: never written over */

/* True unless the record is there and could not be read; *size is 0 when there is none. */
static bool record_read(const char *name, void *out, size_t *size)
{
    const esp_err_t err = s_nvs_ok ? nvs_get_blob(s_nvs, name, out, size) : ESP_ERR_NVS_NOT_FOUND;
    if (err == ESP_OK) return true;
    *size = 0;
    /* none, or a longer one from another version: the defaults, and it may be written over */
    if (err == ESP_ERR_NVS_NOT_FOUND || err == ESP_ERR_NVS_INVALID_LENGTH) return true;
    ESP_LOGW(TAG, "A saved setting did not read (%s): it is left as it is", esp_err_to_name(err));
    return false;
}

static void kept_load(world_t *w)
{
    size_t size = sizeof s_kept;
    s_kept_held = !record_read("apps", &s_kept, &size);
    if (size != sizeof s_kept) memset(&s_kept, 0, sizeof s_kept);
    else world_restore(w, &s_kept);
}

static bool kept_save(const kept_t *k)
{
    if (!s_nvs_ok) return false;
    const int64_t began = esp_timer_get_time();
    if (nvs_set_blob(s_nvs, "apps", k, sizeof *k) != ESP_OK || nvs_commit(s_nvs) != ESP_OK) {
        ESP_LOGW(TAG, "Could not save the apps' settings");
        return false;
    }
    save_took(began);
    s_kept = *k;
    return true;
}

/* Balance's level and its best time */
static level_kept_t s_level;

static void level_load(world_t *w)
{
    size_t size = sizeof s_level;
    s_level_held = !record_read("level", &s_level, &size);
    if (size != sizeof s_level) memset(&s_level, 0, sizeof s_level);
    else world_restore_level(w, &s_level);
}

static bool level_save(const level_kept_t *k)
{
    if (!s_nvs_ok) return false;
    const int64_t began = esp_timer_get_time();
    if (nvs_set_blob(s_nvs, "level", k, sizeof *k) != ESP_OK || nvs_commit(s_nvs) != ESP_OK) {
        ESP_LOGW(TAG, "Could not save the level");
        return false;
    }
    save_took(began);
    s_level = *k;
    return true;
}

/* The drawing, packed. A very busy one does not fit: it lasts until the power goes, and the one
   kept before it stays. */
#define INK_SAVED_MAX 16000

/* False if a kept drawing may be there that could not be read: nothing must then be written over it. */
static bool ink_load(world_t *w)
{
    size_t size = INK_SAVED_MAX;
    uint8_t *packed = heap_caps_malloc(INK_SAVED_MAX, MALLOC_CAP_SPIRAM);
    if (!packed || !s_nvs_ok) {
        free(packed);
        return false;
    }
    const esp_err_t err = nvs_get_blob(s_nvs, "ink", packed, &size);
    const bool read = err == ESP_ERR_NVS_NOT_FOUND || (err == ESP_OK && world_load_ink(w, packed, size));
    free(packed);
    return read;
}

static bool ink_save(const uint8_t *packed, size_t size)
{
    if (!s_nvs_ok) return false;
    const int64_t began = esp_timer_get_time();
    esp_err_t err = nvs_set_blob(s_nvs, "ink", packed, size);
    if (err == ESP_OK) err = nvs_commit(s_nvs);
    if (err == ESP_OK) save_took(began);
    if (err != ESP_OK) ESP_LOGW(TAG, "Could not save the drawing: %s", esp_err_to_name(err));
    return err == ESP_OK;
}

/* ------------------------------------------------------------ screen and touch */

/* The panel only takes windows that start on an even pixel and end on an odd one. */
static void even_windows(lv_event_t *e)
{
    lv_area_t *a = lv_event_get_param(e);
    a->x1 &= ~1;
    a->y1 &= ~1;
    a->x2 |= 1;
    a->y2 |= 1;
}

/*
 * The same steps as the board package's bsp_display_start(), except that there a touch chip
 * that does not answer stops the whole program. Here the screen starts anyway.
 */
static lv_display_t *screen_and_touch_start(void)
{
    bsp_display_cfg_t cfg = {
        .lv_adapter_cfg = ESP_LV_ADAPTER_DEFAULT_CONFIG(),
        .rotation = ESP_LV_ADAPTER_ROTATE_0,
        .tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_NONE,
        .touch_flags = { .swap_xy = 0, .mirror_x = 1, .mirror_y = 1 },
    };
    cfg.lv_adapter_cfg.task_stack_size = SCREEN_TASK_STACK;
    cfg.lv_adapter_cfg.task_core_id = 1;        /* core 0 is the network's */
    /* it sleeps until its next timer is due (the frame's: 16 ms lit), not for 15 ms at most */
    cfg.lv_adapter_cfg.task_max_delay_ms = 500;
    if (esp_lv_adapter_init(&cfg.lv_adapter_cfg) != ESP_OK) return NULL;

    const bsp_display_config_t hw = { .max_transfer_sz = BSP_LCD_H_RES * BSP_LCD_V_RES * BSP_LCD_BITS_PER_PIXEL / 8 };
    esp_lcd_panel_handle_t panel = NULL;
    esp_lcd_panel_io_handle_t io = NULL;
    if (bsp_display_new(&hw, &panel, &io) != ESP_OK) return NULL;

    const esp_lv_adapter_display_config_t disp_cfg = {
        .panel = panel,
        .panel_io = io,
        .profile = {
            .interface = ESP_LV_ADAPTER_PANEL_IF_OTHER,
            .rotation = cfg.rotation,
            .hor_res = BSP_LCD_H_RES,
            .ver_res = BSP_LCD_V_RES,
            .buffer_height = LVGL_LINES,
            .use_psram = false,
            .enable_ppa_accel = false,
            .require_double_buffer = false,
        },
        .tear_avoid_mode = cfg.tear_avoid_mode,
    };
    lv_display_t *disp = esp_lv_adapter_register_display(&disp_cfg);
    if (!disp) return NULL;
    lv_obj_set_style_bg_color(lv_display_get_screen_active(disp), lv_color_black(), 0);
    lv_display_add_event_cb(disp, even_windows, LV_EVENT_INVALIDATE_AREA, NULL);
    s_panel = panel;
    s_panel_io = io;
#if BRICK_MEASURE
    bsp_display_brightness_set(MEASURE_BRIGHT);
#else
    bsp_display_brightness_set(POWER_BRIGHT);
#endif

    started("screen");
    esp_lcd_touch_handle_t touch = NULL;
    esp_err_t err = bsp_touch_new(&cfg, &touch);
    if (err == ESP_OK && touch) {
        if (!touch_start(disp, touch)) ESP_LOGE(TAG, "Touch could not be added");
    } else {
        ESP_LOGE(TAG, "Touch chip did not start (%s): the screen runs without it", esp_err_to_name(err));
    }

    if (esp_lv_adapter_start() != ESP_OK) return NULL;
    return disp;
}

/* ------------------------------------------------------------ the world, handed over */

/*
 * The world belongs to the drawing task. The main task does not take the screen's lock for it: that
 * task holds the lock for most of a frame and takes it back within a millisecond, so the main task
 * could wait a long time for its turn. It asks instead, and the drawing task, between two frames,
 * takes in what is new and fills in the rest.
 */
typedef struct {
    world_t *world;
    screen_t *screen;
    ink_keep_t *ink;
    bool ink_can_keep;
    /* given by the main task */
    netview_t net;
    outside_t outside;
    const linkview_t *linked;       /* NULL: nothing to take in */
    bool report;                    /* the frame counts are wanted, and start again */
    /* given back */
    unsigned asked, link_asked, front;
    uint8_t color;
    uint32_t best;
    bool round_over, ink_fits;
    bool lively, dark;              /* a write to flash would have shown; the screen is dimmed or off */
    kept_t kept;
    level_kept_t level;
    view_t view;
    const char *screen_state;
    uint32_t frames, updates, worst;
} handover_t;

#define HAND_OVER_MS 10

static atomic_bool s_wanted;
static SemaphoreHandle_t s_handed;

static void hand_over_now(handover_t *h)
{
    if (!atomic_load(&s_wanted)) return;
    world_t *w = h->world;
    world_set_net(w, &h->net);
    world_set_outside(w, &h->outside);
    h->asked = world_take_net_request(w);
    if (h->linked) world_set_link(w, h->linked);
    h->front = 0;
    h->link_asked = world_take_link_request(w, &h->front);
    /* the device's own colour is kept, not that of the Brick being shown */
    h->color = (uint8_t)w->own_color;
    h->best = (uint32_t)w->game.best;
    h->round_over = !w->game.run;
    world_keep(w, &h->kept);
    world_keep_level(w, &h->level);
    /* the drawing is saved on leaving it: the page as it was left, packed while nothing can change it */
    h->ink_fits = !h->ink_can_keep || ink_take(h->ink, &w->app.ink, INK_SAVED_MAX);
    h->lively = screen_take_lively(h->screen);
    h->dark = h->screen->power.state != POWER_AWAKE;
    atomic_store(&s_put_off, h->screen->put_off);
    h->view = w->view;
    h->screen_state = power_name(&h->screen->power);
    if (h->report) screen_take_stats(h->screen, &h->frames, &h->updates, &h->worst);
    atomic_store(&s_wanted, false);
    xSemaphoreGive(s_handed);
}

static void hand_over(lv_timer_t *timer) { hand_over_now(lv_timer_get_user_data(timer)); }

/* ------------------------------------------------------------ the screen while it sleeps */

static lv_timer_t *s_hand_timer;
static handover_t *s_hand;
static screen_t *s_screen;
static _Atomic(TaskHandle_t) s_screen_task;

/*
 * With the screen off, its frame alone runs: it reads the finger and answers the main task itself,
 * so that the chip wakes once for all of it. From the screen task only.
 */
static void screen_timers(bool lit)
{
    lv_indev_t *touch = touch_indev();
    lv_timer_t *reading = touch ? lv_indev_get_read_timer(touch) : NULL;
    lv_timer_t *const timers[] = { s_hand_timer, reading };
    for (unsigned i = 0; i < sizeof timers / sizeof *timers; i++) {
        if (!timers[i]) continue;
        if (lit) {
            lv_timer_reset(timers[i]);
            lv_timer_resume(timers[i]);
        } else {
            lv_timer_pause(timers[i]);
        }
    }
}

static uint32_t screen_dark(void)
{
    atomic_store(&s_screen_task, xTaskGetCurrentTaskHandle());
    lv_indev_t *touch = touch_indev();
    if (touch) lv_indev_read(touch);
    if (s_hand) hand_over_now(s_hand);
    return sleeper_sleepy() ? sleeper_beat_ms(NAP_BEAT_MS) : 0;
}

/* Something has happened that the screen must see now, not at its next beat: a finger, a button, a
   lift. From any task but the screen's. */
static void screen_poke(void)
{
    const TaskHandle_t task = atomic_load(&s_screen_task);
    if (!task || !s_screen || !sleeper_sleepy()) return;
    if (bsp_display_lock(100) != ESP_OK) return;    /* at its next beat, then */
    lv_timer_ready(s_screen->timer);
    bsp_display_unlock();
    xTaskNotifyGive(task);
}

/* ------------------------------------------------------------ start */

void app_main(void)
{
    static world_t world;
    static render_t render;
    static screen_t screen;

    memwatch_init();
    started("first");
    watch_memory();
    settings_load();
    started("settings");

    const size_t size = SCREEN_PX * SCREEN_PX * sizeof(uint16_t);
    uint16_t *bg = heap_caps_aligned_alloc(64, size, MALLOC_CAP_SPIRAM);   /* the still picture */
    if (!bg) {
        ESP_LOGE(TAG, "Not enough memory for the picture");
        return;
    }
    lv_display_t *disp = screen_and_touch_start();
    if (!disp) {
        ESP_LOGE(TAG, "Screen did not start");
        return;
    }
    started("touch");

    songfiles_start();      /* before the saved track is restored */
    world_init(&world, s_saved_color, esp_random());
    world.game.best = (int)s_saved_best;
    linkview_t *const linked = heap_caps_calloc(1, sizeof *linked, MALLOC_CAP_SPIRAM);   /* copied each frame */
    link_net_start();
    started("linking");
    if (linked && link_net_view(linked)) world_set_link(&world, linked);     /* the Brick in front, from the start */
    kept_load(&world);
    level_load(&world);
    /* without this memory, Draw opens but holds nothing */
    uint8_t *ink = heap_caps_calloc(INK_PX, INK_PX, MALLOC_CAP_SPIRAM);
    uint8_t *ink_left = heap_caps_malloc(INK_PX * INK_PX, MALLOC_CAP_SPIRAM);
    ink_keep_t ink_keep = { .held = heap_caps_malloc(INK_SAVED_MAX, MALLOC_CAP_SPIRAM),
                            .spare = heap_caps_malloc(INK_SAVED_MAX, MALLOC_CAP_SPIRAM) };
    world_set_ink(&world, ink);
    if (!ink) ESP_LOGE(TAG, "Not enough memory for drawing");
    const bool ink_read = ink && ink_load(&world);
    const bool ink_can_keep = ink_read && ink_left && ink_keep.held && ink_keep.spare;
    if (ink_can_keep) world_set_ink_copy(&world, ink_left);
    if (ink && !ink_read)
        ESP_LOGW(TAG, "Drawings will not be saved until a restart: the saved one did not load");
    render_init(&render, NULL, bg);    /* no whole picture is kept: strips are painted */
    render.home = heap_caps_aligned_alloc(64, size, MALLOC_CAP_SPIRAM);   /* home's, kept; without it, made each time */
    render.spare = heap_caps_aligned_alloc(64, size, MALLOC_CAP_SPIRAM);  /* where the next one is made, unseen */
    button_start();
    battery_start();
    note_start();       /* before anything notes what it is doing */
    battery_look();

    /* The screen task may still be drawing LVGL's one black screen, which in two-line pieces can
       take over 0.1 s: waited for without a limit, so that nothing is logged as a failure. */
    bsp_display_lock((uint32_t)-1);
    static const screen_board_t board = { .input = read_inputs, .brightness = set_light, .panel = panel_command,
                                          .note = say, .micros = esp_timer_get_time,
                                          .strip = strip_take, .send = strip_send, .saves = take_saves,
                                          .te = te_read, .wait_until = wait_until,
                                          .talk = talk_board_ask, .dark = screen_dark };
    te_start_listening();
    s_handed = xSemaphoreCreateBinary();
    if (!s_handed || !strips_start(disp)) {
        ESP_LOGE(TAG, "Screen did not start");
        bsp_display_unlock();
        return;
    }
    screen_start(&screen, lv_screen_active(), &world, &render, &board);
    static handover_t hand;
    ink_keep.taken = world.app.ink.edits;
    hand = (handover_t){ .world = &world, .screen = &screen, .ink = &ink_keep, .ink_can_keep = ink_can_keep };
    s_hand = &hand;
    s_screen = &screen;
    s_hand_timer = lv_timer_create(hand_over, HAND_OVER_MS, &hand);
#if BRICK_MEASURE
    measure_start(&screen, s_panel);
#endif
    bsp_display_unlock();
    started("picture");
    audio_start();      /* after the screen: they share the control wires, and the volume is restored by now */
    sleeper_start();    /* after the pins are set up */
    sleeper_on_press(screen_poke);
    touch_on_news(screen_poke);

    if (xTaskCreate(motion_task, "motion", 4096, NULL, 5, &s_motion_task) != pdPASS)
        ESP_LOGE(TAG, "Motion task did not start: no tilt or shake");
    net_start();
    started("net task");
    talk_board_start();
    started("voice");

    /* This task now only saves changes and reports how things are running. */
    int64_t reported = esp_timer_get_time();
    int64_t battery_at = reported, lively_at = reported, best_retry_at = 0;
    /* told again once a reader has had time to attach, and now and then after */
    int64_t restarts_at = reported + 30 * 1000000;
    int64_t looked_at = reported;
    bool cable_was = false;
    /* each setting as it was at the last look, and when it may be written: see keep.h */
    uint8_t want_color = (uint8_t)world.own_color;
    kept_t want_rest = s_kept;
    level_kept_t want_level = s_level;
    keep_t color_keep = {0}, rest_keep = {0}, level_keep = {0};
    for (;;) {
        vTaskDelay(sleeper_sleepy() ? sleeper_beat(NAP_BEAT_MS) : pdMS_TO_TICKS(250));
        const int64_t now = esp_timer_get_time();
#if BRICK_MEASURE
        if (measure_running()) {    /* nothing is saved while it plays */
            reported = now;
            continue;
        }
#endif

        net_status(&hand.net);
        net_outside(&hand.outside);
        hand.linked = linked && link_net_view(linked) ? linked : NULL;
        hand.report = now - reported >= 5000000;
        atomic_store(&s_wanted, true);
        xSemaphoreTake(s_handed, portMAX_DELAY);
        net_request(hand.asked);
        link_net_request(hand.link_asked, hand.front);
        /* Nothing is sent while the screen sleeps, unless a turn is waiting for its answer: then Wi-Fi
           and the link stay until it has come. The power button ends the turn. */
        const bool open = talk_board_open();
        net_sleep(s_asleep && !open);
        link_net_online((!s_asleep || open) && hand.net.link == LINK_ON && hand.net.time_known);
        if (hand.lively) lively_at = now;
        boot_log_now(s_charge.percent, s_charge.flags & CHARGE_CABLE, music_playing(), hand.dark);
        const bool cable = s_charge.flags & CHARGE_CABLE;
        /* a speaker gone for good plays nothing, song or tone */
        const nap_in_t nap = { .song = audio_ready() && music_playing(), .sound = audio_ready() && sound_busy(), .talk = open };
        sleeper_look(nap, s_put_off);
        uint32_t wakes;
        const uint32_t sleepy_ms = sleeper_take_allowed(&wakes);
        const drain_in_t drain = {
            .gap_ms = (uint32_t)((now - looked_at) / 1000),
            .slept_ms = sleeper_take_slept(),
            .wakes = wakes,
            .sleepy_ms = sleepy_ms,
            .lit = !s_asleep,
            .cable = cable,
            .percent = s_charge.known ? s_charge.percent : -1,
            .at = (uint32_t)(hand.net.time_known ? time(NULL) : now / 1000000),
            .time_known = hand.net.time_known,
        };
        looked_at = now;
        boot_log_battery(&drain);
        /* said once a computer plugged in has had time to find the port */
        if (cable && !cable_was && restarts_at - now > 10 * 1000000) restarts_at = now + 10 * 1000000;
        cable_was = cable;
        if (now >= restarts_at) {
            boot_log_say();
            sleeper_say();
            restarts_at = now + 600 * (int64_t)1000000;
        }

        if (!hand.ink_fits) ESP_LOGW(TAG, "The drawing is too busy to keep: the one saved before stays");
        if (ink_write_due(&ink_keep, now)) ink_wrote(&ink_keep, ink_save(ink_keep.held, ink_keep.len), now);
        /* off the cable in the dark, once a second: this is how a cable put in is noticed */
        if (now - battery_at >= (s_asleep ? 1000000 : 2000000)) {
            battery_look();
            battery_at = now;
        }

        /* settings: written when it does not show, and before long whatever is going on */
        const bool rest_changed = memcmp(&hand.kept, &want_rest, sizeof want_rest) != 0;
        want_rest = hand.kept;
        if (keep_due(&rest_keep, rest_changed, !s_kept_held && memcmp(&hand.kept, &s_kept, sizeof s_kept) != 0, now, lively_at, hand.dark))
            keep_wrote(&rest_keep, kept_save(&hand.kept), now);
        const bool level_changed = memcmp(&hand.level, &want_level, sizeof want_level) != 0;
        want_level = hand.level;
        /* a new best time is a score, saved as scores are: once it has stayed put */
        const bool scored = hand.level.best_ms != s_level.best_ms;
        if (keep_due(&level_keep, level_changed, !s_level_held && memcmp(&hand.level, &s_level, sizeof s_level) != 0, now,
                     scored ? 0 : lively_at, hand.dark))
            keep_wrote(&level_keep, level_save(&hand.level), now);
        const bool color_changed = hand.color != want_color;
        want_color = hand.color;
        if (keep_due(&color_keep, color_changed, hand.color != s_saved_color, now,
                     lively_at, hand.dark))
            keep_wrote(&color_keep, settings_save(hand.color), now);

        /* a failed save is tried again, but not on every pass */
        if (hand.round_over && hand.best > s_saved_best && now >= best_retry_at && !best_save(hand.best))
            best_retry_at = now + 10000000;

        if (hand.report) {
            const float seconds = (float)(now - reported) / 1e6f;
            uint32_t decoded = 0, each_us = 0;
            songfiles_stats(&decoded, &each_us);
            if (music_playing() || decoded)
                ESP_LOGI(TAG, "song %d of %d, %u frames decoded, %u us each, ran dry %u times, its stack spare %u",
                         music_track() + 1, music_count(), (unsigned)decoded, (unsigned)each_us,
                         sound_stream_dry(), songfiles_stack_spare());
            /* raw, as the chip says, to check which way it is mounted */
            ESP_LOGI(TAG, "accel x %d y %d z %d, %s", (int)s_raw_x, (int)s_raw_y, (int)s_raw_z,
                     s_in_hand ? "in a hand" : "lying still");
            char wifi[40];
            net_words(wifi, sizeof wifi);
            ESP_LOGI(TAG, "%s on %s, %s, fps %.1f (drawn %.1f), worst frame %u ms, internal free %u, lowest %u, PSRAM free %u, "
                          "draw stack spare %u, sound %s, its stack spare %u",
                     hand.screen_state, world_view_name(hand.view), wifi, (double)((float)hand.frames / seconds),
                     (double)((float)hand.updates / seconds), (unsigned)hand.worst,
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)memwatch_lowest(),
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)s_stack_spare,
                     audio_ready() ? "ready" : "off", audio_stack_spare());
            reported = now;
        }
    }
}
