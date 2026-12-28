#include "portal.h"

#include <stdio.h>

#include "city.h"

#include <string.h>

static int hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* One value, undone from the way forms are written. -1: broken, holds a zero byte, or too long. */
static int decode(const char *in, size_t len, char *out, size_t room)
{
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            if (i + 2 >= len || hex(in[i + 1]) < 0 || hex(in[i + 2]) < 0) return -1;
            c = (unsigned char)(hex(in[i + 1]) * 16 + hex(in[i + 2]));
            i += 2;
        }
        if (!c || n + 1 >= room) return -1;
        out[n++] = (char)c;
    }
    out[n] = 0;
    return (int)n;
}

static bool zone_name_ok(const char *s)
{
    for (; *s; s++) {
        const char c = *s;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
              || c == '/' || c == '_' || c == '-' || c == '+')) return false;
    }
    return true;
}

const char *portal_form(const char *body, size_t len, wifi_creds_t *out)
{
    static const char *const BAD = "That did not arrive properly. Please try again.";
    memset(out, 0, sizeof *out);
    if (!body || !len || len > PORTAL_BODY_MAX) return BAD;

    char number[8] = "", city[8] = "", who[12] = "";
    unsigned seen = 0;
    size_t at = 0;
    while (at < len) {
        const char *field = body + at;
        const char *amp = memchr(field, '&', len - at);
        const size_t flen = amp ? (size_t)(amp - field) : len - at;
        const char *eq = memchr(field, '=', flen);
        if (!eq) return BAD;
        const size_t klen = (size_t)(eq - field), vlen = flen - klen - 1;
        char *to;
        size_t room;
        unsigned bit;
        const char *too_long = BAD;
        if (klen == 4 && !memcmp(field, "ssid", 4)) {
            to = out->ssid, room = sizeof out->ssid, bit = 1;
            too_long = "That network name is too long.";
        } else if (klen == 4 && !memcmp(field, "pass", 4)) {
            to = out->pass, room = sizeof out->pass + 1, bit = 2;
            too_long = "That password is too long.";
        } else if (klen == 2 && !memcmp(field, "tz", 2)) {
            to = out->zone, room = sizeof out->zone, bit = 4;
        } else if (klen == 3 && !memcmp(field, "off", 3)) {
            to = number, room = sizeof number, bit = 8;
        } else if (klen == 4 && !memcmp(field, "city", 4)) {
            to = city, room = sizeof city, bit = 16;
        } else if (klen == 2 && !memcmp(field, "id", 2)) {
            to = who, room = sizeof who, bit = 32;
        } else {
            return BAD;
        }
        if (seen & bit) return BAD;
        seen |= bit;
        /* the password's room is one more than it may hold, so an over-long one is told apart */
        char pass_in[WIFI_PASS_MAX + 2];
        if (decode(eq + 1, vlen, bit == 2 ? pass_in : to, room) < 0) return too_long;
        if (bit == 2) {
            if (strlen(pass_in) > WIFI_PASS_MAX) return too_long;
            memcpy(out->pass, pass_in, strlen(pass_in) + 1);
        }
        at += flen + 1;
    }

    if (!(seen & 1) || !out->ssid[0]) return "Choose a network first.";
    const size_t plen = strlen(out->pass);
    if (plen && plen < 8) return "A Wi-Fi password has at least 8 characters.";
    if (plen == WIFI_PASS_MAX) {
        for (size_t i = 0; i < plen; i++)
            if (hex(out->pass[i]) < 0) return "That password is too long.";
    }
    for (size_t i = 0; i < plen; i++)
        if ((unsigned char)out->pass[i] < 0x20 || out->pass[i] == 0x7F) return BAD;
    if (!zone_name_ok(out->zone)) out->zone[0] = 0;

    const char *p = number;
    const int sign = *p == '-' ? -1 : 1;
    if (*p == '-') p++;
    int minutes = 0;
    for (; *p >= '0' && *p <= '9'; p++) minutes = minutes * 10 + (*p - '0');
    if (*p || minutes > 14 * 60) minutes = 0;
    out->offset_min = (int16_t)(sign * minutes);
    int number_of_city = 0;
    for (p = city; *p >= '0' && *p <= '9'; p++) number_of_city = number_of_city * 10 + (*p - '0');
    if (*p || !city_known(number_of_city)) number_of_city = 0;
    out->city = (uint16_t)number_of_city;
    uint64_t of_page = 0;
    for (p = who; *p >= '0' && *p <= '9'; p++) of_page = of_page * 10 + (unsigned)(*p - '0');
    out->who = *p || of_page > UINT32_MAX ? 0 : (uint32_t)of_page;
    return NULL;
}

/* ---------------------------------------------------------------- the list of cities */

void portal_query_zone(const char *uri, char *zone, size_t room)
{
    zone[0] = 0;
    const char *at = strchr(uri, '?');
    if (!at || strncmp(at + 1, "tz=", 3)) return;
    at += 4;
    if (decode(at, strcspn(at, "&#"), zone, room) < 0 || !zone_name_ok(zone)) zone[0] = 0;
}

size_t portal_cities_json(int mine, int of_zone, char *out, size_t room)
{
    int n = snprintf(out, room, "{\"mine\":%d,\"zone\":%d,\"list\":[", city_known(mine) ? mine : 0,
                     city_known(of_zone) ? of_zone : 0);
    if (n < 0 || (size_t)n >= room) return 0;
    size_t at = (size_t)n;
    for (int i = 0; i < city_count(); i++) {
        int number = 0, land = 0, ground = 0;
        const char *name = city_at(i, &number);
        city_drawn(i, &land, &ground);
        /* most are the small town on grass, and say nothing of it */
        char drawn[24] = "";
        if (land != LAND_TOWN || ground != GROUND_GRASS) snprintf(drawn, sizeof drawn, ",%d,%d", land, ground);
        n = snprintf(out + at, room - at, "%s[%d,\"%s\"%s]", i ? "," : "", number, name, drawn);
        if (n < 0 || at + (size_t)n + 3 > room) return 0;
        at += (size_t)n;
    }
    memcpy(out + at, "]}", 3);
    return at + 2;
}

/* ---------------------------------------------------------------- the list of networks */

/* Whole, well-formed UTF-8 with no control signs: only such a name can be shown and sent back. */
static bool readable(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        const unsigned char c = *p++;
        int more;
        unsigned code, low;
        if (c < 0x80) {
            if (c < 0x20 || c == 0x7F) return false;
            continue;
        }
        if (c >= 0xC2 && c <= 0xDF) more = 1, code = c & 0x1F, low = 0x80;
        else if (c >= 0xE0 && c <= 0xEF) more = 2, code = c & 0x0F, low = 0x800;
        else if (c >= 0xF0 && c <= 0xF4) more = 3, code = c & 0x07, low = 0x10000;
        else return false;
        while (more--) {
            if ((*p & 0xC0) != 0x80) return false;
            code = code << 6 | (*p++ & 0x3F);
        }
        if (code < low || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return false;
    }
    return true;
}

int portal_sort(portal_net_t *list, int n)
{
    int kept = 0;
    for (int i = 0; i < n; i++) {
        portal_net_t one = list[i];
        one.name[WIFI_SSID_MAX] = 0;
        if (!one.name[0] || !readable(one.name)) continue;
        int same = 0;
        while (same < kept && strcmp(list[same].name, one.name)) same++;
        if (same < kept) {
            if (one.rssi <= list[same].rssi) continue;
            memmove(&list[same], &list[same + 1], (size_t)(kept - same - 1) * sizeof *list);
            kept--;
        }
        int at = kept;
        while (at > 0 && list[at - 1].rssi < one.rssi) at--;
        memmove(&list[at + 1], &list[at], (size_t)(kept - at) * sizeof *list);
        list[at] = one;
        kept++;
    }
    return kept > PORTAL_NETWORKS ? PORTAL_NETWORKS : kept;
}

/* a quoted JSON string; false if it does not fit. A name is text and nothing else. */
static bool json_string(char *out, size_t room, size_t *at, const char *s)
{
    size_t n = *at;
#define PUT(c) do { if (n + 1 >= room) return false; out[n++] = (char)(c); } while (0)
    PUT('"');
    for (; *s; s++) {
        const unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            PUT('\\');
            PUT(c);
        } else if (c < 0x20 || c == '<' || c == '>' || c == '&') {
            char u[8];
            snprintf(u, sizeof u, "\\u%04x", c);
            for (int i = 0; i < 6; i++) PUT(u[i]);
        } else {
            PUT(c);
        }
    }
    PUT('"');
#undef PUT
    *at = n;
    return true;
}

size_t portal_networks_json(const portal_net_t *list, int n, char *out, size_t room)
{
    if (room < 3) return 0;
    size_t at = 0;
    out[at++] = '[';
    for (int i = 0; i < n; i++) {
        const size_t before = at;
        const int bars = list[i].rssi >= -55 ? 4 : list[i].rssi >= -66 ? 3 : list[i].rssi >= -77 ? 2 : 1;
        char tail[64];
        const int tlen = snprintf(tail, sizeof tail, ",\"bars\":%d,\"open\":%s,\"unusable\":%s}",
                                  bars, list[i].open ? "true" : "false", list[i].unusable ? "true" : "false");
        const char *head = i ? ",{\"name\":" : "{\"name\":";
        const size_t hlen = strlen(head);
        if (at + hlen >= room) break;
        memcpy(out + at, head, hlen);
        at += hlen;
        if (!json_string(out, room, &at, list[i].name) || at + (size_t)tlen + 1 >= room) {
            at = before;        /* a whole entry or none of it */
            break;
        }
        memcpy(out + at, tail, (size_t)tlen);
        at += (size_t)tlen;
    }
    out[at++] = ']';
    out[at] = 0;
    return at;
}

/* ---------------------------------------------------------------- name lookups */

size_t portal_dns(const uint8_t *q, size_t len, uint8_t *out, size_t room, const uint8_t ip[4])
{
    if (len < 12 + 5 || (q[2] & 0xF8) || q[4] || q[5] != 1) return 0;   /* a question, one of them */
    size_t at = 12;
    while (at < len && q[at]) {
        if (q[at] > 63) return 0;
        at += 1u + q[at];
    }
    at += 1 + 4;                                    /* the end of the name, its type and class */
    if (at > len || at > 12 + 255 + 4) return 0;
    const bool address = q[at - 4] == 0 && q[at - 3] == 1 && q[at - 2] == 0 && q[at - 1] == 1;
    const size_t total = at + (address ? 16 : 0);
    if (total > room) return 0;
    memcpy(out, q, at);
    out[2] = (uint8_t)(0x84 | (q[2] & 0x01));       /* an answer, and we are the authority */
    out[3] = 0;                                     /* no error */
    out[6] = 0, out[7] = address ? 1 : 0;           /* other kinds of question get an empty answer */
    out[8] = out[9] = out[10] = out[11] = 0;
    if (address) {
        static const uint8_t record[] = { 0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 1, 0, 4 };
        memcpy(out + at, record, sizeof record);
        memcpy(out + at + sizeof record, ip, 4);
    }
    return total;
}

route_t portal_route(const char *uri, bool post)
{
    const size_t n = strcspn(uri, "?#");
#define IS(path) (n == sizeof(path) - 1 && !memcmp(uri, path, n))
    if (post) {
        if (IS("/connect")) return ROUTE_CONNECT;
        if (IS("/scan")) return ROUTE_SCAN;
        return ROUTE_REDIRECT;
    }
    if (IS("/")) return ROUTE_PAGE;
    if (IS("/networks")) return ROUTE_NETWORKS;
    if (IS("/status")) return ROUTE_STATUS;
    if (IS("/cities")) return ROUTE_CITIES;
#undef IS
    return ROUTE_REDIRECT;
}

bool portal_wifi_text(const char *name, const char *pass, char *out, size_t room)
{
    size_t n = 0;
    const char *part[] = { "WIFI:T:WPA;S:", name, ";P:", pass, ";;" };
    for (int i = 0; i < 5; i++)
        for (const char *p = part[i]; *p; p++) {
            const bool escape = (i == 1 || i == 3) && strchr("\\;,:\"", *p);
            if (n + (escape ? 2u : 1u) >= room) return false;
            if (escape) out[n++] = '\\';
            out[n++] = *p;
        }
    out[n] = 0;
    return true;
}

bool portal_header_exact(const char *value, const char *want) { return !strcmp(value, want); }

bool portal_form_type(const char *value)
{
    static const char form[] = "application/x-www-form-urlencoded";
    if (strncmp(value, form, sizeof form - 1)) return false;
    const char *after = value + sizeof form - 1;
    while (*after == ' ') after++;
    return !*after || *after == ';';         /* nothing but parameters may follow */
}
