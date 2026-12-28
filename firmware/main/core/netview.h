/*
 * What the screen knows about Wi-Fi and the time, and what it asks the board for. Plain C.
 * The board (net.c) fills netview_t; the screens (netview.c, draw_net.c) only read it.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "setup.h"

#define NET_QR_VERSION 10   /* holds the longest address a link gives: 200 characters */
#define NET_QR_BYTES 408    /* qrcodegen_BUFFER_LEN_FOR_VERSION(10) */

typedef enum { LINK_OFF, LINK_CONNECTING, LINK_ON, LINK_NO_INTERNET } net_link_t;

typedef struct {
    uint8_t link;                   /* net_link_t */
    bool saved;                     /* a network is remembered */
    bool missing;                   /* and it has not been there for a while */
    uint8_t stage, fail;            /* setup_stage_t, setup_fail_t */
    bool phone;                     /* a phone is on the Brick's own network */
    bool show_address, show_manual; /* what to add under the code when a phone needs help */
    char name[SETUP_NAME_ROOM], pass[SETUP_PASS_ROOM];  /* the Brick's own network, while open */
    /* the code that joins it, NET_QR_BYTES from net_code_make: working one out takes longer than a
       frame has, so the board does it off the drawing. NULL: the screen makes its own. */
    const uint8_t *qr;
    bool time_known;
    char time[6];                   /* "10:45" */
} netview_t;

/* what the screens ask of the board */
enum { NETREQ_SETUP = 1, NETREQ_CLOSE = 2, NETREQ_FORGET = 4 };

/* the pages of VIEW_SETUP */
enum { NETPAGE_SETUP, NETPAGE_FORGET };

typedef struct {
    netview_t v;
    uint8_t request;                /* NETREQ_ bits, taken by the board */
    uint8_t page;                   /* NETPAGE_ */
    bool started;                   /* the board has been seen working on this setup */
    float waited;                   /* seconds on the setup screen with no answer from the board */
    float held;                     /* seconds a finger has rested on the Wi-Fi pill */
    bool held_done;                 /* that hold has already asked about forgetting */
    double worked_at;               /* when "Nice to meet you" began, on the animation clock */
} netui_t;

struct world;
struct render;
struct render_op;

/* The code that joins the network of this name and password, as the setup screen shows it. */
bool net_code_make(const char *name, const char *pass, uint8_t qr[NET_QR_BYTES], uint8_t scratch[NET_QR_BYTES]);
/* What the board knows now. */
void world_set_net(struct world *w, const netview_t *v);
/* The NETREQ_ bits asked since the last call, which are then forgotten. */
unsigned world_take_net_request(struct world *w);

/* for apps.c */
void netview_step(struct world *w, float dt);
bool netview_controls_up(struct world *w, bool tap);     /* true if the Wi-Fi pill took it */
void netview_up(struct world *w, bool tap);
void netview_leave(struct world *w);
bool netview_busy(const struct world *w);                /* setup is up: do not dim */
/* The words on the Wi-Fi pill, and whether it is lit. */
const char *netview_pill(const netview_t *v, bool *lit);
