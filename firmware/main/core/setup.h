/*
 * Wi-Fi setup by phone, as a state machine: what happens when, how long each step may take and
 * what the person is told. Plain C with no radio, so every way it can fail is tested on a PC.
 * The board (net.c) feeds it events and does what the returned actions say.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SETUP_NAME_ROOM 12          /* "Brick-7F3K" */
#define SETUP_PASS_ROOM 12          /* 8 signs: WPA2 takes no fewer, and they may have to be typed */
#define WIFI_SSID_MAX 32
#define WIFI_PASS_MAX 64

#define SETUP_ALONE_MS   (5 * 60 * 1000)    /* nobody on the Brick's network: close */
#define SETUP_QUIET_MS   (10 * 60 * 1000)   /* a phone joined but asks nothing: close */
#define SETUP_ADDRESS_MS (20 * 1000)        /* joined, no page: show the address */
#define SETUP_MANUAL_MS  (20 * 1000)        /* nobody joined: show the name and password too */
#define SETUP_TRY_MS     (25 * 1000)
#define SETUP_CHECK_MS   (12 * 1000)        /* for the time server to answer */
#define SETUP_DONE_MS    (5 * 1000)
#define SETUP_UNTIMED_MS (10 * 1000)       /* longer: there is something to read */
/*
 * The remembered network stays the Brick's until a new one works. While no phone has joined it is
 * tried again, far enough apart that a phone can get in between; after a failed try, at once.
 */
#define SETUP_REJOIN_FIRST_MS (10 * 1000)  /* after the list of networks has been looked for */
#define SETUP_REJOIN_MS       (30 * 1000)
#define SETUP_BACK_MS         (2 * 1000)   /* first the phone hears what failed */

typedef enum {
    SETUP_OFF, SETUP_STARTING, SETUP_SHOW, SETUP_PAGE, SETUP_TRYING, SETUP_CHECKING, SETUP_DONE, SETUP_FAILED,
} setup_stage_t;

typedef enum { FAIL_NONE, FAIL_PASSWORD, FAIL_NOT_FOUND, FAIL_NO_INTERNET, FAIL_OTHER } setup_fail_t;

/* what the board must do next; several may be set */
enum {
    ACT_START = 1,          /* open the Brick's own network and its pages */
    ACT_CONNECT = 2,        /* try the network in s->trial */
    ACT_CHECK = 4,          /* ask the time server, to see that there is internet */
    ACT_SAVE = 8,           /* it works: remember s->trial */
    ACT_DROP = 16,          /* that did not work: stop trying it */
    ACT_STOP = 32,          /* close the Brick's own network and go back to the remembered one */
    ACT_REJOIN = 64,        /* try the remembered network, if there is one and it is not joined */
};

typedef struct {
    char ssid[WIFI_SSID_MAX + 1];
    char pass[WIFI_PASS_MAX + 1];
    char zone[41];                  /* the phone's time zone name, may be empty */
    int16_t offset_min;             /* and its offset now, minutes east of UTC */
    uint16_t city;                  /* chosen on the page (city.h), 0: the one that goes with the zone */
    uint32_t who;                   /* the page's own number, told back with the status; 0: not said */
} wifi_creds_t;

typedef struct {
    uint8_t stage, fail;            /* setup_stage_t, setup_fail_t */
    uint8_t stations;               /* phones on the Brick's network */
    bool page_seen;
    bool named;                     /* the tried network answers name lookups */
    uint32_t stage_ms;              /* in this stage */
    uint32_t alone_ms;              /* with no phone */
    uint32_t quiet_ms;              /* with no request */
    uint32_t pageless_ms;           /* a phone, but no page yet */
    uint32_t open_ms;               /* since the network came up, with no phone ever */
    uint32_t idle_ms;               /* with no phone, since the remembered network was last tried */
    uint32_t back_ms;               /* not 0: this long until it is tried after a failed one */
    bool retried;                   /* it has been tried once since setup opened */
    uint8_t tries, reason;          /* of the trial; reason is the radio's last */
    uint32_t who;                   /* whose try it is: the trial's wifi_creds_t.who, kept when that is wiped */
    char name[SETUP_NAME_ROOM], pass[SETUP_PASS_ROOM];
    wifi_creds_t trial;
} setup_t;

/* Opens setup with a new name and password made from random bytes (12 of them). */
int setup_open(setup_t *s, const uint8_t random[12]);
void setup_started(setup_t *s);                 /* the Brick's network is up */
void setup_station(setup_t *s, bool joined);    /* a phone came or went */
void setup_requested(setup_t *s, bool page);    /* a request from the phone; page: the page itself */
/* The phone sent a network. Returns ACT_CONNECT, or 0 when it is not the moment for one. */
int setup_submit(setup_t *s, const wifi_creds_t *creds);
int setup_got_address(setup_t *s);              /* joined the tried network */
int setup_lost(setup_t *s, int reason);         /* could not join, or dropped; the radio's reason code */
int setup_internet(setup_t *s);                 /* the time server answered */
/*
 * The time server's name was looked up. Some networks block the time server itself: one that gave an
 * address and answers names is still saved, as done with fail FAIL_NO_INTERNET (on, but no clock).
 */
void setup_named(setup_t *s);
int setup_tick(setup_t *s, uint32_t ms);
int setup_close(setup_t *s);

static inline bool setup_is_open(const setup_t *s) { return s->stage != SETUP_OFF; }
static inline bool setup_show_address(const setup_t *s) { return s->stage == SETUP_SHOW && s->pageless_ms >= SETUP_ADDRESS_MS; }
static inline bool setup_show_manual(const setup_t *s) { return s->stage == SETUP_SHOW && !s->stations && s->open_ms >= SETUP_MANUAL_MS; }

setup_fail_t setup_reason(int reason);
/* Words for the log and the page's status: never a network's name or password. */
const char *setup_stage_name(int stage);
const char *setup_fail_name(int fail);
/* The one log line about setup, such as "setup: failed, wrong password". */
void setup_line(const setup_t *s, char *out, size_t room);

/* Pauses between tries to reach the remembered network: 2 s, doubling, at most 5 minutes. */
uint32_t net_pause_ms(int attempt);
