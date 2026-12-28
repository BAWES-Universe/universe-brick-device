/*
 * The setup page's side of the Brick. The page itself is web/setup.html, packed into
 * setup_page_data.h by tools/pack_page.py and sent as it is held, gzipped.
 */
#include "setup_page.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "lwip/inet.h"

#include "city.h"
#include "portal.h"
#include "setup_page_data.h"

static httpd_handle_t s_server;
static setup_page_host_t s_host;

/* True only for a request that came in on the Brick's own network. */
static bool own_network(httpd_req_t *req)
{
    struct sockaddr_storage at;
    socklen_t len = sizeof at;
    if (getsockname(httpd_req_to_sockfd(req), (struct sockaddr *)&at, &len) != 0) return false;
    const uint32_t own = inet_addr(PORTAL_IP);
    if (at.ss_family == AF_INET) return ((struct sockaddr_in *)&at)->sin_addr.s_addr == own;
#if CONFIG_LWIP_IPV6
    if (at.ss_family == AF_INET6) {
        const struct sockaddr_in6 *six = (const struct sockaddr_in6 *)&at;
        return six->sin6_addr.un.u32_addr[2] == htonl(0x0000FFFF) && six->sin6_addr.un.u32_addr[3] == own;
    }
#endif
    return false;
}

/* The header's value, or false when it is not there or too long to be one of ours. */
static bool header(httpd_req_t *req, const char *name, char *value, size_t room)
{
    const size_t len = httpd_req_get_hdr_value_len(req, name);
    return len && len < room && httpd_req_get_hdr_value_str(req, name, value, room) == ESP_OK;
}

/* A header that must be exactly this, or (when optional) not there at all. */
static bool header_is(httpd_req_t *req, const char *name, const char *want, bool optional)
{
    if (!httpd_req_get_hdr_value_len(req, name)) return optional;
    char value[64];
    return header(req, name, value, sizeof value) && portal_header_exact(value, want);
}

static esp_err_t send_json(httpd_req_t *req, const char *json)
{
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t redirect(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", PORTAL_URL);
    return httpd_resp_sendstr(req, "Meet your Brick: " PORTAL_URL);
}

static esp_err_t networks(httpd_req_t *req)
{
    enum { ROOM = 4096 };
    char *out = heap_caps_malloc(ROOM, MALLOC_CAP_SPIRAM);
    if (!out) return httpd_resp_send_500(req);
    static const char head[] = "{\"ready\":true,\"list\":";
    memcpy(out, head, sizeof head);
    const size_t n = s_host.networks(out + sizeof head - 1, ROOM - sizeof head - 1);
    esp_err_t err;
    if (n) {
        strcat(out, "}");
        err = send_json(req, out);
    } else {
        err = send_json(req, "{\"ready\":false,\"list\":[]}");
    }
    free(out);
    return err;
}

static esp_err_t cities(httpd_req_t *req)
{
    enum { ROOM = 16 * 1024 };
    char *out = heap_caps_malloc(ROOM, MALLOC_CAP_SPIRAM);
    if (!out) return httpd_resp_send_500(req);
    char zone[sizeof((wifi_creds_t *)0)->zone];
    portal_query_zone(req->uri, zone, sizeof zone);
    const esp_err_t err = portal_cities_json(s_host.city(zone), city_of_zone(zone), out, ROOM) ? send_json(req, out) : httpd_resp_send_500(req);
    free(out);
    return err;
}

static esp_err_t connect_to(httpd_req_t *req)
{
    char body[PORTAL_BODY_MAX + 1];
    char type[64];
    if (!req->content_len || req->content_len > PORTAL_BODY_MAX
        || !header(req, "Content-Type", type, sizeof type) || !portal_form_type(type))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad request");
    size_t got = 0;
    while (got < req->content_len) {
        const int n = httpd_req_recv(req, body + got, req->content_len - got);
        if (n <= 0) return ESP_FAIL;        /* the server closes the connection */
        got += (size_t)n;
    }
    wifi_creds_t creds;
    const char *why = portal_form(body, got, &creds);
    memset(body, 0, sizeof body);
    if (!why && !s_host.submit(&creds)) why = "One moment: still busy with the last try.";
    memset(&creds, 0, sizeof creds);
    if (!why) return send_json(req, "{\"ok\":true}");
    char json[128] = "{\"ok\":false,\"error\":\"";        /* why is one of portal.c's plain sentences */
    strlcat(json, why, sizeof json);
    strlcat(json, "\"}", sizeof json);
    return send_json(req, json);
}

static esp_err_t answer(httpd_req_t *req)
{
    if (!own_network(req)) return ESP_FAIL;     /* close without a word */
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const bool post = req->method == HTTP_POST;
    const route_t route = portal_route(req->uri, post);
    /* what changes anything must come from the page itself */
    if (post && (!header_is(req, "Host", PORTAL_IP, false) || !header_is(req, "Origin", "http://" PORTAL_IP, true)))
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Not from here");
    s_host.requested(route == ROUTE_PAGE);
    switch (route) {
    case ROUTE_PAGE:
        httpd_resp_set_type(req, "text/html; charset=utf-8");
        httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
        return httpd_resp_send(req, (const char *)PAGE_GZ, sizeof PAGE_GZ);
    case ROUTE_NETWORKS: return networks(req);
    case ROUTE_CITIES: return cities(req);
    case ROUTE_STATUS: {
        int stage = 0, fail = 0, saved = 0;
        uint32_t who = 0;
        s_host.status(&stage, &fail, &saved, &who);
        char json[128] = "{\"stage\":\"";
        strlcat(json, setup_stage_name(stage), sizeof json);
        strlcat(json, "\",\"fail\":\"", sizeof json);
        strlcat(json, setup_fail_name(fail), sizeof json);
        /* whether a network that worked is kept: empty until that is known */
        strlcat(json, "\",\"saved\":\"", sizeof json);
        strlcat(json, saved > 0 ? "yes" : saved < 0 ? "no" : "", sizeof json);
        /* whose try this is about: a page names a network and a city only for its own */
        const size_t at = strlen(json);
        snprintf(json + at, sizeof json - at, "\",\"by\":\"%" PRIu32 "\"}", who);
        return send_json(req, json);
    }
    case ROUTE_CONNECT: return connect_to(req);
    case ROUTE_SCAN:
        s_host.scan();
        return send_json(req, "{\"ok\":true}");
    default: return redirect(req);
    }
}

bool setup_page_start(const setup_page_host_t *host)
{
    if (s_server) return true;
    s_host = *host;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();    /* one task: one request at a time */
    cfg.core_id = 0;
    cfg.stack_size = 6144;
    /* in the slow memory: internal memory runs short while setup is open, and no handler writes flash */
    cfg.task_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    cfg.max_open_sockets = 4;
    cfg.lru_purge_enable = true;                    /* phones open several and leave them */
    cfg.recv_wait_timeout = 3;
    cfg.send_wait_timeout = 3;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    if (httpd_start(&s_server, &cfg) != ESP_OK) return false;
    const httpd_uri_t get = { .uri = "/*", .method = HTTP_GET, .handler = answer };
    const httpd_uri_t post = { .uri = "/*", .method = HTTP_POST, .handler = answer };
    if (httpd_register_uri_handler(s_server, &get) != ESP_OK || httpd_register_uri_handler(s_server, &post) != ESP_OK) {
        setup_page_stop();
        return false;
    }
    return true;
}

void setup_page_stop(void)
{
    if (!s_server) return;
    httpd_stop(s_server);
    s_server = NULL;
}
