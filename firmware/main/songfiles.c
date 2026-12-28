#include "songfiles.h"
#include "sleeper.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "audio.h"
#include "pack.h"
#include "player.h"
#include "sound.h"

static const char *TAG = "songs";

#define RING_SAMPLES 32768          /* 0.74 s at 44.1 kHz, in PSRAM */
#define TASK_STACK 8192
#define TASK_PRIORITY 4             /* below the screen (6): the ring is deep enough to wait */
#define IDLE_MS 10
#define IDLE_ASLEEP_MS 200      /* the chip may sleep: no song is playing */

static const esp_partition_t *s_part;
static player_t *s_player;
static atomic_uint s_frames, s_us, s_stack_spare;

/*
 * Plain reads in small pieces, not a memory map: the partition lies above 16 MB, where this chip can
 * only map quad flash with an experimental bootloader option. Each piece stops the flash cache
 * briefly; a playing song needs about seven a second.
 */
static bool flash_read(void *ctx, uint32_t at, void *dst, uint32_t len)
{
    (void)ctx;
    static uint8_t bounce[1024];    /* internal memory, so the driver takes none of its own */
    uint8_t *out = dst;
    while (len) {
        const uint32_t n = len < sizeof bounce ? len : sizeof bounce;
        const esp_err_t err = esp_partition_read(s_part, at, bounce, n);
        if (err != ESP_OK) {
            /* told apart from an empty partition: this would be the chip or the driver */
            ESP_LOGE(TAG, "Flash read at 0x%x failed: %s", (unsigned)(s_part->address + at), esp_err_to_name(err));
            return false;
        }
        memcpy(out, bounce, n);
        at += n;
        out += n;
        len -= n;
    }
    return true;
}

static void skipped(int song, const char *why)
{
    ESP_LOGW(TAG, "Song %d skipped: it %s", song + 1, why);
}

static void decode_task(void *arg)
{
    (void)arg;
    unsigned pieces = 0;
    for (;;) {
        const int64_t before = esp_timer_get_time();
        const player_work_t did = player_step(s_player);
        if (did == PLAYER_DECODED) {
            atomic_fetch_add(&s_us, (unsigned)(esp_timer_get_time() - before));
            atomic_fetch_add(&s_frames, 1);
        }
        s_stack_spare = (unsigned)uxTaskGetStackHighWaterMark(NULL);
        if (did == PLAYER_IDLE) vTaskDelay(pdMS_TO_TICKS(sleeper_sleepy() ? IDLE_ASLEEP_MS : IDLE_MS));
        else if (++pieces % 8 == 0) vTaskDelay(1);     /* let others in while checking or filling up */
    }
}

void songfiles_start(void)
{
    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "storage");
    if (!s_part) return;

    pack_t *pack = heap_caps_malloc(sizeof *pack, MALLOC_CAP_SPIRAM);
    if (!pack) return;
    if (!pack_open(pack, flash_read, NULL, s_part->size)) {
        ESP_LOGI(TAG, "No songs loaded: the three tunes play");
        free(pack);
        return;
    }
    if (pack->dropped) ESP_LOGW(TAG, "%d entries of the song table were left out", pack->dropped);

    int16_t *ring = heap_caps_malloc(RING_SAMPLES * sizeof *ring, MALLOC_CAP_SPIRAM);
    void *memory = heap_caps_malloc(player_size(), MALLOC_CAP_SPIRAM);
    if (!ring || !memory) {
        ESP_LOGE(TAG, "Not enough memory for the songs: the three tunes play");
        free(ring);
        free(memory);
        free(pack);
        return;
    }
    const library_t lib = pack_library(pack);
    s_player = player_init(memory, &lib, SOUND_RATE, skipped);
    sound_set_songs(lib.count, lib.title, lib.ctx, ring, RING_SAMPLES);
    if (xTaskCreate(decode_task, "songs", TASK_STACK, NULL, TASK_PRIORITY, NULL) != pdPASS) {
        ESP_LOGE(TAG, "The decoding task did not start: the three tunes play");
        sound_set_songs(0, NULL, NULL, NULL, 0);    /* the sound is not running yet */
        s_player = NULL;
        free(ring);
        free(memory);
        free(pack);
        return;
    }
    ESP_LOGI(TAG, "%d songs loaded", lib.count);
}

void songfiles_stats(uint32_t *frames, uint32_t *us_per_frame)
{
    const uint32_t n = atomic_exchange(&s_frames, 0), us = atomic_exchange(&s_us, 0);
    *frames = n;
    *us_per_frame = n ? us / n : 0;
}

unsigned songfiles_stack_spare(void) { return s_stack_spare; }
