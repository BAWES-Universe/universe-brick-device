/*
 * A spoken turn, seen from the device (build brief step 4, section 1): the recording goes to the
 * gateway, what the Brick answers comes back as a few words and a sound. Plain C, so the same file
 * runs on the board and in the tests; link.c carries the messages.
 *
 * The recording is handed over with talk_begin. It is wiped, then given back through `release`, once the
 * gateway has heard it, when the turn is stopped or fails, and when the connection has been gone for a
 * minute. Nothing of a turn is logged but event words.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "link_crypto.h"

struct cJSON;       /* a message already read: cJSON.h */

#define TALK_CHUNK 4096             /* a frame of sound, either way */
#define TALK_CAPTION_ROOM 801       /* 200 characters of up to four bytes */
#define TALK_SEAT_ROOM 65
#define TALK_CONNECT_MS 30000       /* said with no connection (waking, a short drop): waited for this long */
#define TALK_GO_MS 30000            /* no turn_go by then: given up */
#define TALK_ASK_MS 45000           /* nothing heard of an open turn: turn_ask, and again after this long */
#define TALK_MOST_MS 600000         /* and after ten minutes, given up */
#define TALK_SOUND_WAIT_MS 35000    /* an answer whose sound does not start: shown without it */
#define TALK_FRAME_MS 20000         /* or stops coming */
#define TALK_GONE_MS 60000          /* this long with no connection: the turn is dropped */

typedef enum {
    TALKV_NONE,         /* nothing said, or done with */
    TALKV_SENDING,      /* the recording is on its way */
    TALKV_THINKING,     /* heard, being thought about */
    TALKV_WORKING,      /* at work on it: it may take a while */
    TALKV_ANSWER,       /* the answer is here; the sound too once sound_ready */
    TALKV_FAILED,       /* see reason */
    TALKV_CONNECTING,   /* the recording is kept until there is a connection to send it on */
} talkview_stage_t;

typedef enum {
    TALK_NO_REASON,
    TALK_TOO_LONG, TALK_LIMIT, TALK_BUSY, TALK_NO_HEARING, TALK_NO_BRICK, TALK_UNKNOWN, TALK_FAILED_THERE,
    TALK_NOT_LINKED,    /* this device's own */
    TALK_OFFLINE,       /* no connection to Universe */
    TALK_TIMEOUT,       /* ten minutes with no answer */
} talk_reason_t;

typedef enum { TALK_MADE_NOTHING, TALK_MADE_PAGE, TALK_MADE_PICTURE, TALK_MADE_FILE, TALK_MADE_BRICK } talk_made_t;

typedef struct {
    uint8_t stage;                  /* talkview_stage_t */
    uint8_t reason;                 /* talk_reason_t */
    uint8_t made;                   /* talk_made_t */
    bool more, needs_ok;
    bool caption_shown;             /* false: it has letters our font lacks, and caption is empty */
    char caption[TALK_CAPTION_ROOM];
    bool sound_wanted;              /* a sound is still expected */
    bool sound_ready;               /* and it is here, whole: sound_len bytes of MP3 */
    uint32_t sound_len;
    int64_t since;                  /* when it began to wait for the answer, for "Still on it" */
    uint16_t rev;                   /* goes up with every change */
    uint16_t id;                    /* which recording this is about: link_net's, not talk.c's */
} talkview_t;

typedef struct {
    void *ctx;
    bool (*send_text)(void *ctx, const char *text, size_t len);
    bool (*send_binary)(void *ctx, const uint8_t *data, size_t len);
    void (*note)(void *ctx, const char *words);
    void (*release)(void *ctx, uint8_t *rec);   /* the recording, wiped, is the caller's again; may be NULL */
    void (*unready)(void *ctx);     /* a whole sound is about to be wiped: nobody may be reading it; may be NULL */
    link_rng_t rng;
    void *rng_ctx;
} talk_io_t;

typedef struct {
    talk_io_t io;
    talkview_t v;
    uint8_t phase;                  /* talk.c */
    char turn[LINK_TURN_ROOM], seat[TALK_SEAT_ROOM];
    char sha256[LINK_DIGEST_ROOM];
    uint8_t *rec;                   /* the recording; NULL once wiped */
    uint32_t rec_len, seconds, sent;
    bool resent;                    /* the whole turn said again once, after "unknown" */
    bool online;
    uint32_t conn;                  /* which connection the turn was last spoken on */
    int64_t now, heard_at, ended_at, gone_at, ask_at;
    uint8_t *sound;                 /* the caller's, for the answer */
    uint32_t sound_cap, sound_want, sound_got;
    char sound_sha[LINK_DIGEST_ROOM];
} talk_t;

/* sound: room for the answer's sound, the caller's. */
void talk_init(talk_t *t, const talk_io_t *io, uint8_t *sound, size_t cap);

/*
 * A recording of len bytes and seconds long (rounded up), for the Brick at seat. Ends any turn before
 * it. online: connected and signed in; without that the turn waits TALK_CONNECT_MS for it. rec is this
 * turn's until it is released.
 */
void talk_begin(talk_t *t, const char *seat, uint8_t *rec, size_t len, unsigned seconds, bool online,
                uint32_t conn, int64_t now_ms);

/* A new hold or a finger on the screen: nothing more of this turn. */
void talk_stop(talk_t *t);

/* The answer was shown and played. */
void talk_done(talk_t *t);

/* Many times a second. online and conn as in talk_begin; conn goes up with every new sign-in. */
void talk_tick(talk_t *t, int64_t now_ms, bool online, uint32_t conn);

/* Sends the next piece of the recording, if one is due. True while there is more. */
bool talk_pump(talk_t *t);

/* A message of the turn's, already read: turn_go, turn_no, turn_state, answer, sound or sound_end. */
void talk_message(talk_t *t, const char *kind, const struct cJSON *o);

/* A binary frame from the gateway. */
void talk_binary(talk_t *t, const uint8_t *data, size_t len);

/* Link ended or another account: forget it, saying nothing. */
void talk_forget(talk_t *t);

const talkview_t *talk_view(const talk_t *t);
