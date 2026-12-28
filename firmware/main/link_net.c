/*
 * The board's side of linking: one task that runs core/link.c, keeps what it says to keep in its own
 * settings area, and carries its messages over one secure WebSocket to the gateway built into this
 * image. See link_net.h for the rules it keeps.
 */
#include "link_net.h"
#include "sleeper.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_websocket_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "sdkconfig.h"

#include "memwatch.h"

#define TASK_STACK 8192             /* signing and reading messages */
#define SOCKET_STACK 7168           /* the secure connection is made on the socket's own task */
#define TASK_PRIORITY 3             /* below the screen */
#define TICK_MS 100
#define TICK_ASLEEP_MS 400      /* the chip may sleep: nothing is connected. A multiple of the beat. */
#define SEND_WAIT_MS 5000
#define WATCH_AFTER_MS 10000        /* how long after connecting the low point is still watched */
#define NAMESPACE "link"
#define MODEL "Brick with a round screen"


typedef enum { EV_OPENED, EV_CLOSED, EV_MESSAGE, EV_REQUEST, EV_BINARY, EV_TALK } ev_type_t;

typedef struct {
    uint8_t type;
    uint8_t front;
    uint16_t gen;           /* which connection it is about; EV_TALK: the turn's number */
    uint32_t len;
    uint32_t requests;      /* EV_TALK: the recording's seconds */
    char *text;             /* EV_MESSAGE, EV_BINARY, EV_TALK: freed by the task, or with the turn */
} ev_t;

static QueueHandle_t s_queue;
static SemaphoreHandle_t s_lock;        /* guards s_view */
static linkview_t *s_view;              /* what the screens read */
static link_t *s_link;                  /* only the link task, after start */
static atomic_bool s_can;
static bool s_running;                  /* the task is there: the main program's */

static esp_websocket_client_handle_t s_socket;
static atomic_uint s_gen;               /* goes up with each connection, so that old news is passed over */
static char *s_in;                      /* a message arriving in pieces: the socket task's */
static size_t s_in_len;
static bool s_in_bad, s_in_binary;

/* spoken turns: the turn and its sound are made on the first one, in slow memory */
static talk_t *s_talk;
static talkview_t *s_talk_view;         /* guarded by s_lock, like s_view */
static const uint8_t *s_talk_sound;
static SemaphoreHandle_t s_sound_lock;  /* held while the sound is copied out, and to say it is going */
static uint16_t s_talk_id;              /* the link task's: the turn the view is about */
/* The turn to be given up, or to be said done, by its id; 0: none. Not through the queue, which can
   stay full while a send is slow: a cancel must not be lost. */
static atomic_uint s_stop_id, s_done_id;

static void say(const char *words)
{
    ESP_LOGI("link", "%s", words);
}

/* A watch of the low point from "connecting" until a little after "connected", for the figure of
   this stretch alone (see memwatch.h). */
static bool s_watching;             /* the link task's, like the next */
static int64_t s_watch_until_ms;    /* 0: not connected yet */

/* free internal memory round the secure connection: the brief wants it known */
static void memory(const char *when)
{
    ESP_LOGI("link", "%s: internal free %u, lowest %s %u, largest block %u, task stack to spare %u", when,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             s_watching ? "while connecting" : "since start",
             (unsigned)(s_watching ? memwatch_window() : memwatch_lowest()),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static void watch_start(void)
{
    s_watch_until_ms = 0;
    s_watching = memwatch_start();
}

static void watch_end(const char *when)
{
    if (!s_watching) return;
    memory(when);
    memwatch_stop();
    s_watching = false;
}

/* ------------------------------------------------------------ the socket */

static bool post(const ev_t *e)
{
    if (s_queue && xQueueSend(s_queue, e, pdMS_TO_TICKS(1000)) == pdTRUE) return true;
    free(e->text);
    return false;
}

static void on_socket(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)base;
    const uint16_t gen = (uint16_t)(uintptr_t)arg;
    if (gen != (uint16_t)s_gen) return;
    ev_t e = { .gen = gen };
    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
        s_in_len = 0;
        e.type = EV_OPENED;
        post(&e);
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
    case WEBSOCKET_EVENT_CLOSED:
    case WEBSOCKET_EVENT_ERROR:
        e.type = EV_CLOSED;
        post(&e);
        break;
    case WEBSOCKET_EVENT_DATA: {
        const esp_websocket_event_data_t *d = data;
        if (d->op_code != 0x1 && d->op_code != 0x2 && d->op_code != 0x0) break;  /* pings are the library's */
        if (d->op_code != 0x0 && d->payload_offset == 0) {
            s_in_len = 0;
            s_in_bad = false;
            s_in_binary = d->op_code == 0x2;
        }
        if (d->data_len < 0 || s_in_len + (size_t)d->data_len > LINK_MSG_MAX) s_in_bad = true;
        if (!s_in_bad && d->data_len) {
            memcpy(s_in + s_in_len, d->data_ptr, (size_t)d->data_len);
            s_in_len += (size_t)d->data_len;
        }
        if (s_in_bad || !d->fin || d->payload_offset + d->data_len < d->payload_len || !s_in_len) break;
        e.text = heap_caps_malloc(s_in_len, MALLOC_CAP_SPIRAM);
        if (!e.text) break;
        memcpy(e.text, s_in, s_in_len);
        e.len = (uint32_t)s_in_len;
        e.type = s_in_binary ? EV_BINARY : EV_MESSAGE;
        s_in_len = 0;
        post(&e);
        break;
    }
    default: break;
    }
}

static void socket_drop(void)
{
    watch_end("connection ended early");
    if (!s_socket) return;
    s_gen++;            /* whatever it still has to say is passed over */
    esp_websocket_client_destroy(s_socket);
    s_socket = NULL;
    memory("closed");
}

static bool io_open(void *ctx)
{
    (void)ctx;
    socket_drop();
    memory("connecting");
    watch_start();
    const esp_websocket_client_config_t cfg = {
        .uri = CONFIG_BRICK_GATEWAY_URL,
        .crt_bundle_attach = esp_crt_bundle_attach,     /* the host's certificate is always checked */
        .disable_auto_reconnect = true,                 /* link.c says when to try again */
        .buffer_size = 1024,                        /* we send less; what arrives is put together here */
        .task_stack = SOCKET_STACK,
        .task_prio = TASK_PRIORITY,
        .network_timeout_ms = 10000,
        .ping_interval_sec = 30,
        .pingpong_timeout_sec = 75,
    };
    s_gen++;
    s_socket = esp_websocket_client_init(&cfg);
    if (s_socket
        && esp_websocket_register_events(s_socket, WEBSOCKET_EVENT_ANY, on_socket, (void *)(uintptr_t)(uint16_t)s_gen)
               == ESP_OK
        && esp_websocket_client_start(s_socket) == ESP_OK)
        return true;
    say("could not start a connection");
    socket_drop();
    return false;
}

static void io_close(void *ctx)
{
    (void)ctx;
    socket_drop();
}

static bool io_send(void *ctx, const char *text, size_t len)
{
    (void)ctx;
    return s_socket && esp_websocket_client_send_text(s_socket, text, (int)len, pdMS_TO_TICKS(SEND_WAIT_MS)) == (int)len;
}

static bool io_send_binary(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    return s_socket && esp_websocket_client_send_bin(s_socket, (const char *)data, (int)len,
                                                     pdMS_TO_TICKS(SEND_WAIT_MS)) == (int)len;
}

static void io_release(void *ctx, uint8_t *rec)
{
    (void)ctx;
    free(rec);      /* talk.c wiped it */
}

/* The answer's sound is about to be wiped: a copy being made is waited for, and no other starts. */
static void io_unready(void *ctx)
{
    (void)ctx;
    xSemaphoreTake(s_sound_lock, portMAX_DELAY);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_talk_view->sound_ready = false;
    xSemaphoreGive(s_lock);
    xSemaphoreGive(s_sound_lock);
}

/* ------------------------------------------------------------ what is remembered */

/* Kept in plain form: encrypting it would burn eFuses, which this board never does. */
static bool keep(const char *name, const void *data, size_t size)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, name, data, size);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK) ESP_LOGW("link", "could not keep the setting, error %d", (int)err);
    return err == ESP_OK;
}

static bool io_keep_secrets(void *ctx, const link_secrets_t *s)
{
    (void)ctx;
    return keep("keys", s, sizeof *s);
}

static bool io_keep_bricks(void *ctx, const link_bricks_t *b)
{
    (void)ctx;
    return keep("bricks", b, sizeof *b);
}

static bool io_keep_front(void *ctx, const char seat[LINK_ID_ROOM])
{
    (void)ctx;
    return keep("front", seat, LINK_ID_ROOM);
}

static bool io_wipe(void *ctx)
{
    (void)ctx;
    nvs_handle_t h;
    esp_err_t err = nvs_open(NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_erase_all(h);             /* this namespace only */
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK) ESP_LOGW("link", "could not wipe, error %d", (int)err);
    return err == ESP_OK;
}

typedef enum { LOADED, NOT_THERE, NOT_READ } load_t;

/* Not there (or from another version) is not the same as did not read: that one is left alone. */
static load_t load(const char *name, void *out, size_t size)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NAMESPACE, NVS_READONLY, &h);
    size_t got = size;
    if (err == ESP_OK) {
        err = nvs_get_blob(h, name, out, &got);
        nvs_close(h);
    }
    if (err == ESP_OK) return got == size ? LOADED : NOT_THERE;
    if (err == ESP_ERR_NVS_NOT_FOUND || err == ESP_ERR_NVS_INVALID_LENGTH) return NOT_THERE;
    ESP_LOGW("link", "a saved setting did not read, error %d", (int)err);
    return NOT_READ;
}

/* Gives back what link_net_start had taken. */
static void give_back(link_secrets_t *kept, link_bricks_t *bricks, QueueHandle_t queue)
{
    free(kept);
    free(bricks);
    free(s_link);
    free(s_view);
    free(s_talk_view);
    free(s_in);
    s_link = NULL, s_view = NULL, s_talk_view = NULL, s_in = NULL;
    if (s_lock) vSemaphoreDelete(s_lock);
    s_lock = NULL;
    if (s_sound_lock) vSemaphoreDelete(s_sound_lock);
    s_sound_lock = NULL;
    if (queue) vQueueDelete(queue);
}

static void io_note(void *ctx, const char *words)
{
    (void)ctx;
    say(words);
}

static int io_rng(void *ctx, unsigned char *out, size_t n)
{
    (void)ctx;
    esp_fill_random(out, n);    /* only reached with the radio on, so these are true random numbers */
    return 0;
}

/* ------------------------------------------------------------ the task */

static void publish(void)
{
    const linkview_t *v = link_view(s_link);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *s_view = *v;
    if (s_talk && s_talk_view->rev != talk_view(s_talk)->rev) *s_talk_view = *talk_view(s_talk);
    if (s_talk) s_talk_view->id = s_talk_id;
    xSemaphoreGive(s_lock);
}

static bool has_address(void)
{
    return !strncmp(CONFIG_BRICK_GATEWAY_URL, "wss://", 6);      /* never an open connection */
}

/* false: no memory for talking */
static bool talk_ready(void)
{
    if (s_talk) return true;
    talk_t *t = heap_caps_calloc(1, sizeof *t, MALLOC_CAP_SPIRAM);
    uint8_t *sound = heap_caps_malloc(LINK_NET_SOUND_CAP, MALLOC_CAP_SPIRAM);
    if (!t || !sound) {
        free(t);
        free(sound);
        say("not enough memory for talking");
        return false;
    }
    link_set_talk(s_link, t, sound, LINK_NET_SOUND_CAP);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_talk_sound = sound;
    s_talk = t;
    xSemaphoreGive(s_lock);
    return true;
}

/* What was asked of the turn in hand. A cancel of one still in the queue is kept until it is taken. */
static void talk_asked(void)
{
    unsigned id = s_talk_id;
    if (!s_talk || !id) return;
    if (atomic_compare_exchange_strong(&s_stop_id, &id, 0)) talk_stop(s_talk);
    id = s_talk_id;
    if (atomic_compare_exchange_strong(&s_done_id, &id, 0)) talk_done(s_talk);
}

/* the recording of turn e->gen, which is this function's until the turn has it */
static void talk_take(ev_t *e)
{
    talk_asked();               /* what was asked of the turn before this one comes first */
    s_talk_id = e->gen;
    /* A cancel of this turn or of a later one, both given while it waited in the queue: the id kept is
       the latest, and nothing up to it is sent. Ids go round, so which is later is their difference. */
    const unsigned stop = atomic_load(&s_stop_id);
    if (stop && (int16_t)(uint16_t)(stop - e->gen) >= 0) {
        memset(e->text, 0, e->len);
        if (s_talk) talk_stop(s_talk);
        return;
    }
    if (talk_ready()) {
        link_talk(s_link, (uint8_t *)e->text, e->len, e->requests);
        e->text = NULL;         /* the turn's now */
        return;
    }
    memset(e->text, 0, e->len);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_talk_view->id = s_talk_id;
    s_talk_view->stage = TALKV_FAILED;
    s_talk_view->reason = TALK_FAILED_THERE;
    xSemaphoreGive(s_lock);
}

static void link_task(void *arg)
{
    (void)arg;
    bool sending = false;
    for (;;) {
        ev_t e;
        /* a recording on its way goes a piece at a time, with what arrives heard in between */
        if (xQueueReceive(s_queue, &e, sending ? 0 : sleeper_sleepy() ? sleeper_beat(TICK_ASLEEP_MS) : pdMS_TO_TICKS(TICK_MS)) == pdTRUE) {
            const bool current = e.gen == (uint16_t)s_gen;
            if (e.type == EV_OPENED && current) {
                memory("connected");
                s_watch_until_ms = esp_timer_get_time() / 1000 + WATCH_AFTER_MS;
                link_opened(s_link);
            } else if (e.type == EV_CLOSED && current) {
                socket_drop();
                link_closed(s_link);
            } else if (e.type == EV_MESSAGE && current) {
                link_message(s_link, e.text, e.len);
            } else if (e.type == EV_REQUEST) {
                link_request(s_link, e.requests, e.front);
            } else if (e.type == EV_BINARY && current) {
                link_binary(s_link, (const uint8_t *)e.text, e.len);
            } else if (e.type == EV_TALK) {
                talk_take(&e);
            }
            free(e.text);
        }
        talk_asked();       /* before any more of a recording is sent */
        link_tick(s_link, esp_timer_get_time() / 1000, s_can, has_address());
        if (s_watch_until_ms && esp_timer_get_time() / 1000 >= s_watch_until_ms) watch_end("10 s after connecting");
        sending = s_talk && talk_pump(s_talk);
        publish();
    }
}

/* The task, and its stack, only once there is a link or one is being asked for: an unlinked Brick
   keeps that memory. Once there it stays. */
static bool start_task(void)
{
    if (!s_running && xTaskCreatePinnedToCore(link_task, "link", TASK_STACK, NULL, TASK_PRIORITY, NULL, 0) == pdPASS)
        s_running = true;
    if (!s_running) say("the linking task did not start");
    return s_running;
}

void link_net_start(void)
{
    if (s_queue) return;
    /* the socket's own tags print the gateway's address and what the certificate says */
    static const char *const quiet[] = { "websocket_client", "transport_ws", "transport_base", "transport",
                                         "esp-tls", "esp-tls-mbedtls", "esp-x509-crt-bundle" };
    for (size_t i = 0; i < sizeof quiet / sizeof *quiet; i++) esp_log_level_set(quiet[i], ESP_LOG_NONE);

    s_link = heap_caps_calloc(1, sizeof *s_link, MALLOC_CAP_SPIRAM);
    s_view = heap_caps_calloc(1, sizeof *s_view, MALLOC_CAP_SPIRAM);
    s_talk_view = heap_caps_calloc(1, sizeof *s_talk_view, MALLOC_CAP_SPIRAM);
    s_in = heap_caps_malloc(LINK_MSG_MAX, MALLOC_CAP_SPIRAM);
    link_secrets_t *kept = heap_caps_calloc(1, sizeof *kept, MALLOC_CAP_SPIRAM);
    link_bricks_t *bricks = heap_caps_calloc(1, sizeof *bricks, MALLOC_CAP_SPIRAM);
    s_lock = xSemaphoreCreateMutex();
    s_sound_lock = xSemaphoreCreateMutex();
    QueueHandle_t queue = xQueueCreate(16, sizeof(ev_t));
    if (!s_link || !s_view || !s_talk_view || !s_in || !kept || !bricks || !s_lock || !s_sound_lock || !queue) {
        say("not enough memory for linking");
        give_back(kept, bricks, queue);
        return;
    }
    const link_io_t io = { .open = io_open, .close = io_close, .send = io_send, .send_binary = io_send_binary,
                           .release = io_release, .unready = io_unready, .keep_secrets = io_keep_secrets,
                           .keep_bricks = io_keep_bricks, .keep_front = io_keep_front, .wipe = io_wipe, .note = io_note, .rng = io_rng };
    const load_t keys = load("keys", kept, sizeof *kept);
    if (keys == NOT_READ) {
        /* a new pairing would wipe what could not be read: no linking until a start that reads it */
        say("the saved link is left as it is");
        give_back(kept, bricks, queue);
        return;
    }
    /* the list and the one in front come from the gateway again, so these may be missing */
    const bool has_kept = keys == LOADED, has_bricks = load("bricks", bricks, sizeof *bricks) == LOADED;
    char front[LINK_ID_ROOM];
    const bool has_front = load("front", front, sizeof front) == LOADED;
    link_init(s_link, &io, MODEL, esp_app_get_description()->version, has_kept ? kept : NULL,
              has_bricks ? bricks : NULL, has_front ? front : NULL);
    memset(kept, 0, sizeof *kept);
    free(kept);
    free(bricks);
    publish();
    s_queue = queue;
    if (link_view(s_link)->linked || link_view(s_link)->stage != LINKV_NONE) start_task();
    say(!has_address() ? "no gateway in this build" : link_view(s_link)->linked ? "linked" : "not linked");
}

void link_net_online(bool can_connect)
{
    s_can = can_connect;
}

void link_net_request(unsigned requests, unsigned front)
{
    /* the queue had no room for an Unlink, which the screen has said is done, or for leaving the
     * screen: both are posted again. A newer request comes after them in the order they are taken */
    static unsigned owed;
    requests |= owed;
    if (!requests || !s_queue) return;
    /* with no task there is no link to change: only asking for one starts it */
    if (!s_running && !((requests & LINKREQ_BEGIN) && start_task())) return;
    const ev_t e = { .type = EV_REQUEST, .requests = requests, .front = (uint8_t)front };
    owed = post(&e) ? 0 : requests & (LINKREQ_UNLINK | LINKREQ_CANCEL);
}

bool link_net_view(linkview_t *out)
{
    if (!s_queue) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = *s_view;
    xSemaphoreGive(s_lock);
    return true;
}

static uint16_t s_last_talk;    /* the newest recording taken; the caller's task only */

uint16_t link_net_talk(const uint8_t *file, size_t len, unsigned seconds)
{
    if (!s_queue || !s_running || !file || !len) return 0;
    uint8_t *copy = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
    if (!copy) return 0;
    memcpy(copy, file, len);
    uint16_t id = (uint16_t)(s_last_talk + 1);
    if (!id) id = 1;
    const ev_t e = { .type = EV_TALK, .gen = id, .len = (uint32_t)len, .requests = seconds, .text = (char *)copy };
    /* not post(): a recording that is not taken is wiped before it is let go */
    if (xQueueSend(s_queue, &e, pdMS_TO_TICKS(1000)) != pdTRUE) {
        memset(copy, 0, len);
        free(copy);
        return 0;
    }
    return s_last_talk = id;
}

size_t link_net_talk_sound(uint16_t id, uint8_t *out, size_t cap)
{
    if (!s_queue) return 0;
    /* copied under a lock of its own: the screen waits on s_lock, and the link task takes this one
       only when the sound is about to go */
    xSemaphoreTake(s_sound_lock, portMAX_DELAY);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const size_t len = s_talk_sound && s_talk_view->id == id && s_talk_view->sound_ready && s_talk_view->sound_len <= cap
                           ? s_talk_view->sound_len : 0;
    xSemaphoreGive(s_lock);
    if (len) memcpy(out, s_talk_sound, len);
    xSemaphoreGive(s_sound_lock);
    return len;
}

void link_net_talk_stop(void)
{
    if (s_running && s_last_talk) atomic_store(&s_stop_id, s_last_talk);
}

void link_net_talk_done(void)
{
    if (s_running && s_last_talk) atomic_store(&s_done_id, s_last_talk);
}

bool link_net_talk_view(talkview_t *out)
{
    if (!s_queue) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = *s_talk_view;
    xSemaphoreGive(s_lock);
    return true;
}
