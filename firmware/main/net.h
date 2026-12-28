/*
 * The board's Wi-Fi: joining the remembered network, setup by phone, and the time. All of it runs
 * in one task on core 0. It sends nothing but joining the chosen network, asking a time server
 * and reading the weather sheet (weather_net.h; linking to Universe is link_net.c), and no network
 * name, password or address of the radio is ever written to the log.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "living.h"
#include "netview.h"

void net_start(void);
void net_request(unsigned requests);        /* NETREQ_ bits from the screen */
void net_sleep(bool asleep);                /* the radio is off while the screen sleeps */
void net_status(netview_t *out);
void net_outside(outside_t *out);           /* the time, the place and its weather */
void net_words(char *out, size_t room);     /* for the log: "wifi on, -52 dBm" */
