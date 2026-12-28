#include "audio.h"

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "driver/i2s_common.h"
#include "driver/i2c_master.h"
#include "es7210_adc.h"
#include "es8311_codec.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "sleeper.h"
#include "sound.h"
#include "memwatch.h"

static const char *TAG = "audio";

/* make_songs.py makes the songs at 44.1 kHz, so nothing changes rate on the board. The board package's
   own 22,050 Hz would dull real music; the codec has a clock setting for 44.1 kHz. */
#define RATE SOUND_RATE
#define BLOCK 512           /* samples per write, 11.6 ms */
#define LEAD_BLOCKS 3       /* 32 ms of nothing while the amplifier wakes */
#define AMP_OFF_AFTER (3 * RATE)
#define IDLE_POLL_MS 10
#define REST_POLL_MS 100            /* closed: sound only comes with the screen, or waits this long */
#define REOPEN_TRIES 50             /* of a speaker that does not come back, one every REST_POLL_MS */
/* The codec's own level, 0 to 100 (85 is about -7 dB). Not heard on a real board yet: change it here. */
#define CODEC_VOLUME 85
#define TASK_STACK 6144      /* 6 KB until the board has shown how much the codec set-up uses */
#define TASK_PRIORITY 7     /* above the drawing task (6), so the speaker is fed while the screen draws */
#define ES8311_I2C_ADDRESS (ES8311_CODEC_DEFAULT_ADDR >> 1)
#define ES7210_I2C_ADDRESS (ES7210_CODEC_DEFAULT_ADDR >> 1)

static int16_t s_block[BLOCK];          /* internal memory, taken once */
static atomic_bool s_ready;
static atomic_uint s_stack_spare;
static atomic_bool s_park, s_parked;
static atomic_bool s_rest;
static TaskHandle_t s_task;                 /* told when it is wanted, so that it need not look often */

static void tell(void)
{
    if (s_task) xTaskNotifyGive(s_task);
}

/*
 * The board package opens both directions of the sound link at start and keeps the handles to
 * itself. A link that is on keeps the chip from sleeping, so the listening one is noted here as it
 * is made (main/CMakeLists.txt passes the call through) and switched off for the first rest. The
 * microphones themselves are not touched.
 */
esp_err_t __real_i2s_new_channel(const i2s_chan_config_t *cfg, i2s_chan_handle_t *tx, i2s_chan_handle_t *rx);
esp_err_t __wrap_i2s_new_channel(const i2s_chan_config_t *cfg, i2s_chan_handle_t *tx, i2s_chan_handle_t *rx);
static i2s_chan_handle_t s_hear;

esp_err_t __wrap_i2s_new_channel(const i2s_chan_config_t *cfg, i2s_chan_handle_t *tx, i2s_chan_handle_t *rx)
{
    const esp_err_t err = __real_i2s_new_channel(cfg, tx, rx);
    if (err == ESP_OK && rx) s_hear = *rx;
    return err;
}

static void amp(bool on)
{
    gpio_set_level(BSP_POWER_AMP_IO, on);
}

/*
 * The microphones' chip (ES7210) keeps its state over a restart of the processor, so it is put to
 * rest at every start, with what the codec library writes to stop it (es7210_stop). Listening
 * sets it up again from a reset of its own.
 */
static void mics_rest(void)
{
    static const uint8_t rest[][2] = {
        { 0x47, 0xff }, { 0x48, 0xff }, { 0x49, 0xff }, { 0x4A, 0xff }, { 0x4B, 0xff }, { 0x4C, 0xff },
        { 0x40, 0xc0 }, { 0x01, 0x7f }, { 0x06, 0x07 },
    };
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = ES7210_I2C_ADDRESS, .scl_speed_hz = 100000,
    };
    i2c_master_dev_handle_t chip;
    if (i2c_master_bus_add_device(bsp_i2c_get_handle(), &cfg, &chip) != ESP_OK) return;
    bool ok = true;
    for (unsigned i = 0; ok && i < sizeof rest / sizeof *rest; i++)
        ok = i2c_master_transmit(chip, rest[i], 2, 100) == ESP_OK;
    if (!ok) ESP_LOGW(TAG, "The microphones' chip did not take its rest");
    i2c_master_bus_rm_device(chip);
}

static esp_codec_dev_handle_t speaker_start(void)
{
    /* The board package stops the whole program if the codec does not answer, so ask first. */
    if (i2c_master_probe(bsp_i2c_get_handle(), ES8311_I2C_ADDRESS, 100) != ESP_OK) {
        ESP_LOGE(TAG, "Speaker codec does not answer: no sound");
        return NULL;
    }
    esp_codec_dev_handle_t dev = bsp_audio_codec_speaker_init();
    if (!dev) return NULL;

    /* Opening the codec switches the amplifier on while it is still settling. Hold the pin low through that. */
    gpio_hold_en(BSP_POWER_AMP_IO);
    esp_codec_dev_sample_info_t fs = { .bits_per_sample = 16, .channel = 1, .sample_rate = RATE };
    const int err = esp_codec_dev_open(dev, &fs);
    amp(false);
    gpio_hold_dis(BSP_POWER_AMP_IO);
    if (err != ESP_CODEC_DEV_OK || esp_codec_dev_set_out_vol(dev, CODEC_VOLUME) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Speaker did not start: no sound");
        amp(false);
        return NULL;
    }
    return dev;
}

/* Opening the codec switches the amplifier on while it is still settling: the pin is held low. */
static bool speaker_open(esp_codec_dev_handle_t dev)
{
    esp_codec_dev_sample_info_t fs = { .bits_per_sample = 16, .channel = 1, .sample_rate = RATE };
    gpio_hold_en(BSP_POWER_AMP_IO);
    const bool back = esp_codec_dev_open(dev, &fs) == ESP_CODEC_DEV_OK
                      && esp_codec_dev_set_out_vol(dev, CODEC_VOLUME) == ESP_CODEC_DEV_OK;
    amp(false);
    gpio_hold_dis(BSP_POWER_AMP_IO);
    if (!back) ESP_LOGE(TAG, "Speaker did not come back");
    return back;
}

static void audio_task(void *arg)
{
    (void)arg;
    mics_rest();
    esp_codec_dev_handle_t dev = speaker_start();
    if (!dev) {
        vTaskSuspend(NULL);     /* stays: tell() still has its handle */
        return;
    }
    s_ready = true;
    ESP_LOGI(TAG, "Speaker started, internal free %u, lowest %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)memwatch_lowest());

    bool amp_on = false, resting = false;
    int silent = 0, failures = 0;
    for (;;) {
        s_stack_spare = (unsigned)uxTaskGetStackHighWaterMark(NULL);
        if (atomic_load(&s_park)) {
            amp(false);
            amp_on = false;
            esp_codec_dev_close(dev);
            s_parked = true;
            while (atomic_load(&s_park)) vTaskDelay(pdMS_TO_TICKS(IDLE_POLL_MS));
            resting = !speaker_open(dev);       /* not back: closed below, and tried again */
            if (resting) esp_codec_dev_close(dev);
            s_parked = false;
            continue;
        }
        const bool busy = sound_busy();
        if (resting && (busy || !atomic_load(&s_rest))) {
            resting = !speaker_open(dev);
            if (resting) {
                /* nothing is taken from the mixer for a speaker that is not there */
                esp_codec_dev_close(dev);
                if (++failures >= REOPEN_TRIES) break;
                vTaskDelay(pdMS_TO_TICKS(REST_POLL_MS));
                continue;
            }
            failures = 0;
        }
        if (!amp_on && !busy) {
            if (!resting && atomic_load(&s_rest)) {
                esp_codec_dev_close(dev);
                /* refused, with a line in the log, when the microphones have closed it already */
                if (s_hear) i2s_channel_disable(s_hear);
                resting = true;
            }
            if (resting) ulTaskNotifyTake(pdTRUE, sleeper_sleepy() ? sleeper_beat(NAP_BEAT_MS)
                                                                   : pdMS_TO_TICKS(REST_POLL_MS));
            else vTaskDelay(pdMS_TO_TICKS(IDLE_POLL_MS));
            continue;
        }
        sound_render(s_block, BLOCK, RATE);
        bool loud = false;
        for (int i = 0; i < BLOCK && !loud; i++) loud = s_block[i] != 0;

        /* a quiet stretch in a song does not switch the amplifier off and on again */
        if (!loud && amp_on && music_playing() && sound_volume() > 0) silent = 0;
        if (loud) {
            silent = 0;
            if (!amp_on) {
                static int16_t nothing[BLOCK];
                amp(true);
                amp_on = true;
                for (int i = 0; i < LEAD_BLOCKS; i++) esp_codec_dev_write(dev, nothing, sizeof nothing);
            }
        } else if (silent < AMP_OFF_AFTER) {
            silent += BLOCK;
        }
        const int err = esp_codec_dev_write(dev, s_block, sizeof s_block);     /* waits for room: this sets the pace */
        if (amp_on && silent >= AMP_OFF_AFTER) {
            amp(false);
            amp_on = false;
        }

        if (err == ESP_CODEC_DEV_OK) {
            failures = 0;
        } else {
            vTaskDelay(pdMS_TO_TICKS(IDLE_POLL_MS));
            if (++failures >= 100) break;
        }
    }
    ESP_LOGE(TAG, "Speaker stopped taking sound");
    amp(false);
    s_ready = false;        /* last: from here on nothing takes from the mixer */
    vTaskSuspend(NULL);     /* not deleted: tell() still has its handle */
}

void audio_start(void)
{
    static bool started;
    if (started) return;
    started = true;
    if (xTaskCreate(audio_task, "audio", TASK_STACK, NULL, TASK_PRIORITY, &s_task) != pdPASS)
        ESP_LOGE(TAG, "Audio task did not start: no sound");
}

bool audio_ready(void) { return s_ready; }

bool audio_park(void)
{
    if (!s_ready) return false;
    atomic_store(&s_park, true);
    tell();
    for (int i = 0; i < 100 && !atomic_load(&s_parked); i++) vTaskDelay(pdMS_TO_TICKS(IDLE_POLL_MS));
    if (atomic_load(&s_parked)) return true;
    atomic_store(&s_park, false);
    return false;
}

void audio_unpark(void)
{
    atomic_store(&s_park, false);
    for (int i = 0; i < 100 && atomic_load(&s_parked); i++) vTaskDelay(pdMS_TO_TICKS(IDLE_POLL_MS));
}

void audio_rest(bool rest)
{
    atomic_store(&s_rest, rest);
    if (!rest) tell();
}

unsigned audio_stack_spare(void) { return s_stack_spare; }
