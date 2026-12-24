/*
 * First Brick home screen for the Waveshare ESP32-S3-Touch-AMOLED-1.75C.
 * Wi-Fi is in net.c. No eFuse writes, and nothing is written to the power chip.
 */
#include <stdatomic.h>
#include <string.h>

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
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "qmi8658.h"

#include "audio.h"
#include "link_net.h"
#include "motion.h"
#include "net.h"
#include "power.h"
#include "render.h"
#include "screen.h"
#if BRICK_MEASURE
#include "measure.h"
#endif
#include "songfiles.h"
#include "sound.h"
#include "world.h"

static const char *TAG = "brick";

#define SCREEN_TASK_STACK (12 * 1024)
#define LVGL_LINES 2        /* LVGL draws one black screen at start-up and nothing after it */
#define SIDE_BUTTON GPIO_NUM_0     /* BOOT; low while pressed */
#define POWER_BUTTON GPIO_NUM_3    /* PWR; high while pressed, the board has its own resistor */

/* ------------------------------------------------------------ scenes, built into the image */

#define SCENE_ASSET(name)                                                    \
    extern const uint8_t name##_start[] asm("_binary_scene_" #name "_bin_start"); \
    extern const uint8_t name##_end[] asm("_binary_scene_" #name "_bin_end");
SCENE_ASSET(sunset)
SCENE_ASSET(night)
SCENE_ASSET(rain)

static void load_scene(scene_t scene, uint16_t *dst)
{
    const size_t size = SCREEN_PX * SCREEN_PX * sizeof(uint16_t);
    const uint8_t *src = NULL, *end = NULL;
    if (scene == SCENE_SUNSET) src = sunset_start, end = sunset_end;
    else if (scene == SCENE_NIGHT) src = night_start, end = night_end;
    else if (scene == SCENE_RAIN) src = rain_start, end = rain_end;

    if (src && (size_t)(end - src) == size) memcpy(dst, src, size);
    else memset(dst, 0, size);      /* Black */
}

/* ------------------------------------------------------------ motion sensor */

static _Atomic int s_tilt_x, s_tilt_y;     /* thousandths */
static atomic_bool s_shaken, s_moved;
static _Atomic int s_gravity_x, s_gravity_y, s_face_z;  /* thousandths, along the screen */
static _Atomic int s_raw_x, s_raw_y, s_raw_z;            /* thousandths, as the chip says: for the log */
static atomic_bool s_in_hand;
static atomic_bool s_asleep;               /* the screen is off: read the sensor less often */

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
        vTaskDelete(NULL);
        return;
    }
    motion_init(&motion);
    ESP_LOGI(TAG, "Motion sensor started");

    int64_t last = esp_timer_get_time();
    int failures = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(s_asleep ? MOTION_READ_ASLEEP_MS : MOTION_READ_AWAKE_MS));
        float x, y, z;
        if (qmi8658_read_accel(&imu, &x, &y, &z) != ESP_OK) {
            if (++failures == 100) {
                ESP_LOGW(TAG, "Motion sensor stopped answering");
                s_tilt_x = 0;
                s_tilt_y = 0;
                s_gravity_x = 0;
                s_gravity_y = 0;
                s_in_hand = false;
                s_face_z = 0;
            }
            if (failures >= 100) vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        failures = 0;
        const int64_t now = esp_timer_get_time();
        const float dt = (float)(now - last) / 1e6f;
        last = now;
        if (motion_feed(&motion, x / 1000, y / 1000, z / 1000, dt)) s_shaken = true;
        if (motion.moving) s_moved = true;
        s_tilt_x = (int)(motion.tilt_x * 1000);
        s_tilt_y = (int)(motion.tilt_y * 1000);
        s_gravity_x = (int)(motion.gravity_x * 1000);
        s_gravity_y = (int)(motion.gravity_y * 1000);
        s_in_hand = motion.in_hand;
        s_raw_x = (int)x;
        s_raw_y = (int)y;
        s_raw_z = (int)z;
        s_face_z = (int)(motion.face_z * 1000);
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
    in->button = gpio_get_level(SIDE_BUTTON) == 0;
    in->power_button = gpio_get_level(POWER_BUTTON) == 1;
    in->seconds = (double)esp_timer_get_time() / 1e6;
    in->gravity_x = (float)s_gravity_x / 1000;
    in->gravity_y = (float)s_gravity_y / 1000;
    in->in_hand = s_in_hand;
    in->face_z = (float)s_face_z / 1000;
    const unsigned power = atomic_load(&s_power);
    in->battery = (int)(power & 0xff) - 1;
    in->charge = power >> 8;
    in->has_battery = true;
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

static void battery_look(void)
{
    uint8_t status = 0, charger = 0, percent = 0;
    if (!s_axp) return;
    const bool ok = axp_read(AXP2101_STATUS1, &status) && axp_read(AXP2101_STATUS2, &charger)
                    && axp_read(AXP2101_PERCENT, &percent);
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

static uint16_t *strip_take(void)
{
    if (xSemaphoreTake(s_strips_free, pdMS_TO_TICKS(1000)) != pdTRUE) {
        ESP_LOGE(TAG, "The screen did not finish a piece");
        return NULL;        /* the panel may still be reading the next one */
    }
    uint16_t *strip = s_strip[s_strip_next];
    s_strip_next = (s_strip_next + 1) % STRIPS;
    return strip;
}

/* One SPI transfer carries 32 KB. A bigger strip would be split, and a failure part way through
 * would leave the panel reading a buffer that had been given back. */
_Static_assert(SCREEN_PX * STRIP_LINES * sizeof(uint16_t) <= 32768, "a strip must go out in one transfer");

static bool strip_send(int x0, int y0, int x1, int y1, uint16_t *px)
{
    const esp_err_t err = esp_lcd_panel_draw_bitmap(s_panel, x0, y0, x1, y1, px);
    if (err == ESP_OK) return true;
    ESP_LOGW(TAG, "A piece of the picture did not go out: %s", esp_err_to_name(err));
    s_strip_next = (s_strip_next + STRIPS - 1) % STRIPS;    /* it is the next free one again */
    xSemaphoreGive(s_strips_free);
    return false;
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
static bool panel_command(panel_cmd_t cmd)
{
    if (cmd == PANEL_SLEEP) {
        const bool off = panel_sent("off", esp_lcd_panel_disp_on_off(s_panel, false));
        const bool in = panel_send(LCD_CMD_SLPIN);
        s_asleep = true;
        net_sleep(true);
        return off && in;
    }
    if (cmd == PANEL_SLEEP_OUT) {
        if (!panel_send(LCD_CMD_SLPOUT)) return false;
        s_asleep = false;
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
static uint8_t s_saved_scene, s_saved_color;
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
        ESP_LOGE(TAG, "Settings not available (%s): scene and colour will not be kept", esp_err_to_name(err));
        return;
    }
    s_nvs_ok = true;
    nvs_get_u8(s_nvs, "scene", &s_saved_scene);   /* left at 0 if never saved */
    nvs_get_u8(s_nvs, "color", &s_saved_color);
    nvs_get_u32(s_nvs, "best", &s_saved_best);
}

static bool best_save(uint32_t best)
{
    if (!s_nvs_ok) return false;
    if (nvs_set_u32(s_nvs, "best", best) != ESP_OK || nvs_commit(s_nvs) != ESP_OK) {
        ESP_LOGW(TAG, "Could not save the best score");
        return false;
    }
    s_saved_best = best;
    return true;
}

static void settings_save(uint8_t scene, uint8_t color)
{
    if (!s_nvs_ok) return;
    if (nvs_set_u8(s_nvs, "scene", scene) == ESP_OK && nvs_set_u8(s_nvs, "color", color) == ESP_OK
        && nvs_commit(s_nvs) == ESP_OK) {
        s_saved_scene = scene;
        s_saved_color = color;
    } else {
        ESP_LOGW(TAG, "Could not save the scene and colour");
    }
}

/* the apps: controls, track, and which way is up */
static kept_t s_kept;
static bool s_kept_held, s_level_held;     /* a record may be there that did not read: never written over */

/* True unless the record is there and could not be read; *size is 0 when there is none to use.
   A larger record than this version's (INVALID_LENGTH, as after going back a version) is another
   version's, not a failed read: defaults are used and it is written over, or nothing would be saved
   on that board again. */
static bool record_read(const char *name, void *out, size_t *size)
{
    const esp_err_t err = s_nvs_ok ? nvs_get_blob(s_nvs, name, out, size) : ESP_ERR_NVS_NOT_FOUND;
    if (err == ESP_OK) return true;
    *size = 0;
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
    if (nvs_set_blob(s_nvs, "apps", k, sizeof *k) != ESP_OK || nvs_commit(s_nvs) != ESP_OK) {
        ESP_LOGW(TAG, "Could not save the apps' settings");
        return false;
    }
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
    if (nvs_set_blob(s_nvs, "level", k, sizeof *k) != ESP_OK || nvs_commit(s_nvs) != ESP_OK) {
        ESP_LOGW(TAG, "Could not save the level");
        return false;
    }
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
    esp_err_t err = nvs_set_blob(s_nvs, "ink", packed, size);
    if (err == ESP_OK) err = nvs_commit(s_nvs);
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

    esp_lcd_touch_handle_t touch = NULL;
    esp_err_t err = bsp_touch_new(&cfg, &touch);
    if (err == ESP_OK && touch) {
        const esp_lv_adapter_touch_config_t touch_cfg = ESP_LV_ADAPTER_TOUCH_DEFAULT_CONFIG(disp, touch);
        if (!esp_lv_adapter_register_touch(&touch_cfg)) ESP_LOGE(TAG, "Touch could not be added");
    } else {
        ESP_LOGE(TAG, "Touch chip did not start (%s): the screen runs without it", esp_err_to_name(err));
    }

    if (esp_lv_adapter_start() != ESP_OK) return NULL;
    return disp;
}

/* ------------------------------------------------------------ start */

void app_main(void)
{
    static world_t world;
    static render_t render;
    static screen_t screen;

    settings_load();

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

    songfiles_start();      /* before the saved track is restored */
    world_init(&world, (scene_t)s_saved_scene, s_saved_color, esp_random());
    world.game.best = (int)s_saved_best;
    linkview_t *const linked = heap_caps_calloc(1, sizeof *linked, MALLOC_CAP_SPIRAM);   /* copied each frame */
    link_net_start();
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
    else if (ink) ESP_LOGW(TAG, "Drawings will not be saved until a restart: low memory, or the saved one did not load");
    render_init(&render, NULL, bg, load_scene);    /* no whole picture is kept: strips are painted */
    button_start();
    battery_start();
    battery_look();

    /* The screen task may still be drawing LVGL's one black screen, which in two-line pieces can
       take over 0.1 s: waited for without a limit, so that nothing is logged as a failure. */
    bsp_display_lock((uint32_t)-1);
    static const screen_board_t board = { .input = read_inputs, .brightness = set_light, .panel = panel_command,
                                          .note = say, .micros = esp_timer_get_time,
                                          .strip = strip_take, .send = strip_send };
    if (!strips_start(disp)) {
        ESP_LOGE(TAG, "Screen did not start");
        bsp_display_unlock();
        return;
    }
    screen_start(&screen, lv_screen_active(), &world, &render, &board);
#if BRICK_MEASURE
    measure_start(&screen, s_panel);
#endif
    bsp_display_unlock();
    audio_start();      /* after the screen: they share the control wires, and the volume is restored by now */

    if (xTaskCreate(motion_task, "motion", 4096, NULL, 5, NULL) != pdPASS)
        ESP_LOGE(TAG, "Motion task did not start: no tilt or shake");
    net_start();

    /* This task now only saves changes and reports how things are running. */
    int64_t reported = esp_timer_get_time();
    uint8_t want_scene = (uint8_t)world.scene, want_color = (uint8_t)world.own_color;
    int64_t changed = reported;
    int64_t best_retry_at = 0;
    kept_t want_rest = s_kept;
    int64_t kept_changed = reported, kept_retry_at = 0, battery_at = reported;
    level_kept_t want_level = s_level;
    int64_t level_changed = reported, level_retry_at = 0;
    ink_keep.taken = world.app.ink.edits;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(250));
        const int64_t now = esp_timer_get_time();
#if BRICK_MEASURE
        if (measure_running()) {    /* nothing is saved while it plays */
            reported = now;
            continue;
        }
#endif

        netview_t net;
        net_status(&net);
        if (bsp_display_lock(100) != ESP_OK) continue;
        world_set_net(&world, &net);
        const unsigned asked = world_take_net_request(&world);
        if (linked && link_net_view(linked)) world_set_link(&world, linked);
        unsigned front = 0;
        const unsigned link_asked = world_take_link_request(&world, &front);
        /* the device's own colour is kept, not that of the Brick being shown */
        const uint8_t scene = (uint8_t)world.scene, color = (uint8_t)world.own_color;
        const uint32_t best = (uint32_t)world.game.best;
        const bool round_over = !world.game.run;
        uint32_t frames = 0, updates = 0, worst = 0;
        const bool report = now - reported >= 5000000;
        const char *screen_state = power_name(&screen.power);
        if (report) screen_take_stats(&screen, &frames, &updates, &worst);
        kept_t kept;
        world_keep(&world, &kept);
        level_kept_t level;
        world_keep_level(&world, &level);
        /* the drawing is saved on leaving it: the page as it was left, packed while nothing can change it */
        const bool ink_fits = !ink_can_keep || ink_take(&ink_keep, &world.app.ink, INK_SAVED_MAX);
        bsp_display_unlock();
        net_request(asked);
        link_net_request(link_asked, front);
        /* nothing is sent while the screen sleeps */
        link_net_online(!s_asleep && net.link == LINK_ON && net.time_known);

        if (!ink_fits) ESP_LOGW(TAG, "The drawing is too busy to keep: the one saved before stays");
        if (ink_write_due(&ink_keep, now)) ink_wrote(&ink_keep, ink_save(ink_keep.held, ink_keep.len), now);
        if (now - battery_at >= 2000000) {
            battery_look();
            battery_at = now;
        }

        /* saved once it has stayed put for a moment */
        if (memcmp(&kept, &want_rest, sizeof kept)) {
            want_rest = kept;
            kept_changed = now;
        }
        if (!s_kept_held && memcmp(&kept, &s_kept, sizeof kept) && now - kept_changed > 1500000 && now >= kept_retry_at
            && !kept_save(&kept))
            kept_retry_at = now + 10000000;
        if (memcmp(&level, &want_level, sizeof level)) {
            want_level = level;
            level_changed = now;
        }
        if (!s_level_held && memcmp(&level, &s_level, sizeof level) && now - level_changed > 1500000 && now >= level_retry_at
            && !level_save(&level))
            level_retry_at = now + 10000000;

        /* save once the choice has stayed put for a moment, to spare the flash */
        if (scene != want_scene || color != want_color) {
            want_scene = scene;
            want_color = color;
            changed = now;
        } else if ((scene != s_saved_scene || color != s_saved_color) && now - changed > 1500000) {
            settings_save(scene, color);
            changed = now;
        }

        /* a failed save is tried again, but not on every pass */
        if (round_over && best > s_saved_best && now >= best_retry_at && !best_save(best))
            best_retry_at = now + 10000000;

        if (report) {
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
                     screen_state, world_view_name(world.view), wifi, (double)((float)frames / seconds), (double)((float)updates / seconds), (unsigned)worst,
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)s_stack_spare,
                     audio_ready() ? "ready" : "off", audio_stack_spare());
            reported = now;
        }
    }
}
