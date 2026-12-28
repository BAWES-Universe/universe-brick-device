/*
 * Hold to talk, as the screens see it: the hold, what is shown while the Brick listens, thinks and
 * answers, and what is asked of the board's voice (main/talk_board.c). Plain C; drawing is in
 * draw_talk.c. The link's side of a turn is talk.c.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "talk.h"

#define TALKUI_HOLD_S .35           /* held this long, the Brick listens */
#define TALKUI_ENOUGH_S .6          /* held less than this altogether: nothing was said */
#define TALKUI_MOST_S 30            /* the longest recording; the gateway's own limit is not told to us */
#define TALKUI_COUNT_S 5            /* counted down in the last of them */
#define TALKUI_STILL_S 8            /* "Still on it" after this long at work */
#define TALKUI_BARS 7

/* asked of the board, each a bit; done in this order */
enum {
    TALKDO_QUIET = 1,               /* stop the voice */
    TALKDO_DROP = 2,                /* stop listening and forget what was heard */
    TALKDO_STOP = 4,                /* give the turn up */
    TALKDO_DONE = 8,                /* the answer has been shown */
    TALKDO_LISTEN = 16,             /* microphones on, for hold number `take` */
    TALKDO_SEND = 32,               /* microphones off, and say what was heard */
    TALKDO_PLAY = 64,               /* play the answer's sound */
};

typedef struct {
    uint8_t bits;
    uint16_t take;
    bool open;                      /* a turn is under way: Wi-Fi and the link stay up, asleep too */
} talkask_t;

enum { TALKMIC_OFF, TALKMIC_ON, TALKMIC_FAILED };
enum { TALKTAKE_WAIT, TALKTAKE_SENT, TALKTAKE_NOTHING, TALKTAKE_LOST };

/* what the board tells, every frame */
typedef struct {
    uint16_t take;                  /* the hold that mic, taken and turn are about */
    uint8_t mic;                    /* TALKMIC_ */
    uint8_t level;                  /* how loud the microphones hear, 0 to 255 */
    uint8_t taken;                  /* TALKTAKE_: what became of the recording */
    uint16_t turn;                  /* TALKTAKE_SENT: the turn's id, as in view->id */
    uint16_t played;                /* the last turn whose sound has been played out, or could not be */
    uint16_t progress;              /* how far the sound has got, 0 to 1000 */
    uint8_t voice;                  /* how loud the voice is, 0 to 255 */
    const talkview_t *view;         /* the turn, or NULL; stays as it is until the next call */
} talkin_t;

typedef enum { TALKUI_OFF, TALKUI_LISTEN, TALKUI_WAIT, TALKUI_ANSWER, TALKUI_SAID } talkui_stage_t;

/* the short lines: one thing that happened, and what to do */
typedef enum {
    SAID_HOLD, SAID_NO_WIFI, SAID_NOT_LINKED, SAID_NOT_HEARD, SAID_MIC, SAID_LIMIT, SAID_TOO_LONG, SAID_BUSY,
    SAID_NO_BRICK, SAID_OFFLINE, SAID_NO_ANSWER, SAID_FAILED, SAID_NEEDS_OK, SAID_PAGE, SAID_PICTURE,
    SAID_FILE, SAID_NEW_BRICK, SAID_COUNT
} talkui_said_t;

typedef struct {
    uint8_t stage, said, ask, mic, level, voice;
    bool held;                      /* this press of the button has become a hold */
    bool played_asked, woke;
    uint16_t take, turn, progress;
    uint8_t bars[TALKUI_BARS];
    double began;                   /* when this stage began, on the board's clock */
    double bar_at;                  /* when the bars last moved */
    const talkview_t *view;
} talkui_t;

struct world;
void talkui_hold(struct world *w, double since);    /* the button has been held long enough */
void talkui_release(struct world *w, double t);     /* and let go, after a hold */
bool talkui_press(struct world *w);                 /* a short press on a talk screen; false: it goes on */
void talkui_down(struct world *w);                  /* a finger on a talk screen */
void talkui_up(struct world *w, bool tap);
void talkui_doze(struct world *w);                  /* the screen is about to dim */
bool talkui_busy(const struct world *w);            /* listening or answering: do not dim */
/* What the screen shows as words for a SAID_, and what to do under it ("" for nothing) */
const char *talkui_said_title(int said);
const char *talkui_said_note(int said);
