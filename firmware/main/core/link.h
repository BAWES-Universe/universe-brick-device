/*
 * The device's side of linking to Universe: what it says to the gateway, what it keeps, and what it
 * does when anything goes wrong. Plain C, so the same file runs on the board and in the tests. The
 * messages are section 2 of the step 3 build brief; the board only carries them (link_net.c).
 *
 * Nothing here is ever logged but event words: no key, secret, code, address or name.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "link_crypto.h"
#include "talk.h"

#define LINK_MAX_SEATS 32           /* Bricks on one device; more than fit in one message */
#define LINK_NAME_ROOM 41           /* a name is cut to 40 characters by the gateway */
#define LINK_ID_ROOM 65             /* a seat, or the code of a link being made */
#define LINK_TEXT_ROOM 129          /* a challenge or an approval */
#define LINK_URL_ROOM 201           /* what the square holds */
#define LINK_MSG_MAX 4096           /* either way */
#define LINK_SENT_ROOM 720          /* the longest thing we send */
#define LINK_REPLY_MS 20000         /* no answer to a request by then: hang up and try again */
#define LINK_WAIT_MAX_MS 300000     /* the longest wait between tries */

/* ---- kept across power cuts */

typedef enum {
    LINK_KEPT_NONE,         /* not linked (a key may be kept) */
    LINK_KEPT_ANSWERING,    /* Link was pressed; the gateway has not confirmed it yet */
    LINK_KEPT_LINKED,
} link_kept_stage_t;

typedef struct {
    uint8_t version;                /* LINK_KEPT_VERSION */
    uint8_t stage;                  /* link_kept_stage_t */
    uint16_t key_len;
    uint8_t key[LINK_KEY_ROOM];
    char secret[LINK_SECRET_ROOM];  /* shown at the next sign-in */
    char next[LINK_SECRET_ROOM];    /* its digest goes with it, so it is kept before anything is sent */
    char device_code[LINK_ID_ROOM]; /* the link being made, to ask about it after a cut */
    char approval[LINK_TEXT_ROOM];  /* and what the person said Link to */
    uint32_t shown;                 /* what the question read when they did, as one number */
} link_secrets_t;

#define LINK_KEPT_VERSION 1
#define LINK_FRONT_WAIT_MS 2000     /* after the last swipe, before the Brick in front is kept */
#define LINK_KEEP_AGAIN_MS 5000     /* a write or a wipe that failed is tried again after this */

typedef struct {
    uint8_t version;
    uint8_t n, front;
    uint8_t more;                   /* Bricks of the link that did not fit in the message */
    uint32_t link;                  /* which link's list this is, from its key: another's is never shown */
    struct {
        char seat[LINK_ID_ROOM];
        char name[LINK_NAME_ROOM];  /* empty: it has letters our font lacks */
        uint8_t color;              /* index into BRICK_PAL */
    } brick[LINK_MAX_SEATS];
} link_bricks_t;

/* ---- what the screens are told */

typedef enum {
    LINKV_NONE,         /* nothing going on: linked or not */
    LINKV_STARTING,     /* reaching the gateway */
    LINKV_NOT_READY,    /* this build has no gateway address */
    LINKV_CODE,         /* show the square and the six digits */
    LINKV_CONFIRM,      /* "Link to {owner}?" */
    LINKV_SENDING,      /* Link was pressed */
    LINKV_FAILED,       /* it did not happen */
} linkview_stage_t;

typedef struct {
    uint8_t stage;                  /* linkview_stage_t */
    bool linked, online;
    char code[7];
    char url[LINK_URL_ROOM];
    char owner[LINK_NAME_ROOM];     /* empty: letters our font lacks */
    uint8_t n;                      /* Bricks to show: of the confirm question, or on the device */
    struct {
        char name[LINK_NAME_ROOM];
        uint8_t color;
    } brick[LINK_MAX_SEATS];
    uint8_t front;
    uint8_t more;                   /* and how many more there are than these */
    bool update;                    /* Universe wants newer firmware; the link is kept */
    uint16_t confirm_rev;           /* goes up, never to 0, when the question to confirm is another one */
    uint16_t front_rev;             /* goes up when the Brick in front was chosen here, not by a swipe */
    uint16_t bricks_rev;            /* goes up, never to 0, when the list changed */
    uint16_t linked_rev;            /* goes up when a new link is made */
    uint16_t lost_rev;              /* goes up when the link was ended from outside */
    uint16_t gone_rev;              /* goes up when an unlink asked for here is saved: before that, a
                                       restart could bring the old link back */
} linkview_t;

/* what the screens ask: bits, each acted on once */
enum { LINKREQ_BEGIN = 1, LINKREQ_YES = 2, LINKREQ_NO = 4, LINKREQ_CANCEL = 8, LINKREQ_UNLINK = 16, LINKREQ_FRONT = 32 };
/* A Yes says which question was on the screen (its confirm_rev), and a swipe which list (its
 * bricks_rev), so that neither can act on another. */
#define LINKREQ_SEEN(rev) ((uint32_t)(uint16_t)(rev) << 8)

/* ---- what the board does for it */

typedef struct {
    void *ctx;
    bool (*open)(void *ctx);        /* start connecting; link_opened() or link_closed() follows */
    void (*close)(void *ctx);       /* no link_closed() for this one */
    bool (*send)(void *ctx, const char *text, size_t len);
    /* for spoken turns: a binary frame, and a recording done with (wiped). May be NULL with no talking. */
    bool (*send_binary)(void *ctx, const uint8_t *data, size_t len);
    void (*release)(void *ctx, uint8_t *rec);
    void (*unready)(void *ctx);     /* see talk_io_t; may be NULL */
    /* each must be safe against a power cut before it returns true */
    bool (*keep_secrets)(void *ctx, const link_secrets_t *s);
    bool (*keep_bricks)(void *ctx, const link_bricks_t *b);
    /* the seat of the Brick in front, its own small value: a swipe does not rewrite the list */
    bool (*keep_front)(void *ctx, const char seat[LINK_ID_ROOM]);
    bool (*wipe)(void *ctx);        /* false: something kept may still be there */
    void (*note)(void *ctx, const char *words);     /* an event for the log */
    link_rng_t rng;
    void *rng_ctx;
} link_io_t;

typedef struct {
    link_io_t io;
    char model[81], firmware[33];
    link_secrets_t s;
    link_bricks_t b;
    linkview_t v;
    char public_key[LINK_PUBLIC_ROOM];

    uint8_t phase;                  /* link.c */
    bool can;                       /* awake, on Wi-Fi, the time known, an address built in */
    bool starting;                  /* the person asked for a new link */
    bool checking;                  /* finding out by sign-in whether an answered link was made */
    int64_t now, deadline, retry_at, expires_at;
    int tries;
    char device_code[LINK_ID_ROOM], approval[LINK_TEXT_ROOM];   /* of the link being made */
    int64_t resend_at;              /* told to wait: when to say the last thing again */
    char sent[LINK_SENT_ROOM];      /* the last thing said */
    int64_t front_at;               /* when to keep the Brick in front; 0: nothing to keep */
    char kept_front[LINK_ID_ROOM];  /* as last kept */
    bool wipe_due, bricks_due;      /* a wipe, or keeping the list, has yet to work */
    bool old_kept;                  /* neither wiped nor written over: the old link may still be read */
    bool unlinking;                 /* unlinked on the screen, and not yet saved as gone */
    int64_t store_at;               /* when to try it again */
    talk_t *talk;                   /* NULL: nothing is said */
    uint32_t conn;                  /* goes up with each sign-in */
} link_t;

/* `kept`, `bricks` and `front` (a seat) as last kept, or NULL. */
void link_init(link_t *l, const link_io_t *io, const char *model, const char *firmware,
               const link_secrets_t *kept, const link_bricks_t *bricks, const char *front);

/* A few times a second. can_connect: awake, on Wi-Fi, clock set. has_address: a gateway is built in. */
void link_tick(link_t *l, int64_t now_ms, bool can_connect, bool has_address);

void link_opened(link_t *l);
void link_closed(link_t *l);
void link_message(link_t *l, const char *text, size_t len);

/* from the screens */
void link_request(link_t *l, unsigned requests, unsigned front);

const linkview_t *link_view(const link_t *l);

/* Spoken turns (talk.h) over this link, for the Brick in front. sound: room for an answer's sound. */
void link_set_talk(link_t *l, talk_t *t, uint8_t *sound, size_t cap);
/* A recording to send; it is released through link_io_t.release, at once if it cannot go. */
void link_talk(link_t *l, uint8_t *rec, size_t len, unsigned seconds);
/* A binary frame from the gateway. */
void link_binary(link_t *l, const uint8_t *data, size_t len);
