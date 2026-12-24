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
#include <time.h>
#include <unistd.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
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

#include "clock.h"
#include "portal.h"
#include "setup.h"
#include "setup_page.h"

#define TASK_STACK 5120
#define TASK_PRIORITY 3             /* below the screen */
#define TICK_MS 50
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
} msg_t;

static QueueHandle_t s_queue;
static SemaphoreHandle_t s_lock;    /* guards everything the screen and the web server read */

/* under s_lock */
static setup_t s_setup;
static netview_t s_view;
static portal_net_t s_nets[PORTAL_NETWORKS];
static int s_nets_n = -1;           /* -1: not looked yet */
static int s_rssi;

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
static int64_t s_store_at;
static bool s_on_saved;             /* the network last joined is the remembered one */
static atomic_bool s_want_asleep;   /* the screen's word; a flag, so that it cannot be lost */
static int s_dns = -1;
static esp_netif_t *s_ap_netif;
static atomic_bool s_scanning;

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

static bool post(msg_type_t type, int value)
{
    const msg_t m = { .type = (uint8_t)type, .value = (int16_t)value };
    return s_queue && xQueueSend(s_queue, &m, pdMS_TO_TICKS(100)) == pdTRUE;
}

/* -------------------------------------------------------------- what is remembered */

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
    nvs_close(h);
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
    case WIFI_EVENT_STA_DISCONNECTED: post(MSG_LOST, ((const wifi_event_sta_disconnected_t *)data)->reason); break;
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
    return true;
}

static void radio_off(void)
{
    if (!s_started) return;
    esp_wifi_stop();
    s_started = s_sta_up = s_has_ip = s_synced_now = s_named = false;
}

static void join(const wifi_creds_t *c)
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
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err == ESP_OK) err = esp_wifi_connect();
    memset(&cfg, 0, sizeof cfg);
    if (err != ESP_OK) say_number("could not try to join, error", err);
}

static void leave(void)
{
    s_sta_up = s_has_ip = s_synced_now = s_named = false;
    esp_wifi_disconnect();
}

/* the remembered network, if this is a moment for it */
static void rejoin_saved(void)
{
    s_retry_at = 0;
    if (!s_saved.ssid[0] || s_no_pass || s_asleep || s_ap || s_sta_up || !radio_on()) return;
    join(&s_saved);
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
    if (kept) memcpy(s_nets, list, (size_t)kept * sizeof *list);
    s_nets_n = kept;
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
    static uint8_t q[512], a[512 + 16];
    const uint32_t ip = inet_addr(PORTAL_IP);
    for (int i = 0; s_dns >= 0 && i < 8; i++) {
        struct sockaddr_in from;
        socklen_t len = sizeof from;
        const int n = recvfrom(s_dns, q, sizeof q, 0, (struct sockaddr *)&from, &len);
        if (n <= 0) break;
        const size_t out = portal_dns(q, (size_t)n, a, sizeof a, (const uint8_t *)&ip);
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

static void page_status(int *stage, int *fail)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *stage = s_setup.stage;
    *fail = s_setup.fail;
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
    xSemaphoreGive(s_lock);
    if (act) post(MSG_SUBMITTED, 0);
    return act != 0;
}

static void page_scan(void) { post(MSG_SCAN, 0); }

static const setup_page_host_t PAGE_HOST = {
    .requested = page_requested, .status = page_status, .networks = page_networks,
    .submit = page_submit, .scan = page_scan,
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

static void stop_setup_things(void)
{
    setup_page_stop();
    dns_close();
    if (s_ap) esp_wifi_set_mode(WIFI_MODE_STA);
    s_ap = false;
    atomic_store(&s_scanning, false);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_nets_n = -1;
    memset(s_nets, 0, sizeof s_nets);
    xSemaphoreGive(s_lock);
}

static void act(int what)
{
    if (what & ACT_DROP) leave();
    if (what & ACT_CONNECT) {
        wifi_creds_t c;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        c = s_setup.trial;
        const int try_no = s_setup.tries;
        xSemaphoreGive(s_lock);
        if (try_no <= 1 && s_sta_up) leave();   /* off the old one first */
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
        s_attempt = 0;
        s_on_saved = true;
        if (!s_unsaved) say("saved");
    }
    if (what & ACT_STOP) {
        stop_setup_things();
        if (!s_saved.ssid[0]) {
            radio_off();
        } else {
            if (!s_on_saved) leave();   /* closed during a trial: off the tried network */
            if (!s_sta_up) rejoin_saved();
        }
    }
}

static void open_setup(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool open = setup_is_open(&s_setup);
    xSemaphoreGive(s_lock);
    if (open || s_asleep || !radio_on()) return;
    /* stop hunting for a network that is not there: the radio cannot look and hunt at once */
    s_retry_at = 0;
    if (!s_has_ip) leave();
    uint8_t random[12];
    esp_fill_random(random, sizeof random);     /* the radio is on, so this is true noise */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const int what = setup_open(&s_setup, random);
    xSemaphoreGive(s_lock);
    if (!(what & ACT_START)) return;
    if (!own_network_up()) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const int stop = setup_close(&s_setup);
        xSemaphoreGive(s_lock);
        act(stop);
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
    case MSG_PHONE_LEFT:
        xSemaphoreTake(s_lock, portMAX_DELAY);
        setup_station(&s_setup, m->type == MSG_PHONE_CAME);
        xSemaphoreGive(s_lock);
        say(m->type == MSG_PHONE_CAME ? "a phone joined" : "a phone left");
        return;
    case MSG_SCANNED: scanned(); return;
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
        what = setup_got_address(&s_setup);
        xSemaphoreGive(s_lock);
        if (!what) ask_time();
        act(what);
        return;
    case MSG_LOST: {
        if (m->value == WIFI_REASON_ASSOC_LEAVE) return;      /* we left it ourselves */
        s_sta_up = s_has_ip = s_synced_now = s_named = false;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const bool trial = s_setup.stage == SETUP_TRYING || s_setup.stage == SETUP_CHECKING;
        what = setup_lost(&s_setup, m->value);
        const bool open = setup_is_open(&s_setup);
        xSemaphoreGive(s_lock);
        if (!trial) say_number("lost the network, radio reason", m->value);
        act(what);
        if (!open && s_saved.ssid[0] && !s_asleep) {
            const uint32_t pause = net_pause_ms(s_attempt);
            if (s_attempt < 30) s_attempt++;
            s_retry_at = now_ms() + pause;
        }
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

    static uint8_t said_stage;
    char line[80] = "";
    xSemaphoreTake(s_lock, portMAX_DELAY);
    v.stage = s_setup.stage;
    v.fail = s_setup.fail;
    v.phone = s_setup.stations > 0;
    v.show_address = setup_show_address(&s_setup);
    v.show_manual = setup_show_manual(&s_setup);
    memcpy(v.name, s_setup.name, sizeof v.name);
    memcpy(v.pass, s_setup.pass, sizeof v.pass);
    s_view = v;
    s_rssi = rssi;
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

static void net_task(void *arg)
{
    (void)arg;
    saved_load();
    if (s_saved.ssid[0]) rejoin_saved();
    int64_t last = now_ms();
    for (;;) {
        msg_t m;
        if (xQueueReceive(s_queue, &m, pdMS_TO_TICKS(TICK_MS)) == pdTRUE) handle(&m);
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
        if (s_unsaved && now >= s_store_at) saved_store();
        /* a join that neither works nor fails would otherwise be the last one */
        if (s_saved.ssid[0] && !s_has_ip && !s_retry_at && !s_ap && !s_asleep && s_lost_at
            && now - s_lost_at > MISSING_MS && now - s_listed_at > 60000) {
            s_listed_at = now;
            rejoin_saved();
        }
        publish();
    }
}

void net_start(void)
{
    if (s_queue) return;
    s_lock = xSemaphoreCreateMutex();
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
