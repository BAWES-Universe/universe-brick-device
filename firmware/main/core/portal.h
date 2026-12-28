/*
 * The small web side of Wi-Fi setup, with no sockets: the form the phone sends, the list of
 * networks it is shown, the answers to its name lookups, which address asks for what, and the
 * text of the code on the screen. Plain C.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "setup.h"

#define PORTAL_IP "192.168.4.1"
#define PORTAL_URL "http://192.168.4.1/"
#define PORTAL_BODY_MAX 512         /* a form longer than this is refused */
#define PORTAL_NETWORKS 20          /* shown to the phone */

/*
 * Reads ssid=..&pass=..&tz=..&off=..&city=.. as a browser sends it. Returns NULL and fills *out, or a
 * short sentence for the person. Nothing is taken that is not checked.
 */
const char *portal_form(const char *body, size_t len, wifi_creds_t *out);

typedef struct {
    char name[WIFI_SSID_MAX + 1];
    int8_t rssi;
    bool open, unusable;            /* unusable: needs a company sign-in */
} portal_net_t;

/* Drops hidden and unreadable names, keeps the strongest of each name, strongest first. */
int portal_sort(portal_net_t *list, int n);
/* [{"name":"..","bars":3,"open":false,"unusable":false},..]; returns the length. */
size_t portal_networks_json(const portal_net_t *list, int n, char *out, size_t room);

/*
 * Answers one name lookup: every name is at ip. Returns the length of the answer, or 0 for
 * something that is not a plain question.
 */
size_t portal_dns(const uint8_t *q, size_t len, uint8_t *out, size_t room, const uint8_t ip[4]);

/* A request header such as Host or Origin: the whole value, never only its start. */
bool portal_header_exact(const char *value, const char *want);
/* A Content-Type naming a posted form, with or without something after it. */
bool portal_form_type(const char *value);

typedef enum { ROUTE_PAGE, ROUTE_NETWORKS, ROUTE_STATUS, ROUTE_CONNECT, ROUTE_SCAN, ROUTE_REDIRECT, ROUTE_CITIES } route_t;
/* post: the method is POST. Anything unknown, such as a phone's "am I online" address, is sent to the page. */
route_t portal_route(const char *uri, bool post);

/* The time zone name of "/cities?tz=..", or an empty string. */
void portal_query_zone(const char *uri, char *zone, size_t room);
/*
 * {"mine":30,"zone":30,"list":[[number,"name"],[number,"name",land,ground],..]}: the city shown as chosen,
 * the one that goes with the time zone (used when none is chosen), and the cities by name, with which
 * picture or ground for those that have their own. 0 if it does not fit.
 */
size_t portal_cities_json(int mine, int of_zone, char *out, size_t room);

/* WIFI:T:WPA;S:name;P:password;; with the signs that mean something escaped. */
bool portal_wifi_text(const char *name, const char *pass, char *out, size_t room);
