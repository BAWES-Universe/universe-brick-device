/*
 * The board's voice. The microphones are powered only while the side button is held. What is said is
 * kept in slow memory, never on flash, and wiped as soon as the link has its copy; the answer's sound
 * is wiped once played. Nothing about either goes to the log but sizes and memory.
 */
#include "talk_board.h"

#include <math.h>
#include <stdatomic.h>
#include <string.h>

#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "es7210_adc.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "answer.h"
#include "audio.h"
#include "link_net.h"
#include "sound.h"
#include "voice.h"
#include "memwatch.h"

static const char *TAG = "voice";

#define FILE_CAP (256 * 1024)       /* over twice what the longest recording makes */
#define SOUND_CAP LINK_NET_SOUND_CAP
#define RING 32768                  /* of the speaker's samples: three quarters of a second */
#define EFFORT 3
#define GAIN_DB 30.0f
#define STACK (32 * 1024)           /* slow memory; the encoder was seen to use 24 KB */
#define PRIORITY 6
#define FADE_MS 150                 /* the music is gone before the speaker is closed (HUSH_S) */
#define QUIET_DB -50.0f             /* the bars are flat at this, */
#define LOUD_DB -12.0f              /* and full at this */
#define MP3_BYTES_PER_S 6000        /* for showing an answer that cannot be heard: 48 kbit/s */
#define ES7210_I2C_ADDRESS (ES7210_CODEC_DEFAULT_ADDR >> 1)

static QueueHandle_t s_queue;
static atomic_bool s_open;
/* told to the screens; see publish order in listen() */
static atomic_uint s_take, s_mic, s_level, s_taken, s_turn, s_played, s_progress, s_voice;
static talkview_t *s_view;                  /* the drawing task's copy */

/* all below is the voice task's */
static esp_codec_dev_handle_t s_mic_dev;
static void *s_state;                       /* the recorder's */
static uint8_t *s_file;
static int16_t *s_block;
static voice_t *s_recorder;
static bool s_listening;
static int s_failed_reads;

static uint8_t *s_sound;                    /* the answer's MP3 */
static size_t s_sound_len;
static int16_t *s_ring;
static void *s_answer_mem;
static answer_t *s_answer;
static bool s_playing;
static bool s_ring_owed;    /* the ring is not wiped yet: the mixer was still in it */
static int64_t s_since;                     /* with no speaker, when "playing" began */

static void memory(const char *when)
{
    ESP_LOGI(TAG, "%s: internal free %u, lowest %u, stack spare %u", when,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)memwatch_lowest(),
             (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

/* ------------------------------------------------------------ listening */

static esp_codec_dev_handle_t mic(void)
{
    if (s_mic_dev) return s_mic_dev;
    /* the board package stops the whole program if the chip does not answer, so ask first */
    if (i2c_master_probe(bsp_i2c_get_handle(), ES7210_I2C_ADDRESS, 100) != ESP_OK) return NULL;
    s_mic_dev = bsp_audio_codec_microphone_init();
    return s_mic_dev;
}

static void wipe_recording(void)
{
    memset(s_file, 0, FILE_CAP);
    memset(s_state, 0, voice_size());
    memset(s_block, 0, VOICE_FRAME * sizeof *s_block);
    s_recorder = NULL;
}

/* the speaker has the sound wires again, and what was playing comes back */
static void speaker_back(void)
{
    audio_unpark();
    sound_hush(false);
}

static void mic_off(void)
{
    if (!s_listening) return;
    esp_codec_dev_close(s_mic_dev);             /* the microphones are off again */
    s_listening = false;
    atomic_store(&s_level, 0);
    atomic_store(&s_mic, TALKMIC_OFF);
    speaker_back();
}

static void drop(void)
{
    mic_off();
    if (s_recorder) wipe_recording();
}

static void listen(unsigned take)
{
    drop();
    /* what became of it is cleared before the take says which hold that is about */
    atomic_store(&s_taken, TALKTAKE_WAIT);
    atomic_store(&s_mic, TALKMIC_OFF);
    atomic_store(&s_take, take);

    const bool sounding = sound_busy();     /* nothing to fade: the microphones start at once */
    sound_hush(true);
    if (sounding) vTaskDelay(pdMS_TO_TICKS(FADE_MS));
    if (audio_ready() && !audio_park()) {
        ESP_LOGE(TAG, "the speaker did not let go");
        sound_hush(false);
        atomic_store(&s_mic, TALKMIC_FAILED);
        return;
    }
    esp_codec_dev_sample_info_t fs = { .bits_per_sample = 16, .channel = 1, .sample_rate = VOICE_RATE };
    if (!mic() || esp_codec_dev_open(s_mic_dev, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "microphone did not start");
        speaker_back();
        atomic_store(&s_mic, TALKMIC_FAILED);
        return;
    }
    s_listening = true;
    s_failed_reads = 0;
    esp_codec_dev_set_in_gain(s_mic_dev, GAIN_DB);
    s_recorder = voice_begin(s_state, s_file, FILE_CAP, EFFORT);
    if (!s_recorder) {
        ESP_LOGE(TAG, "the recorder did not start");
        mic_off();
        atomic_store(&s_mic, TALKMIC_FAILED);
        return;
    }
    atomic_store(&s_mic, TALKMIC_ON);
}

/* a fiftieth of a second more */
static void hear(void)
{
    if (esp_codec_dev_read(s_mic_dev, s_block, VOICE_FRAME * sizeof *s_block) != ESP_CODEC_DEV_OK) {
        if (++s_failed_reads > 25) {
            ESP_LOGE(TAG, "the microphone stopped");
            drop();
            atomic_store(&s_mic, TALKMIC_FAILED);
        } else {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        return;
    }
    s_failed_reads = 0;         /* only failures in a row count */
    float squares = 0;
    for (int i = 0; i < VOICE_FRAME; i++) squares += (float)s_block[i] * (float)s_block[i];
    const float rms = sqrtf(squares / VOICE_FRAME);
    const float db = rms > 1 ? 20 * log10f(rms / 32768) : -96;
    const float loud = (db - QUIET_DB) / (LOUD_DB - QUIET_DB);
    atomic_store(&s_level, loud <= 0 ? 0u : loud >= 1 ? 255u : (unsigned)(loud * 255));
    voice_feed(s_recorder, s_block, VOICE_FRAME);       /* a full file keeps what it has */
}

static void send(void)
{
    if (!s_listening) {
        atomic_store(&s_taken, TALKTAKE_LOST);
        return;
    }
    mic_off();
    const uint32_t samples = voice_samples(s_recorder);
    const size_t bytes = voice_end(s_recorder);
    if (!bytes || !samples) {
        atomic_store(&s_taken, TALKTAKE_NOTHING);
    } else {
        const uint16_t id = link_net_talk(s_file, bytes, (samples + VOICE_RATE - 1) / VOICE_RATE);
        ESP_LOGI(TAG, "%u.%u s, %u bytes%s", (unsigned)(samples / VOICE_RATE),
                 (unsigned)(samples % VOICE_RATE * 10 / VOICE_RATE), (unsigned)bytes, id ? "" : ", not taken");
        atomic_store(&s_turn, id);
        atomic_store(&s_taken, id ? TALKTAKE_SENT : TALKTAKE_LOST);
    }
    wipe_recording();
    memory("recorded");
}

/* ------------------------------------------------------------ the answer */

/* Until the mixer is done with the ring, it is owed: asked again while the task has nothing else. */
static void wipe_ring(void)
{
    if (!audio_ready()) sound_say_drop();       /* nothing is left to finish it */
    s_ring_owed = sound_say_active();
    if (s_ring && !s_ring_owed) memset(s_ring, 0, RING * sizeof *s_ring);
}

static void wipe_answer(void)
{
    if (s_sound_len) memset(s_sound, 0, s_sound_len);
    s_sound_len = 0;
    if (s_answer_mem) memset(s_answer_mem, 0, answer_size());
    s_answer = NULL;
    /* the ring too, once the mixer is done with it */
    for (int i = 0; i < 20 && sound_say_active() && audio_ready(); i++) vTaskDelay(pdMS_TO_TICKS(5));
    wipe_ring();
}

static void quiet(void)
{
    if (!s_playing) return;
    s_playing = false;
    sound_say_stop();
    atomic_store(&s_voice, 0);
    wipe_answer();
}

static void played(unsigned turn)
{
    s_playing = false;
    atomic_store(&s_voice, 0);
    atomic_store(&s_played, turn);
    wipe_answer();
}

static void play(void)
{
    const unsigned turn = atomic_load(&s_turn);
    atomic_store(&s_progress, 0);
    s_sound_len = link_net_talk_sound((uint16_t)turn, s_sound, SOUND_CAP);
    if (!s_sound_len) {
        played(turn);
        return;
    }
    s_since = esp_timer_get_time();
    s_playing = true;
    s_ring_owed = false;        /* the ring is this answer's now, wiped when it ends */
    if (!audio_ready()) return;                 /* shown for as long as it would have taken */
    for (int i = 0; i < 10 && !s_answer; i++) {
        s_answer = answer_begin(s_answer_mem, s_sound, s_sound_len, SOUND_RATE);
        if (!s_answer) vTaskDelay(pdMS_TO_TICKS(10));    /* the one before is still being cut */
    }
    if (!s_answer) {
        ESP_LOGW(TAG, "the answer's sound did not start");
        played(turn);
    }
}

static void speak(void)
{
    const unsigned turn = atomic_load(&s_turn);
    if (!s_answer) {
        const int64_t whole = (int64_t)s_sound_len * 1000000 / MP3_BYTES_PER_S, gone = esp_timer_get_time() - s_since;
        if (gone >= whole) played(turn);
        else atomic_store(&s_progress, (unsigned)(gone * 1000 / whole));
        return;
    }
    if (!audio_ready()) {
        ESP_LOGW(TAG, "the speaker stopped during the answer");
        played(turn);
        return;
    }
    const bool more = answer_step(s_answer);
    atomic_store(&s_progress, answer_progress(s_answer));
    atomic_store(&s_voice, (unsigned)(sound_say_level() * 255));
    if (!more && !sound_say_active()) {
        memory("answered");
        played(turn);
    }
}

/* ------------------------------------------------------------ the task */

static bool get_memory(void)
{
    if (s_ring) return true;
    s_state = heap_caps_aligned_alloc(16, voice_size(), MALLOC_CAP_SPIRAM);
    s_file = heap_caps_malloc(FILE_CAP, MALLOC_CAP_SPIRAM);
    s_block = heap_caps_malloc(VOICE_FRAME * sizeof *s_block, MALLOC_CAP_SPIRAM);
    s_sound = heap_caps_malloc(SOUND_CAP, MALLOC_CAP_SPIRAM);
    s_answer_mem = heap_caps_aligned_alloc(16, answer_size(), MALLOC_CAP_SPIRAM);
    int16_t *ring = heap_caps_calloc(RING, sizeof *ring, MALLOC_CAP_SPIRAM);
    if (!s_state || !s_file || !s_block || !s_sound || !s_answer_mem || !ring) {
        heap_caps_free(s_state);
        heap_caps_free(s_file);
        heap_caps_free(s_block);
        heap_caps_free(s_sound);
        heap_caps_free(s_answer_mem);
        heap_caps_free(ring);
        s_state = s_answer_mem = NULL;
        s_file = s_sound = NULL;
        s_block = NULL;
        ESP_LOGE(TAG, "not enough memory");
        return false;
    }
    sound_say_set(ring, RING);
    s_ring = ring;
    return true;
}

static void obey(const talkask_t *a)
{
    if (a->bits & TALKDO_QUIET) quiet();
    if (a->bits & TALKDO_DROP) drop();
    if (a->bits & TALKDO_STOP) {
        quiet();
        link_net_talk_stop();
    }
    if (a->bits & TALKDO_DONE) link_net_talk_done();
    if (a->bits & TALKDO_LISTEN) {
        if (get_memory()) {
            listen(a->take);
        } else {
            atomic_store(&s_mic, TALKMIC_FAILED);
            atomic_store(&s_take, a->take);
        }
    }
    if ((a->bits & TALKDO_SEND) && s_ring) send();
    if ((a->bits & TALKDO_PLAY) && s_ring) play();
}

static void voice_task(void *arg)
{
    (void)arg;
    for (;;) {
        talkask_t ask;
        const TickType_t wait = s_listening ? 0 : s_playing ? pdMS_TO_TICKS(10)
                                : s_ring_owed ? pdMS_TO_TICKS(100) : portMAX_DELAY;
        if (xQueueReceive(s_queue, &ask, wait) == pdTRUE) obey(&ask);
        else if (s_listening) hear();           /* waits for the microphones: this sets the pace */
        else if (s_playing) speak();
        else if (s_ring_owed) wipe_ring();
    }
}

/* ------------------------------------------------------------ for the drawing task */

void talk_board_start(void)
{
    s_view = heap_caps_calloc(1, sizeof *s_view, MALLOC_CAP_SPIRAM);
    s_queue = xQueueCreate(8, sizeof(talkask_t));   /* before the task, which waits on it */
    if (!s_view || !s_queue
        || xTaskCreatePinnedToCoreWithCaps(voice_task, "voice", STACK, NULL, PRIORITY, NULL, 0, MALLOC_CAP_SPIRAM)
               != pdPASS) {
        ESP_LOGE(TAG, "talking did not start");
        if (s_queue) vQueueDelete(s_queue);
        s_queue = NULL;
    }
}

void talk_board_ask(const talkask_t *ask)
{
    atomic_store(&s_open, ask->open);
    if (ask->bits && s_queue && xQueueSend(s_queue, ask, 0) != pdTRUE) ESP_LOGW(TAG, "too much asked at once");
}

bool talk_board_open(void) { return atomic_load(&s_open); }

void talk_board_in(talkin_t *in)
{
    in->take = (uint16_t)atomic_load(&s_take);
    in->mic = (uint8_t)atomic_load(&s_mic);
    in->level = (uint8_t)atomic_load(&s_level);
    in->taken = (uint8_t)atomic_load(&s_taken);
    in->turn = (uint16_t)atomic_load(&s_turn);
    in->played = (uint16_t)atomic_load(&s_played);
    in->progress = (uint16_t)atomic_load(&s_progress);
    in->voice = (uint8_t)atomic_load(&s_voice);
    in->view = s_view && link_net_talk_view(s_view) ? s_view : NULL;
}
