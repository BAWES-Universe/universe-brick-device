/*
 * Wi-Fi and the time, in one task on core 0. What happens when during setup is decided in
 * core/setup.c; this file only tells the radio. See net.h for the two rules it keeps.
 *
 * The log: the function say below is the only place this file writes to it, and it is given words and
 * numbers, never a name, a password or the radio's address. The radio's own log tags print
 * addresses and names, so they are switched off.
 */
#include "net.h"

#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "esp_attr.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_private/esp_clk.h"
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/dns.h"
#include "lwip/inet.h"
#include "nvs.h"

#include "carry.h"
#include "boot_log.h"
#include "city.h"
#include "clock.h"
#include "portal.h"
#include "setup.h"
#include "setup_page.h"
#include "sleeper.h"
#include "weather_net.h"
#include "memwatch.h"

#define TASK_STACK 5120
#define TASK_PRIORITY 3             /* below the screen */
#define TICK_MS 50
#define TICK_ASLEEP_MS 200      /* the radio is off: waking it may wait this long */
#define TIME_SERVER "pool.ntp.org"
#define TIME_SERVER_2 "time.google.com"
#define TIME_SECOND_MS 5000         /* no answer by then: ask the second one */
#define TIME_EVERY_MS (6 * 60 * 60 * 1000)
#define NO_INTERNET_MS (15 * 1000)  /* joined this long with no answer from the time server */
#define MISSING_MS (30 * 1000)      /* the remembered network this long away: show the sign */
#define SCAN_ROOM 32
#define STORE_AGAIN_MS 5000
#define NAMESPACE "net"

typedef enum {
    MSG_REQUEST, MSG_AP_UP, MSG_PHONE_CAME, MSG_PHONE_LEFT, MSG_SCANNED, MSG_JOINED_AP,
    MSG_GOT_IP, MSG_LOST, MSG_TIME, MSG_SUBMITTED, MSG_SCAN,
} msg_type_t;

typedef struct {
    uint8_t type;
    int16_t value;
    uint32_t of;            /* MSG_LOST: a sum of the name of the network it is about, 0: not said */
} msg_t;

static QueueHandle_t s_queue;
static SemaphoreHandle_t s_lock;    /* guards everything the screen and the web server read */

/* under s_lock */
static setup_t s_setup;
static netview_t s_view;
static portal_net_t *s_nets;       /* PORTAL_NETWORKS of them, in the slow memory: only setup reads them */
static int s_nets_n = -1;           /* -1: not looked yet */
static int8_t s_kept;               /* the tried network: 1 saved, -1 it could not be, 0 not yet */
static int s_rssi;
static outside_t s_outside;
static int s_saved_city;            /* the chosen city, kept beside the network */
static char s_saved_zone[sizeof((wifi_creds_t *)0)->zone];

/* only the net task */
static wifi_creds_t s_saved;        /* ssid empty: none */
static bool s_no_pass;                /* its password did not read: shown and can be forgotten, never joined */
static clock_rule_t s_rule;
static bool s_inited, s_started, s_asleep, s_ap, s_sta_up, s_has_ip, s_synced_now, s_time_known, s_sntp;
static int s_attempt;
static bool s_named, s_second;      /* the time server's name resolves here; asking the second one */
static int64_t s_asked_at;
static int64_t s_retry_at, s_got_ip_at, s_lost_at, s_listed_at;
static bool s_unsaved;              /* the last save or erase did not take: tried again */
static bool s_rejoin_owed;          /* the remembered network was to be tried during a look round */
static int64_t s_store_at;
static bool s_on_saved;             /* the network last joined is the remembered one */
static bool s_joining_trial;        /* the network last joined is the one the phone sent */
static uint32_t s_join_of;          /* the sum of its name */
static atomic_bool s_want_asleep;   /* the screen's word; a flag, so that it cannot be lost */
static int s_dns = -1;
static esp_netif_t *s_ap_netif;
static atomic_bool s_scanning;
static RTC_NOINIT_ATTR carry_t s_carry;     /* the time and the weather, for after a restart */

static void say(const char *words)
{
    ESP_LOGI("net", "%s", words);
}

static void say_number(const char *words, int number)
{
    char line[64];
    snprintf(line, sizeof line, "%s %d", words, number);
    say(line);
}

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static bool post_of(msg_type_t type, int value, uint32_t of)
{
    const msg_t m = { .type = (uint8_t)type, .value = (int16_t)value, .of = of };
    return s_queue && xQueueSend(s_queue, &m, pdMS_TO_TICKS(100)) == pdTRUE;
}

static bool post(msg_type_t type, int value) { return post_of(type, value, 0); }

/* A network's name as a number, to tell news of one from news of another. 0 only for no name. */
static uint32_t name_sum(const uint8_t *name, size_t len)
{
    if (!len) return 0;
    uint32_t sum = 2166136261u;
    for (size_t i = 0; i < len; i++) sum = (sum ^ name[i]) * 16777619u;
    return sum ? sum : 1;
}

/* -------------------------------------------------------------- what is remembered */

/* Which network and zone the kept city was chosen with. A version before this one, put back for a
   while, saves those two and leaves the city: it must not pass for the new network's. */
static uint32_t city_for(const wifi_creds_t *c)
{
    return name_sum((const uint8_t *)c->ssid, strlen(c->ssid)) * 31u
           + name_sum((const uint8_t *)c->zone, strlen(c->zone));
}

static void saved_load(void)
{
    nvs_handle_t h;
    memset(&s_saved, 0, sizeof s_saved);
    if (nvs_open(NAMESPACE, NVS_READONLY, &h) != ESP_OK) return;
    size_t a = sizeof s_saved.ssid, b = sizeof s_saved.pass, c = sizeof s_saved.zone;
    if (nvs_get_str(h, "ssid", s_saved.ssid, &a) != ESP_OK) s_saved.ssid[0] = 0;
    /* joining with an empty password in its place would take an open network of the same name. A network
     * that is open was saved with an empty password, and reads */
    s_no_pass = nvs_get_str(h, "pass", s_saved.pass, &b) != ESP_OK;
    if (s_no_pass) s_saved.pass[0] = 0;
    if (nvs_get_str(h, "zone", s_saved.zone, &c) != ESP_OK) s_saved.zone[0] = 0;
    if (nvs_get_i16(h, "off", &s_saved.offset_min) != ESP_OK) s_saved.offset_min = 0;
    if (nvs_get_u16(h, "city", &s_saved.city) != ESP_OK) s_saved.city = 0;
    uint32_t chosen_for;    /* not there: a city saved before this was noted, taken as it is */
    const esp_err_t noted = nvs_get_u32(h, "cityfor", &chosen_for);
    if (noted == ESP_OK && chosen_for != city_for(&s_saved)) s_saved.city = 0;
    nvs_close(h);
    /* Such a city is noted now, so that a network changed later by an older version drops it too. */
    if (noted == ESP_ERR_NVS_NOT_FOUND && s_saved.city && s_saved.ssid[0]
        && nvs_open(NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_u32(h, "cityfor", city_for(&s_saved)) == ESP_OK) nvs_commit(h);
        nvs_close(h);
    }
    s_rule = clock_rule_for(s_saved.zone, s_saved.offset_min);
}

/* Kept in plain form: encrypting it would burn eFuses, which this board never does. */
static void saved_store(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        if (s_saved.ssid[0]) {
            err = nvs_set_str(h, "ssid", s_saved.ssid);
            if (err == ESP_OK) err = nvs_set_str(h, "pass", s_saved.pass);
            if (err == ESP_OK) err = nvs_set_str(h, "zone", s_saved.zone);
            if (err == ESP_OK) err = nvs_set_i16(h, "off", s_saved.offset_min);
            if (err == ESP_OK) err = nvs_set_u16(h, "city", s_saved.city);
            if (err == ESP_OK) err = nvs_set_u32(h, "cityfor", city_for(&s_saved));
        } else {
            err = nvs_erase_all(h);     /* this namespace only */
            /* if that fails, at least leave no network to go back to after a restart */
            if (err != ESP_OK && nvs_set_str(h, "ssid", "") == ESP_OK) {
                nvs_set_str(h, "pass", "");
                nvs_commit(h);
            }
        }
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    s_unsaved = err != ESP_OK;
    if (s_unsaved) {
        s_store_at = now_ms() + STORE_AGAIN_MS;
        say_number("could not keep the setting, error", err);
    }
}

/* -------------------------------------------------------------- the radio */

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == IP_EVENT) {
        if (id == IP_EVENT_STA_GOT_IP) post(MSG_GOT_IP, 0);
        return;
    }
    switch (id) {
    case WIFI_EVENT_AP_START: post(MSG_AP_UP, 0); break;
    case WIFI_EVENT_AP_STACONNECTED: post(MSG_PHONE_CAME, 0); break;
    case WIFI_EVENT_AP_STADISCONNECTED: post(MSG_PHONE_LEFT, 0); break;
    case WIFI_EVENT_SCAN_DONE: post(MSG_SCANNED, 0); break;
    case WIFI_EVENT_STA_CONNECTED: post(MSG_JOINED_AP, 0); break;
    case WIFI_EVENT_STA_DISCONNECTED: {
        const wifi_event_sta_disconnected_t *gone = data;
        post_of(MSG_LOST, gone->reason, name_sum(gone->ssid, gone->ssid_len < 32 ? gone->ssid_len : 32));
        break;
    }
    default: break;
    }
}

static void on_time(struct timeval *tv)
{
    (void)tv;
    post(MSG_TIME, 0);
}

static void quiet_logs(void)
{
    static const char *const tags[] = {
        "wifi", "wifi_init", "net80211", "pp", "wpa", "phy_init", "esp_netif_lwip", "esp_netif_handlers",
        "httpd", "httpd_uri", "httpd_txrx", "httpd_parse", "httpd_sess",
    };
    for (size_t i = 0; i < sizeof tags / sizeof *tags; i++) esp_log_level_set(tags[i], ESP_LOG_NONE);
}

/* Set up once, the first time the radio is needed, so a Brick without Wi-Fi spends no memory on it. */
static bool radio_init(void)
{
    if (s_inited) return true;
    quiet_logs();
    esp_err_t err = esp_netif_init();
    /* the network stack's timers run from this moment, once a second: the beat goes where they are */
    sleeper_phase((uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS));
    if (err == ESP_OK) {
        err = esp_event_loop_create_default();
        if (err == ESP_ERR_INVALID_STATE) err = ESP_OK;     /* somebody made it already */
    }
    if (err == ESP_OK) {
        esp_netif_t *sta = esp_netif_create_default_wifi_sta();
        s_ap_netif = esp_netif_create_default_wifi_ap();
        if (sta) esp_netif_set_hostname(sta, "brick");
        if (!sta || !s_ap_netif) err = ESP_ERR_NO_MEM;
    }
    const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    if (err == ESP_OK) err = esp_wifi_init(&cfg);
    if (err == ESP_OK) err = esp_wifi_set_storage(WIFI_STORAGE_RAM);    /* what is kept, we keep */
    if (err == ESP_OK) err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL);
    if (err == ESP_OK) err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL);
    if (err == ESP_OK) {
        esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG(TIME_SERVER);
        sntp.start = false;
        sntp.sync_cb = on_time;
        err = esp_netif_sntp_init(&sntp);
        sntp_set_sync_interval(TIME_EVERY_MS);
    }
    if (err != ESP_OK) {
        say_number("wifi did not start, error", err);
        return false;
    }
    s_inited = true;
    say_number("wifi set up, internal free", (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    say_number("wifi set up, lowest internal free", (int)memwatch_lowest());
    return true;
}

static bool radio_on(void)
{
    if (!radio_init()) return false;
    if (s_started) return true;
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) err = esp_wifi_start();
    if (err != ESP_OK) {
        say_number("wifi did not start, error", err);
        return false;
    }
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    s_started = true;
    say_number("wifi on, internal free", (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    say_number("wifi on, lowest internal free", (int)memwatch_lowest());
    return true;
}

static void radio_off(void)
{
    if (!s_started) return;
    esp_wifi_stop();
    s_started = s_sta_up = s_has_ip = s_synced_now = s_named = false;
}

static bool join(const wifi_creds_t *c)
{
    wifi_config_t cfg = { 0 };
    memcpy(cfg.sta.ssid, c->ssid, strnlen(c->ssid, sizeof cfg.sta.ssid));
    memcpy(cfg.sta.password, c->pass, strnlen(c->pass, sizeof cfg.sta.password));
    /* with a password, never settle for an open network that copies the name */
    cfg.sta.threshold.authmode = c->pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    cfg.sta.pmf_cfg.capable = true;
    cfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    s_on_saved = !s_no_pass && !strcmp(c->ssid, s_saved.ssid) && !strcmp(c->pass, s_saved.pass);
    s_joining_trial = c != &s_saved;
    s_join_of = name_sum(cfg.sta.ssid, strnlen((const char *)cfg.sta.ssid, sizeof cfg.sta.ssid));
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err == ESP_OK) err = esp_wifi_connect();
    memset(&cfg, 0, sizeof cfg);
    if (err != ESP_OK) say_number("could not try to join, error", err);
    return err == ESP_OK;
}

/* the next try at the remembered network, after a pause that grows */
static void plan_rejoin(void)
{
    const uint32_t pause = net_pause_ms(s_attempt);
    if (s_attempt < 30) s_attempt++;
    s_retry_at = now_ms() + pause;
}

static void leave(void)
{
    s_sta_up = s_has_ip = s_synced_now = s_named = s_joining_trial = false;
    esp_wifi_disconnect();
}

/* the remembered network, if this is a moment for it */
static void rejoin_saved(void)
{
    s_retry_at = 0;
    if (!s_saved.ssid[0] || s_no_pass || s_asleep || s_ap || s_sta_up || !radio_on()) return;
    /* A try that does not start, an earlier one still going on for one, ends with no event of its
       own to plan the next. */
    if (!join(&s_saved)) plan_rejoin();
}

/* The last network's answer for the time server must not count for this one. */
static esp_err_t clear_names(void *ctx)
{
    (void)ctx;
    dns_clear_cache();
    return ESP_OK;
}

static void forget_names(void)
{
    esp_netif_tcpip_exec(clear_names, NULL);    /* lwIP is only touched from its own task */
    esp_sntp_setserver(0, NULL);                /* the address it had; this drops the name too */
    esp_sntp_setservername(0, TIME_SERVER);
}

static void ask_time(void)
{
    s_asked_at = now_ms();
    forget_names();
    s_second = false;
    if (!s_sntp) {
        s_sntp = esp_netif_sntp_start() == ESP_OK;
    } else {
        esp_sntp_restart();
    }
}

/* Notes that names resolve on this network, and turns to the second server when the first is silent. */
static void watch_time(void)
{
    if (!s_has_ip || !s_sntp) return;
    if (!s_named && !ip_addr_isany(esp_sntp_getserver(0))) {
        s_named = true;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        setup_named(&s_setup);
        xSemaphoreGive(s_lock);
    }
    if (!s_synced_now && !s_second && now_ms() - s_asked_at >= TIME_SECOND_MS) {
        s_second = true;
        esp_sntp_setservername(0, TIME_SERVER_2);
        esp_sntp_restart();
    }
}

static void look(void)
{
    if (!s_started || atomic_load(&s_scanning)) return;
    if (esp_wifi_scan_start(NULL, false) == ESP_OK) atomic_store(&s_scanning, true);
}

static void scanned(void)
{
    atomic_store(&s_scanning, false);
    uint16_t n = SCAN_ROOM;
    wifi_ap_record_t *found = heap_caps_calloc(SCAN_ROOM, sizeof *found, MALLOC_CAP_SPIRAM);
    portal_net_t *list = heap_caps_calloc(SCAN_ROOM, sizeof *list, MALLOC_CAP_SPIRAM);
    if (!found || !list || esp_wifi_scan_get_ap_records(&n, found) != ESP_OK) n = 0;
    esp_wifi_clear_ap_list();
    for (int i = 0; i < n; i++) {
        strlcpy(list[i].name, (const char *)found[i].ssid, sizeof list[i].name);
        list[i].rssi = found[i].rssi;
        list[i].open = found[i].authmode == WIFI_AUTH_OPEN || found[i].authmode == WIFI_AUTH_OWE;
        list[i].unusable = found[i].authmode == WIFI_AUTH_WPA2_ENTERPRISE
                           || found[i].authmode == WIFI_AUTH_WPA3_ENTERPRISE;
    }
    const int kept = list ? portal_sort(list, n) : 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (kept && s_nets) memcpy(s_nets, list, (size_t)kept * sizeof *list);
    s_nets_n = s_nets ? kept : 0;
    xSemaphoreGive(s_lock);
    free(found);
    free(list);
    say_number("networks seen:", kept);
}

/* -------------------------------------------------------------- name lookups on our own network */

static void dns_open(void)
{
    if (s_dns >= 0) return;
    s_dns = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_dns < 0) return;
    const struct sockaddr_in at = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = inet_addr(PORTAL_IP) };
    if (bind(s_dns, (const struct sockaddr *)&at, sizeof at) != 0 || fcntl(s_dns, F_SETFL, O_NONBLOCK) != 0) {
        say("name answers did not start: type the address on the phone");
        close(s_dns);
        s_dns = -1;
    }
}

static void dns_close(void)
{
    if (s_dns >= 0) close(s_dns);
    s_dns = -1;
}

static void dns_serve(void)
{
    enum { ASKED = 512, ANSWER = 512 + 16 };
    static uint8_t *q;              /* the question and, after it, the answer: in the slow memory */
    if (s_dns >= 0 && !q) q = heap_caps_malloc(ASKED + ANSWER, MALLOC_CAP_SPIRAM);
    if (!q) return;
    uint8_t *const a = q + ASKED;
    const uint32_t ip = inet_addr(PORTAL_IP);
    for (int i = 0; s_dns >= 0 && i < 8; i++) {
        struct sockaddr_in from;
        socklen_t len = sizeof from;
        const int n = recvfrom(s_dns, q, ASKED, 0, (struct sockaddr *)&from, &len);
        if (n <= 0) break;
        const size_t out = portal_dns(q, (size_t)n, a, ANSWER, (const uint8_t *)&ip);
        if (out) sendto(s_dns, a, out, 0, (const struct sockaddr *)&from, len);
    }
}

/* -------------------------------------------------------------- for the setup page */

static void page_requested(bool page)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    setup_requested(&s_setup, page);
    xSemaphoreGive(s_lock);
}

static void page_status(int *stage, int *fail, int *saved, uint32_t *who)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *stage = s_setup.stage;
    *fail = s_setup.fail;
    *saved = s_kept;
    *who = s_setup.who;
    xSemaphoreGive(s_lock);
}

static size_t page_networks(char *json, size_t room)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const size_t n = s_nets_n < 0 ? 0 : portal_networks_json(s_nets, s_nets_n, json, room);
    xSemaphoreGive(s_lock);
    return n;
}

static bool page_submit(const wifi_creds_t *creds)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const int act = setup_submit(&s_setup, creds);
    if (act) s_kept = 0;
    xSemaphoreGive(s_lock);
    if (act) post(MSG_SUBMITTED, 0);
    return act != 0;
}

static void page_scan(void) { post(MSG_SCAN, 0); }

/* From memory, never from flash: the web server's stack is in the slow memory. */
static int page_city(const char *zone)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const int chosen = strcmp(zone, s_saved_zone) ? 0 : s_saved_city;
    xSemaphoreGive(s_lock);
    return city_known(chosen) ? chosen : city_of_zone(zone);
}

static const setup_page_host_t PAGE_HOST = {
    .requested = page_requested, .status = page_status, .networks = page_networks,
    .submit = page_submit, .scan = page_scan, .city = page_city,
};

/* -------------------------------------------------------------- doing what setup says */

/* The Brick's own network. Its name and password are new each time and only shown on the screen. */
static bool own_network_up(void)
{
    wifi_config_t cfg = { 0 };
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(cfg.ap.ssid, s_setup.name, strlen(s_setup.name));
    cfg.ap.ssid_len = (uint8_t)strlen(s_setup.name);
    memcpy(cfg.ap.password, s_setup.pass, strlen(s_setup.pass));
    xSemaphoreGive(s_lock);
    cfg.ap.channel = 6;
    cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    cfg.ap.max_connection = 2;
    cfg.ap.pmf_cfg.capable = true;

    /* tells newer phones where the page is, beside the name answers */
    static char url[] = PORTAL_URL;
    esp_netif_dhcps_stop(s_ap_netif);
    esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI, url, strlen(url));
    esp_netif_dhcps_start(s_ap_netif);

    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &cfg);
    memset(&cfg, 0, sizeof cfg);
    if (err != ESP_OK) {
        say_number("the Brick's own network did not start, error", err);
        return false;
    }
    s_ap = true;
    return true;
}

static bool s_counting_memory;

/* The internal memory left while setup is open, at its lowest, for the log: it is what runs short. */
static void memory_watch(bool on)
{
    if (on == s_counting_memory) return;
    const unsigned left = (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (on) {
        if (!memwatch_start()) return;
        say_number("setup opening: internal memory free", (int)left);
    } else {
        say_number("setup closed: lowest internal memory while it was open", (int)memwatch_window());
        memwatch_stop();
        say_number("setup closed: internal memory free", (int)left);
        say_number("setup closed: network task stack to spare", (int)uxTaskGetStackHighWaterMark(NULL));
    }
    s_counting_memory = on;
}

static void stop_setup_things(void)
{
    setup_page_stop();
    dns_close();
    if (s_ap) esp_wifi_set_mode(WIFI_MODE_STA);
    s_ap = false;
    atomic_store(&s_scanning, false);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_nets_n = -1;
    if (s_nets) memset(s_nets, 0, PORTAL_NETWORKS * sizeof *s_nets);
    xSemaphoreGive(s_lock);
    memory_watch(false);
}

/*
 * The remembered network while setup is open: it stays the Brick's until a new one works. An
 * earlier try still going on is dropped first, or this one would not start.
 */
static void try_saved(void)
{
    s_rejoin_owed = false;
    if (!s_saved.ssid[0] || s_no_pass || s_asleep || s_sta_up) return;
    if (atomic_load(&s_scanning)) {
        s_rejoin_owed = true;       /* tried once the look round is over */
        return;
    }
    leave();
    join(&s_saved);
}

static void act(int what)
{
    if (what & ACT_DROP) leave();
    if (what & ACT_REJOIN) try_saved();
    if (what & (ACT_CONNECT | ACT_STOP)) s_rejoin_owed = false;
    if (what & ACT_CONNECT) {
        wifi_creds_t c;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        c = s_setup.trial;
        const int try_no = s_setup.tries;
        xSemaphoreGive(s_lock);
        if (try_no <= 1) leave();   /* off the old one first, joined or still trying */
        s_has_ip = s_synced_now = false;
        join(&c);
        memset(&c, 0, sizeof c);
    }
    if (what & ACT_CHECK) {
        s_synced_now = false;
        ask_time();
    }
    if (what & ACT_SAVE) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_saved = s_setup.trial;
        xSemaphoreGive(s_lock);
        s_no_pass = false;
        s_rule = clock_rule_for(s_saved.zone, s_saved.offset_min);
        saved_store();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_kept = s_unsaved ? -1 : 1;       /* the page says so only now that it is so */
        xSemaphoreGive(s_lock);
        s_attempt = 0;
        s_on_saved = true;
        if (!s_unsaved) say("saved");
    }
    if (what & ACT_STOP) {
        stop_setup_things();
        if (!s_saved.ssid[0]) {
            radio_off();
        } else {
            if (!s_on_saved || !s_sta_up) leave();   /* off a tried network, or a try still going on */
            if (!s_sta_up) rejoin_saved();
        }
    }
}

static void open_setup(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool open = setup_is_open(&s_setup);
    xSemaphoreGive(s_lock);
    if (open || s_asleep) return;
    boot_log_setup(SETUP_STARTING);     /* for the list of starts, should this be where one happens */
    memory_watch(true);             /* before the radio: its first start is part of what setup takes */
    if (!radio_on()) {
        memory_watch(false);
        return;
    }
    /* A try still going on stops for now, since the radio cannot look and hunt at once. One that is
       joined stays, and the remembered network is tried again from setup's own clock (setup.c). */
    s_retry_at = 0;
    if (!s_sta_up) leave();
    uint8_t random[12];
    esp_fill_random(random, sizeof random);     /* the radio is on, so this is true noise */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const int what = setup_open(&s_setup, random);
    xSemaphoreGive(s_lock);
    if (!(what & ACT_START)) {
        memory_watch(false);
        return;
    }
    if (!own_network_up()) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const int stop = setup_close(&s_setup);
        xSemaphoreGive(s_lock);
        act(stop);
        memory_watch(false);
    }
}

static void close_setup(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const int what = setup_close(&s_setup);
    xSemaphoreGive(s_lock);
    act(what);
}

static void forget(void)
{
    close_setup();
    memset(&s_saved, 0, sizeof s_saved);
    s_no_pass = false;
    saved_store();
    if (s_started) leave();
    radio_off();
    s_retry_at = s_lost_at = 0;
    if (s_unsaved) say("forgotten for now: erasing it is tried again");
    else say("forgotten");
}

static void sleep_radio(bool asleep)
{
    if (asleep == s_asleep) return;
    s_asleep = asleep;
    if (asleep) {
        close_setup();
        radio_off();
        s_retry_at = s_lost_at = 0;
    } else {
        s_attempt = 0;
        rejoin_saved();
    }
}

static void handle(const msg_t *m)
{
    int what = 0;
    switch (m->type) {
    case MSG_REQUEST:
        if (m->value & NETREQ_FORGET) forget();
        if (m->value & NETREQ_CLOSE) close_setup();
        if (m->value & NETREQ_SETUP) open_setup();
        return;
    case MSG_AP_UP: {
        if (!s_ap) return;
        if (!setup_page_start(&PAGE_HOST)) {
            say("the setup page did not start");
            close_setup();
            return;
        }
        dns_open();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        setup_started(&s_setup);
        xSemaphoreGive(s_lock);
        look();
        return;
    }
    case MSG_PHONE_CAME:
    case MSG_PHONE_LEFT: {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        setup_station(&s_setup, m->type == MSG_PHONE_CAME);
        const bool waiting = s_setup.stage == SETUP_SHOW;
        xSemaphoreGive(s_lock);
        say(m->type == MSG_PHONE_CAME ? "a phone joined" : "a phone left");
        /* the radio stays with the phone: it stops hunting */
        if (m->type == MSG_PHONE_CAME && waiting && !s_sta_up) leave();
        return;
    }
    case MSG_SCANNED: {
        scanned();
        /* not over a try the phone has sent since */
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const bool between = s_setup.stage == SETUP_SHOW || s_setup.stage == SETUP_PAGE
                             || s_setup.stage == SETUP_FAILED;
        xSemaphoreGive(s_lock);
        if (s_rejoin_owed && between) act(ACT_REJOIN);
        return;
    }
    case MSG_SCAN: {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const bool idle = setup_is_open(&s_setup) && s_setup.stage != SETUP_TRYING && s_setup.stage != SETUP_CHECKING;
        xSemaphoreGive(s_lock);
        if (idle) look();
        return;
    }
    case MSG_SUBMITTED: {
        /* setup may have been closed since the phone sent it: then there is nothing to try */
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const bool still = s_setup.stage == SETUP_TRYING;
        xSemaphoreGive(s_lock);
        if (!still) return;
        if (atomic_load(&s_scanning)) {
            esp_wifi_scan_stop();
            atomic_store(&s_scanning, false);
        }
        act(ACT_CONNECT);
        return;
    }
    case MSG_JOINED_AP:
        s_sta_up = true;
        return;
    case MSG_GOT_IP:
        s_sta_up = s_has_ip = true;
        s_got_ip_at = now_ms();
        s_named = false;
        s_lost_at = s_retry_at = 0;
        s_attempt = 0;
        say("joined");
        xSemaphoreTake(s_lock, portMAX_DELAY);
        /* news of the remembered network must not pass for the one the phone has just sent */
        what = s_joining_trial ? setup_got_address(&s_setup) : 0;
        xSemaphoreGive(s_lock);
        if (!what) ask_time();
        act(what);
        return;
    case MSG_LOST: {
        if (m->value == WIFI_REASON_ASSOC_LEAVE) return;      /* we left it ourselves */
        if (m->of && s_join_of && m->of != s_join_of) return;       /* late news of an earlier try */
        s_sta_up = s_has_ip = s_synced_now = s_named = false;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const bool trial = s_setup.stage == SETUP_TRYING || s_setup.stage == SETUP_CHECKING;
        what = trial && !s_joining_trial ? 0 : setup_lost(&s_setup, m->value);
        const bool open = setup_is_open(&s_setup);
        xSemaphoreGive(s_lock);
        if (!trial) say_number("lost the network, radio reason", m->value);
        act(what);
        if (!open && s_saved.ssid[0] && !s_asleep) plan_rejoin();
        return;
    }
    case MSG_TIME:
        s_time_known = true;
        if (s_has_ip) s_synced_now = true;
        say("time set");
        xSemaphoreTake(s_lock, portMAX_DELAY);
        what = setup_internet(&s_setup);
        xSemaphoreGive(s_lock);
        act(what);
        return;
    default: return;
    }
}

/* What the screen reads. */
/*
 * The setup screen's code, worked out here when the name or password is new (see netview_t). Two of
 * them by turns, so a new one is never written over the one the screen may still be reading.
 */
static void with_code(netview_t *v)
{
    static uint8_t *room;           /* two codes and the space to work in, in the slow memory */
    static char name[SETUP_NAME_ROOM], pass[SETUP_PASS_ROOM];
    static const uint8_t *made;
    static int turn;
    if (strcmp(v->name, name) || strcmp(v->pass, pass)) {
        memcpy(name, v->name, sizeof name);
        memcpy(pass, v->pass, sizeof pass);
        made = NULL;
        if (!room) room = heap_caps_malloc(3 * NET_QR_BYTES, MALLOC_CAP_SPIRAM);
        uint8_t *code = room ? room + (turn ^= 1) * NET_QR_BYTES : NULL;
        if (code && net_code_make(name, pass, code, room + 2 * NET_QR_BYTES)) made = code;
    }
    v->qr = made;
}

static void publish(void)
{
    const int64_t now = now_ms();
    netview_t v = { 0 };
    int rssi = 0;
    if (s_has_ip) {
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) rssi = ap.rssi;
    }
    v.saved = s_saved.ssid[0] != 0;
    if (!v.saved) v.link = LINK_OFF;
    /* a network that blocks the time server but resolves names is on, only without a clock */
    else if (s_has_ip && (s_synced_now || (s_named && now - s_got_ip_at >= NO_INTERNET_MS))) v.link = LINK_ON;
    else if (s_has_ip && now - s_got_ip_at >= NO_INTERNET_MS) v.link = LINK_NO_INTERNET;
    else v.link = LINK_CONNECTING;
    if (!v.saved || s_has_ip || s_asleep) s_lost_at = 0;
    else if (!s_lost_at) s_lost_at = now;
    v.missing = s_lost_at && now - s_lost_at >= MISSING_MS;
    if (s_time_known) {
        v.time_known = true;
        clock_text(&s_rule, (int64_t)time(NULL), v.time, sizeof v.time);
    }

    /* the place is known as soon as a network is saved, with its city and zone; the sun and the
       weather need the time as well */
    outside_t out = { .time_known = s_time_known, .place_known = v.saved };
    const int city = city_known(s_saved.city) ? s_saved.city : city_of_zone(s_saved.zone);
    if (s_time_known) {
        out.utc = (int64_t)time(NULL);
        out.offset_min = (int16_t)clock_offset_min(&s_rule, out.utc);
        carry_note_time(&s_carry, out.utc, esp_clk_rtc_time());
        weather_t sky;
        int8_t temp;
        int64_t made;
        uint8_t kept;
        if (weather_net_read(city, out.utc, &sky, &temp, &made)) {
            carry_note_weather(&s_carry, city, made, (uint8_t)sky, temp);
            out.weather_known = true, out.weather = (uint8_t)sky, out.temp = temp;
        } else if (carry_weather(&s_carry, city, out.utc, &kept, &temp)) {
            out.weather_known = true, out.weather = kept, out.temp = temp;     /* from before the restart */
        }
    }
    if (s_time_known || out.place_known)
        city_place(city, s_saved.zone, s_time_known ? out.offset_min : s_saved.offset_min, &out.place);

    static uint8_t said_stage;
    char line[80] = "";
    /* the name and password first: the code is worked out with the lock free */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(v.name, s_setup.name, sizeof v.name);
    memcpy(v.pass, s_setup.pass, sizeof v.pass);
    xSemaphoreGive(s_lock);
    with_code(&v);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    v.stage = s_setup.stage;
    v.fail = s_setup.fail;
    v.phone = s_setup.stations > 0;
    v.show_address = setup_show_address(&s_setup);
    v.show_manual = setup_show_manual(&s_setup);
    s_view = v;
    s_outside = out;
    s_saved_city = s_saved.city;
    memcpy(s_saved_zone, s_saved.zone, sizeof s_saved_zone);
    s_rssi = rssi;
    boot_log_setup(s_setup.stage);
    if (s_setup.stage != said_stage) {
        said_stage = s_setup.stage;
        setup_line(&s_setup, line, sizeof line);
    }
    xSemaphoreGive(s_lock);
    if (line[0]) say(line);
}

/*
 * A router may say goodbye with the very reason the radio gives when we leave, and that one is
 * passed over above. So ask the radio itself whether it is still joined: two ticks of "no" is a loss.
 */
static void check_still_joined(void)
{
    static int gone;
    wifi_ap_record_t ap;
    if (!s_sta_up || esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        gone = 0;
        return;
    }
    if (++gone < 2) return;
    gone = 0;
    const msg_t lost = { .type = MSG_LOST, .value = 0 };
    handle(&lost);
}

/*
 * A restart loses neither the time nor the weather (carry.h). Only with a saved network: without
 * its zone there is no telling the local time from it.
 */
static void take_time_back(void)
{
    int64_t utc;
    if (!s_saved.ssid[0] || !carry_time(&s_carry, esp_clk_rtc_time(), &utc)) return;
    const struct timeval now = { .tv_sec = (time_t)utc };
    if (settimeofday(&now, NULL) != 0) return;
    s_time_known = true;
    say("the time was kept over the restart");
}

static void net_task(void *arg)
{
    (void)arg;
    saved_load();
    take_time_back();
    publish();                  /* the place shows before the radio has started */
    if (s_saved.ssid[0]) rejoin_saved();
    int64_t last = now_ms();
    for (;;) {
        msg_t m;
        if (xQueueReceive(s_queue, &m, s_asleep ? sleeper_beat(TICK_ASLEEP_MS) : pdMS_TO_TICKS(TICK_MS)) == pdTRUE) handle(&m);
        else check_still_joined();      /* only when nothing is waiting to be read */
        sleep_radio(atomic_load(&s_want_asleep));
        dns_serve();
        watch_time();
        const int64_t now = now_ms();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const int what = setup_tick(&s_setup, (uint32_t)(now - last));
        xSemaphoreGive(s_lock);
        last = now;
        act(what);
        if (s_retry_at && now >= s_retry_at) rejoin_saved();
        /* what could not be written or erased is written as it now stands */
        if (s_unsaved && now >= s_store_at) {
            saved_store();
            xSemaphoreTake(s_lock, portMAX_DELAY);
            if (!s_unsaved && s_kept < 0) s_kept = 1;   /* a page still asking hears that it is kept now */
            xSemaphoreGive(s_lock);
        }
        /* a join that neither works nor fails would otherwise be the last one */
        if (s_saved.ssid[0] && !s_has_ip && !s_retry_at && !s_ap && !s_asleep && s_lost_at
            && now - s_lost_at > MISSING_MS && now - s_listed_at > 60000) {
            s_listed_at = now;
            rejoin_saved();
        }
        publish();
        weather_net_tick(s_has_ip && s_time_known && !s_asleep && !s_ap);
    }
}

void net_start(void)
{
    if (s_queue) return;
    s_lock = xSemaphoreCreateMutex();
    s_nets = heap_caps_calloc(PORTAL_NETWORKS, sizeof *s_nets, MALLOC_CAP_SPIRAM);
    QueueHandle_t queue = xQueueCreate(16, sizeof(msg_t));
    if (!s_lock || !queue) return;
    s_queue = queue;
    if (xTaskCreatePinnedToCore(net_task, "net", TASK_STACK, NULL, TASK_PRIORITY, NULL, 0) != pdPASS)
        say("the network task did not start");
}

void net_request(unsigned requests)
{
    static unsigned owed;       /* what the queue had no room for, posted again on the next call */
    /* of Setup and Close the newest counts: an old Setup must not open again what was closed since */
    if (requests & (NETREQ_CLOSE | NETREQ_FORGET)) owed &= ~(unsigned)NETREQ_SETUP;
    if (requests & NETREQ_SETUP) owed &= ~(unsigned)NETREQ_CLOSE;
    requests |= owed;
    owed = 0;
    if (requests && !post(MSG_REQUEST, (int)requests)) owed = requests;
}

void net_sleep(bool asleep) { atomic_store(&s_want_asleep, asleep); }

void net_status(netview_t *out)
{
    if (!s_lock) {
        memset(out, 0, sizeof *out);
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_view;
    xSemaphoreGive(s_lock);
}

void net_outside(outside_t *out)
{
    if (!s_lock) {
        memset(out, 0, sizeof *out);
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_outside;
    xSemaphoreGive(s_lock);
}

void net_words(char *out, size_t room)
{
    netview_t v;
    net_status(&v);
    static const char *const link[] = { "off", "connecting", "on", "no internet" };
    if (!s_lock) {
        snprintf(out, room, "wifi off");
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const int rssi = s_rssi;
    xSemaphoreGive(s_lock);
    if (v.stage != SETUP_OFF) snprintf(out, room, "wifi setup %s", setup_stage_name(v.stage));
    else if (rssi) snprintf(out, room, "wifi %s, %d dBm", link[v.link & 3], rssi);
    else snprintf(out, room, "wifi %s", link[v.link & 3]);
}
