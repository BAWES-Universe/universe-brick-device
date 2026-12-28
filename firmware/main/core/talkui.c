/* Hold to talk, as the screens see it. Plain C; drawing is in draw_talk.c. */
#include <string.h>

#include "life.h"
#include "sound.h"
#include "talkui.h"
#include "world.h"
#include "world_int.h"

#define SEND_WAIT_S 10.0        /* a recording the board says nothing about for this long was lost */
#define PLAY_WAIT_S 100.0       /* and one it never says it played: longer than any answer */
#define READ_LEAST_S 4.0        /* a caption with no sound stays this long, and longer for more words */
#define READ_PER_BYTE_S .06
#define HINT_S 2.5              /* "Hold and talk" */
#define SAID_S 5.0              /* something went wrong */
#define NEWS_S 8.0              /* something was made, or waits for an OK */
#define BAR_S .05

static const char *const TITLES[SAID_COUNT] = {
    "Hold and talk", "No Wi-Fi", "Not linked", "Didn't catch that", "Microphone trouble", "That's all for now",
    "That was too long", "Still busy", "No Brick here", "Couldn't connect", "No answer", "That didn't work",
    "Needs your OK", "Page ready", "Picture ready", "File ready", "New Brick ready",
};
static const char *const NOTES[SAID_COUNT] = {
    "Keep holding while you speak", "Add one under Wi-Fi", "Link to Universe first", "Hold and say it again",
    "Try again", "Try again later", "Say it shorter", "Try again in a moment", "Pick one on your phone",
    "Check your Wi-Fi", "Try again", "Try again",
    "Open your phone", "Open it on your phone", "Open it on your phone", "Open it on your phone",
    "Open it on your phone",
};

const char *talkui_said_title(int said) { return said >= 0 && said < SAID_COUNT ? TITLES[said] : ""; }
const char *talkui_said_note(int said) { return said >= 0 && said < SAID_COUNT ? NOTES[said] : ""; }

static double now(const world_t *w) { return w->clock; }

static void stage(world_t *w, talkui_stage_t s)
{
    w->talk.stage = (uint8_t)s;
    w->talk.began = now(w);
}

static void off(world_t *w) { stage(w, TALKUI_OFF); }

static void said(world_t *w, talkui_said_t what)
{
    w->talk.said = (uint8_t)what;
    stage(w, TALKUI_SAID);
}

static double said_for(int what)
{
    if (what == SAID_HOLD) return HINT_S;
    return what >= SAID_NEEDS_OK ? NEWS_S : SAID_S;
}

/* The answer has been seen and heard, or cut short: what it left to say, then home. */
static void finish(world_t *w)
{
    talkui_t *l = &w->talk;
    const talkview_t *v = l->view;
    l->ask |= TALKDO_DONE;
    if (v && v->needs_ok) said(w, SAID_NEEDS_OK);
    else if (v && v->made >= TALK_MADE_PAGE && v->made <= TALK_MADE_BRICK)
        said(w, (talkui_said_t)(SAID_PAGE + v->made - TALK_MADE_PAGE));
    else off(w);
}

static talkui_said_t why(int reason)
{
    switch (reason) {
    case TALK_TOO_LONG: return SAID_TOO_LONG;
    case TALK_LIMIT: return SAID_LIMIT;
    case TALK_BUSY: return SAID_BUSY;
    case TALK_NO_HEARING: return SAID_NOT_HEARD;
    case TALK_NO_BRICK: return SAID_NO_BRICK;
    case TALK_NOT_LINKED: return SAID_NOT_LINKED;
    case TALK_OFFLINE: return SAID_OFFLINE;
    case TALK_TIMEOUT: return SAID_NO_ANSWER;
    default: return SAID_FAILED;
    }
}

/* What was to start and has not been handed to the board yet does not start. A recording that was to
   be sent is stopped and thrown away. */
static void cancel_starts(talkui_t *l)
{
    if (l->ask & TALKDO_SEND) l->ask |= TALKDO_DROP;
    l->ask &= (uint8_t)~(TALKDO_LISTEN | TALKDO_SEND | TALKDO_PLAY);
}

static void send(world_t *w)
{
    w->talk.ask |= TALKDO_SEND;
    stage(w, TALKUI_WAIT);
    sound_note(880, .08f, WAVE_TRIANGLE, .25f, .25f, 0);     /* heard: after the speaker is back */
}

void talkui_hold(world_t *w, double since)
{
    talkui_t *l = &w->talk;
    l->held = true;
    if (l->stage == TALKUI_LISTEN) return;
    /* a new hold stops what is being said or waited for */
    cancel_starts(l);
    if (l->stage == TALKUI_WAIT) l->ask |= TALKDO_STOP;
    if (l->stage == TALKUI_ANSWER) l->ask |= TALKDO_QUIET | TALKDO_DONE;
    life_wake(w);
    if (!w->net.v.saved) {
        said(w, SAID_NO_WIFI);
    } else if (!w->link.v.linked) {
        said(w, SAID_NOT_LINKED);
    } else {
        stage(w, TALKUI_LISTEN);
        l->began = since;
        if (!++l->take) l->take = 1;    /* 0 is no recording at all */
        l->ask |= TALKDO_LISTEN;
        l->mic = TALKMIC_OFF;
        l->level = 0;
        memset(l->bars, 0, sizeof l->bars);
    }
}

void talkui_release(world_t *w, double t)
{
    talkui_t *l = &w->talk;
    if (l->stage != TALKUI_LISTEN) return;
    if (t - l->began < TALKUI_ENOUGH_S) {
        cancel_starts(l);
        l->ask |= TALKDO_DROP;
        said(w, SAID_HOLD);
    } else {
        send(w);
    }
}

/* out of a talk screen, by a tap or a short press */
static void dismiss(world_t *w)
{
    talkui_t *l = &w->talk;
    if (l->stage == TALKUI_WAIT) {
        cancel_starts(l);
        l->ask |= TALKDO_STOP;
        off(w);
    } else if (l->stage == TALKUI_ANSWER) {
        cancel_starts(l);
        l->ask |= TALKDO_QUIET;
        finish(w);
    } else if (l->stage == TALKUI_SAID) {
        off(w);
    }
}

bool talkui_press(world_t *w)
{
    /* a line that is only being read gets out of the way, and the press does what it always does */
    const bool only_said = w->talk.stage == TALKUI_SAID;
    dismiss(w);
    return !only_said;
}

void talkui_down(world_t *w)
{
    /* the answer stops as the finger comes down; the rest waits for the whole tap */
    if (w->talk.stage == TALKUI_ANSWER) {
        dismiss(w);
        w->p.talk_spent = true;
    }
}

void talkui_up(world_t *w, bool tap)
{
    if (tap && !w->p.talk_spent) dismiss(w);
}

void world_talk_off(world_t *w)
{
    talkui_t *l = &w->talk;
    cancel_starts(l);
    if (l->stage == TALKUI_LISTEN) l->ask |= TALKDO_DROP;
    if (l->stage == TALKUI_WAIT) l->ask |= TALKDO_STOP;
    if (l->stage == TALKUI_ANSWER) l->ask |= TALKDO_QUIET | TALKDO_DONE;
    off(w);
}

void talkui_doze(world_t *w)
{
    /* a turn being waited for goes on behind the dark screen; the rest ends with the light */
    if (w->talk.stage != TALKUI_WAIT) world_talk_off(w);
}

bool talkui_busy(const world_t *w)
{
    return w->talk.stage == TALKUI_LISTEN || w->talk.stage == TALKUI_ANSWER || w->talk.stage == TALKUI_SAID;
}

bool world_talking(const world_t *w) { return w->talk.stage != TALKUI_OFF; }

/* the view is of the turn this screen is waiting for or showing */
static const talkview_t *mine(const world_t *w)
{
    const talkui_t *l = &w->talk;
    return l->view && l->turn && l->view->id == l->turn ? l->view : NULL;
}

bool world_talk_wants_wake(world_t *w)
{
    talkui_t *l = &w->talk;
    const talkview_t *v = mine(w);
    if (l->stage != TALKUI_WAIT || !w->dozing || !v || (v->stage != TALKV_ANSWER && v->stage != TALKV_FAILED)) {
        if (!w->dozing) l->woke = false;
        return false;
    }
    if (l->woke) return false;
    l->woke = true;
    return true;
}

void world_set_talk(world_t *w, const talkin_t *in)
{
    talkui_t *l = &w->talk;
    l->view = in->view;
    if (in->take == l->take && l->take) {
        l->mic = in->mic;
        if (in->taken == TALKTAKE_SENT) l->turn = in->turn;
    }
    l->level = in->level;
    l->voice = in->voice;
    l->progress = in->progress;
    const double t = now(w) - l->began;

    switch (l->stage) {
    case TALKUI_LISTEN:
        l->turn = 0;
        if (l->mic == TALKMIC_FAILED) {
            l->ask |= TALKDO_DROP;
            said(w, SAID_MIC);
        } else if (t >= TALKUI_HOLD_S + TALKUI_MOST_S) {
            send(w);            /* as long as it gets */
        } else if (now(w) - l->bar_at >= BAR_S) {
            l->bar_at = now(w);
            memmove(l->bars, l->bars + 1, TALKUI_BARS - 1);
            l->bars[TALKUI_BARS - 1] = l->level;
        }
        break;
    case TALKUI_WAIT: {
        if (in->take == l->take && in->taken == TALKTAKE_NOTHING) {
            said(w, SAID_NOT_HEARD);
            break;
        }
        if (in->take == l->take && in->taken == TALKTAKE_LOST) {
            said(w, SAID_FAILED);
            break;
        }
        const talkview_t *v = mine(w);
        if (!v) {
            if (!l->turn && t >= SEND_WAIT_S) said(w, SAID_FAILED);
            break;
        }
        if (v->stage == TALKV_NONE) off(w);
        else if (w->dozing) break;          /* shown once the screen is lit again */
        else if (v->stage == TALKV_FAILED) {
            l->ask |= TALKDO_DONE;
            said(w, why(v->reason));
        } else if (v->stage == TALKV_ANSWER) {
            stage(w, TALKUI_ANSWER);
            l->played_asked = false;
        }
        break;
    }
    case TALKUI_ANSWER: {
        const talkview_t *v = mine(w);
        if (!v || v->stage != TALKV_ANSWER) {
            cancel_starts(l);
            l->ask |= TALKDO_QUIET;     /* no voice goes on behind a closed screen */
            off(w);
        } else if (l->played_asked) {
            if (in->played != l->turn && t >= PLAY_WAIT_S) l->ask |= TALKDO_QUIET;     /* still going, maybe */
            if (in->played == l->turn || t >= PLAY_WAIT_S) finish(w);
        } else if (v->sound_ready) {
            l->ask |= TALKDO_PLAY;
            l->played_asked = true;
            l->began = now(w);
        } else if (!v->sound_wanted) {
            double read = READ_PER_BYTE_S * (double)strlen(v->caption);
            if (read < READ_LEAST_S) read = READ_LEAST_S;
            if (t >= read) finish(w);
        }
        break;
    }
    case TALKUI_SAID:
        if (t >= said_for(l->said)) off(w);
        break;
    default:
        break;
    }
}

void world_take_talk(world_t *w, talkask_t *out)
{
    talkui_t *l = &w->talk;
    const talkview_t *v = mine(w);
    out->bits = l->ask;
    out->take = l->take;
    out->open = l->stage == TALKUI_LISTEN || l->stage == TALKUI_WAIT
                || (l->stage == TALKUI_ANSWER && v && v->sound_wanted);
    l->ask = 0;
}
