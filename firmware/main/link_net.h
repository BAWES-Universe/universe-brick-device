/*
 * The board's side of linking to Universe (core/link.c does the thinking). The rules:
 *   - one connection, only to the gateway address built into the image, only wss://, and the host's
 *     certificate is always checked against the built-in bundle;
 *   - only while the screen is awake, Wi-Fi is on and the clock is set;
 *   - no key, secret, code, address or name is ever written to the log.
 */
#pragma once

#include <stdbool.h>

#include "link.h"

void link_net_start(void);                  /* after the settings area is up */
void link_net_online(bool can_connect);     /* awake, Wi-Fi on, clock set */
void link_net_request(unsigned requests, unsigned front);   /* LINKREQ_ bits from the screen */
bool link_net_view(linkview_t *out);        /* false if linking never started */
