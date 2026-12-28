/*
 * The board's side of linking to Universe (core/link.c does the thinking). The rules:
 *   - one connection, only to the gateway address built into the image, only wss://, and the host's
 *     certificate is always checked against the built-in bundle;
 *   - only while the screen is awake, Wi-Fi is on and the clock is set;
 *   - no key, secret, code, address or name is ever written to the log.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "link.h"

void link_net_start(void);                  /* after the settings area is up */
void link_net_online(bool can_connect);     /* awake, Wi-Fi on, clock set */
void link_net_request(unsigned requests, unsigned front);   /* LINKREQ_ bits from the screen */
bool link_net_view(linkview_t *out);        /* false if linking never started */

/* Spoken turns (core/talk.h), from one task at a time. */
#define LINK_NET_SOUND_CAP (512 * 1024)     /* the most sound an answer may have: well over a minute */

/* The recording is copied, so the caller keeps (and wipes) its own. Returns the turn's number, which
   link_net_talk_view's id carries, or 0 if it was not taken. */
uint16_t link_net_talk(const uint8_t *file, size_t len, unsigned seconds);
void link_net_talk_stop(void);              /* a new hold or a finger on the screen */
void link_net_talk_done(void);              /* the answer was shown and played */
bool link_net_talk_view(talkview_t *out);   /* false if linking never started */
/* The answer's sound of that turn, once its view says sound_ready: the bytes copied, or 0. */
size_t link_net_talk_sound(uint16_t id, uint8_t *out, size_t cap);
