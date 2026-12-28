/*
 * The board's own secure-connection library and settings, on the emulated board: a client that
 * checks the server as the Brick does (certificate bundle and name) against a server in the same
 * program, with the clock set to chosen days. The bundle here holds one made-up root.
 */
#include <stdio.h>
#include <string.h>
#include <sys/time.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "sdkconfig.h"

#include "certs.h"

extern const uint8_t bundle_start[] asm("_binary_test_bundle_start");
extern const uint8_t bundle_end[] asm("_binary_test_bundle_end");

/* one direction of the wire */
typedef struct { unsigned char b[8192]; size_t len; } pipe_t;
static pipe_t to_server, to_client;
typedef struct { pipe_t *out, *in; } end_t;

static int wire_send(void *ctx, const unsigned char *p, size_t n)
{
    pipe_t *out = ((end_t *)ctx)->out;
    if (n > sizeof out->b - out->len) n = sizeof out->b - out->len;
    if (!n) return MBEDTLS_ERR_SSL_WANT_WRITE;
    memcpy(out->b + out->len, p, n);
    out->len += n;
    return (int)n;
}

static int wire_recv(void *ctx, unsigned char *p, size_t n)
{
    pipe_t *in = ((end_t *)ctx)->in;
    if (!in->len) return MBEDTLS_ERR_SSL_WANT_READ;
    if (n > in->len) n = in->len;
    memcpy(p, in->b, n);
    memmove(in->b, in->b + n, in->len - n);
    in->len -= n;
    return (int)n;
}

static int dice(void *ctx, unsigned char *p, size_t n)
{
    (void)ctx;
    esp_fill_random(p, n);
    return 0;
}

static bool busy(int r)
{
    return r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE;
}

/* 0 when the client accepted the server; else its error, and why in *flags */
static int shake(const char *chain, size_t chain_size, const char *host, uint32_t *flags)
{
    mbedtls_ssl_context cs, ss;
    mbedtls_ssl_config cc, sc;
    mbedtls_x509_crt crt;
    mbedtls_pk_context pk;
    mbedtls_ssl_init(&cs), mbedtls_ssl_init(&ss);
    mbedtls_ssl_config_init(&cc), mbedtls_ssl_config_init(&sc);
    mbedtls_x509_crt_init(&crt), mbedtls_pk_init(&pk);
    to_server.len = to_client.len = 0;

    int err = mbedtls_x509_crt_parse(&crt, (const unsigned char *)chain, chain_size);
    if (!err) err = mbedtls_pk_parse_key(&pk, (const unsigned char *)LEAF_KEY, sizeof LEAF_KEY, NULL, 0, dice, NULL);
    if (!err) err = mbedtls_ssl_config_defaults(&sc, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (!err) err = mbedtls_ssl_config_defaults(&cc, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (!err) err = mbedtls_ssl_conf_own_cert(&sc, &crt, &pk);
    mbedtls_ssl_conf_rng(&sc, dice, NULL), mbedtls_ssl_conf_rng(&cc, dice, NULL);
    mbedtls_ssl_conf_authmode(&cc, MBEDTLS_SSL_VERIFY_REQUIRED);
    if (!err) err = esp_crt_bundle_attach(&cc);
    if (!err) err = mbedtls_ssl_setup(&ss, &sc);
    if (!err) err = mbedtls_ssl_setup(&cs, &cc);
    if (!err) err = mbedtls_ssl_set_hostname(&cs, host);
    end_t client = { &to_server, &to_client }, server = { &to_client, &to_server };
    mbedtls_ssl_set_bio(&cs, &client, wire_send, wire_recv, NULL);
    mbedtls_ssl_set_bio(&ss, &server, wire_send, wire_recv, NULL);

    for (int turn = 0; !err && turn < 100; turn++) {
        const int c = mbedtls_ssl_handshake(&cs);
        if (c && !busy(c)) { err = c; break; }
        const int s = mbedtls_ssl_handshake(&ss);
        if (s && !busy(s)) { err = s; break; }
        if (!c && !s) break;
        if (turn == 99) err = -1;
    }
    *flags = mbedtls_ssl_get_verify_result(&cs);
    mbedtls_ssl_free(&cs), mbedtls_ssl_free(&ss);
    mbedtls_ssl_config_free(&cc), mbedtls_ssl_config_free(&sc);
    mbedtls_x509_crt_free(&crt), mbedtls_pk_free(&pk);
    return err;
}

static void set_clock(time_t utc)
{
    const struct timeval tv = { .tv_sec = utc };
    settimeofday(&tv, NULL);
}

#define NOW 1798200000          /* 25 Dec 2026 */

#define FUTURE MBEDTLS_X509_BADCERT_FUTURE
#define EXPIRED MBEDTLS_X509_BADCERT_EXPIRED

static const struct {
    const char *what;
    time_t clock;
    const char *chain;
    size_t size;
    const char *host;
    bool ok;            /* with the date check */
    uint32_t why;       /* a reason that must be among those given, or 0 */
} CASE[] = {
#define CHAIN(c) c, sizeof c
    { "right clock, good certificate", NOW, CHAIN(CHAIN_GOOD), "brick.test", true, 0 },
    { "clock never set (1970)", 100, CHAIN(CHAIN_GOOD), "brick.test", false, FUTURE },
    { "clock years behind", 1717200000, CHAIN(CHAIN_GOOD), "brick.test", false, FUTURE },
    { "clock years ahead", 2051222400, CHAIN(CHAIN_GOOD), "brick.test", false, EXPIRED },
    { "expired server certificate", NOW, CHAIN(CHAIN_OLD_LEAF), "brick.test", false, EXPIRED },
    { "expired middle certificate", NOW, CHAIN(CHAIN_OLD_MIDDLE), "brick.test", false, EXPIRED },
    { "another name", NOW, CHAIN(CHAIN_GOOD), "other.test", false, MBEDTLS_X509_BADCERT_CN_MISMATCH },
    { "a root not in the list", NOW, CHAIN(CHAIN_STRANGER), "brick.test", false, MBEDTLS_X509_BADCERT_NOT_TRUSTED },
};

void app_main(void)
{
    esp_log_level_set("*", ESP_LOG_NONE);
    ESP_ERROR_CHECK(esp_crt_bundle_set(bundle_start, (size_t)(bundle_end - bundle_start)));
#if CONFIG_MBEDTLS_HAVE_TIME_DATE
    const bool dates = true;
#else
    const bool dates = false;
#endif
    printf("TLSDATES date check %s\n", dates ? "on" : "off");

    int failed = 0;
    for (int i = 0; i < (int)(sizeof CASE / sizeof *CASE); i++) {
        set_clock(CASE[i].clock);
        uint32_t flags = 0;
        const int err = shake(CASE[i].chain, CASE[i].size, CASE[i].host, &flags);
        const bool ok = !err;
        const bool right = ok == CASE[i].ok && (!CASE[i].why || (flags & CASE[i].why));
        failed += !right;
        printf("TLSDATES %s | %s | %s, error -0x%04x, reasons 0x%03x\n", right ? "pass" : "FAIL", CASE[i].what,
               ok ? "accepted" : "refused", (unsigned)-err, (unsigned)flags);
    }

    /* what one good connection takes, client and server together: compare the two settings */
    set_clock(NOW);
    uint32_t flags = 0;
    const size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    heap_caps_monitor_local_minimum_free_size_start();
    shake(CHAIN_GOOD, sizeof CHAIN_GOOD, "brick.test", &flags);
    const size_t low = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    heap_caps_monitor_local_minimum_free_size_stop();
    printf("TLSDATES heap at most %u in use, %u not given back, stack to spare %u\n", (unsigned)(before - low),
           (unsigned)(before - heap_caps_get_free_size(MALLOC_CAP_INTERNAL)), (unsigned)uxTaskGetStackHighWaterMark(NULL));
    printf("TLSDATES done, %d failed\n", failed);
}
