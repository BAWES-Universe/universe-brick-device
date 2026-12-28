#include "setup.h"

#include <stdio.h>
#include <string.h>

/* no 0 O 1 l I: these may be read off the round screen and typed */
static const char NAME_SIGNS[] = "23456789ABCDEFGHJKMNPQRSTUVWXYZ";
static const char PASS_SIGNS[] = "23456789abcdefghjkmnpqrstuvwxyz";

static uint32_t add_ms(uint32_t a, uint32_t b) { return b > UINT32_MAX - a ? UINT32_MAX : a + b; }

static void enter(setup_t *s, setup_stage_t stage)
{
    s->stage = (uint8_t)stage;
    s->stage_ms = 0;
}

static void forget_trial(setup_t *s)
{
    volatile char *p = (volatile char *)&s->trial;     /* volatile, so the wipe is not left out */
    for (size_t i = 0; i < sizeof s->trial; i++) p[i] = 0;
}

int setup_open(setup_t *s, const uint8_t random[12])
{
    if (s->stage != SETUP_OFF) return 0;
    memset(s, 0, sizeof *s);
    memcpy(s->name, "Brick-", 6);
    for (int i = 0; i < 4; i++) s->name[6 + i] = NAME_SIGNS[random[i] % (sizeof NAME_SIGNS - 1)];
    for (int i = 0; i < 8; i++) s->pass[i] = PASS_SIGNS[random[4 + i] % (sizeof PASS_SIGNS - 1)];
    enter(s, SETUP_STARTING);
    return ACT_START;
}

void setup_started(setup_t *s)
{
    if (s->stage == SETUP_STARTING) enter(s, SETUP_SHOW);
}

void setup_station(setup_t *s, bool joined)
{
    if (!setup_is_open(s)) return;
    if (joined) {
        if (s->stations < 255) s->stations++;
        s->quiet_ms = 0;
    } else if (s->stations) {
        s->stations--;
    }
    if (!s->stations) {
        s->alone_ms = s->pageless_ms = 0;
        s->page_seen = false;
        if (s->stage == SETUP_PAGE) enter(s, SETUP_SHOW);      /* the code again */
    }
}

void setup_requested(setup_t *s, bool page)
{
    if (!setup_is_open(s)) return;
    s->quiet_ms = 0;
    if (page) {
        s->page_seen = true;
        if (s->stage == SETUP_SHOW) enter(s, SETUP_PAGE);
    }
}

int setup_submit(setup_t *s, const wifi_creds_t *creds)
{
    if (s->stage != SETUP_SHOW && s->stage != SETUP_PAGE && s->stage != SETUP_FAILED) return 0;
    s->trial = *creds;
    s->who = creds->who;
    s->tries = 1;
    s->reason = 0;
    s->fail = FAIL_NONE;
    s->named = false;
    s->quiet_ms = 0;
    s->back_ms = 0;
    enter(s, SETUP_TRYING);
    return ACT_CONNECT;
}

static int fail(setup_t *s, setup_fail_t why)
{
    s->fail = (uint8_t)why;
    forget_trial(s);
    enter(s, SETUP_FAILED);
    s->back_ms = SETUP_BACK_MS;
    return ACT_DROP;
}

int setup_got_address(setup_t *s)
{
    if (s->stage != SETUP_TRYING) return 0;
    enter(s, SETUP_CHECKING);
    return ACT_CHECK;
}

/* Reason codes of ESP-IDF's wifi_err_reason_t. */
setup_fail_t setup_reason(int reason)
{
    switch (reason) {
    case 2:     /* auth expired */
    case 14:    /* MIC failure */
    case 15:    /* 4-way handshake timed out */
    case 202:   /* auth failed */
    case 204:   /* handshake timed out */
        return FAIL_PASSWORD;
    case 201:   /* no such network */
    case 212:   /* too weak */
        return FAIL_NOT_FOUND;
    default:
        return FAIL_OTHER;
    }
}

int setup_lost(setup_t *s, int reason)
{
    if (s->stage == SETUP_CHECKING) {
        /* dropped just after joining: join again, within the same time limit */
        enter(s, SETUP_TRYING);
        s->named = false;
    }
    if (s->stage != SETUP_TRYING) return 0;
    s->reason = (uint8_t)reason;
    /* a wrong password is tried twice, anything else three times: one miss means little */
    const setup_fail_t why = setup_reason(reason);
    if (s->tries < (why == FAIL_PASSWORD ? 2 : 3)) {
        s->tries++;
        return ACT_CONNECT;
    }
    return fail(s, why);
}

void setup_named(setup_t *s)
{
    if (s->stage == SETUP_CHECKING) s->named = true;
}

int setup_internet(setup_t *s)
{
    if (s->stage == SETUP_DONE) s->fail = FAIL_NONE;    /* a late answer: there is a clock after all */
    if (s->stage != SETUP_CHECKING) return 0;
    enter(s, SETUP_DONE);
    return ACT_SAVE;
}

/* When the remembered network is tried: see SETUP_REJOIN_MS. */
static int remembered(setup_t *s, uint32_t ms)
{
    if (s->stage != SETUP_SHOW && s->stage != SETUP_PAGE && s->stage != SETUP_FAILED) return 0;
    if (s->back_ms) {
        if (ms < s->back_ms) {
            s->back_ms -= ms;
            return 0;
        }
        s->back_ms = 0;
    } else {
        if (s->stations) {
            s->idle_ms = 0;
            return 0;
        }
        s->idle_ms = add_ms(s->idle_ms, ms);
        if (s->idle_ms < (s->retried ? SETUP_REJOIN_MS : SETUP_REJOIN_FIRST_MS)) return 0;
    }
    s->idle_ms = 0;
    s->retried = true;
    return ACT_REJOIN;
}

static int step(setup_t *s, uint32_t ms)
{
    s->stage_ms = add_ms(s->stage_ms, ms);
    if (s->stage == SETUP_TRYING)
        return s->stage_ms >= SETUP_TRY_MS ? fail(s, s->reason ? setup_reason(s->reason) : FAIL_OTHER) : 0;
    if (s->stage == SETUP_CHECKING) {
        if (s->stage_ms < SETUP_CHECK_MS) return 0;
        if (!s->named) return fail(s, FAIL_NO_INTERNET);
        s->fail = FAIL_NO_INTERNET;
        enter(s, SETUP_DONE);
        return ACT_SAVE;
    }
    if (s->stage == SETUP_DONE)
        return s->stage_ms >= (s->fail ? SETUP_UNTIMED_MS : SETUP_DONE_MS) ? setup_close(s) : 0;
    if (s->stage == SETUP_STARTING) return s->stage_ms >= SETUP_TRY_MS ? setup_close(s) : 0;

    if (s->stations) {
        s->quiet_ms = add_ms(s->quiet_ms, ms);
        s->open_ms = 0;
        if (!s->page_seen) s->pageless_ms = add_ms(s->pageless_ms, ms);
        return s->quiet_ms >= SETUP_QUIET_MS ? setup_close(s) : 0;
    }
    s->alone_ms = add_ms(s->alone_ms, ms);
    s->open_ms = add_ms(s->open_ms, ms);
    return s->alone_ms >= SETUP_ALONE_MS ? setup_close(s) : 0;
}

int setup_tick(setup_t *s, uint32_t ms)
{
    if (!setup_is_open(s)) return 0;
    const bool had_failed = s->stage == SETUP_FAILED;
    const int what = step(s, ms);
    /* the try that has just failed: the wait for the remembered network starts now, not ms ago */
    if (!had_failed && s->stage == SETUP_FAILED) return what;
    return what | remembered(s, ms);    /* nothing once closed: the stage is SETUP_OFF */
}

int setup_close(setup_t *s)
{
    if (!setup_is_open(s)) return 0;
    memset(s, 0, sizeof *s);        /* the passwords go too */
    return ACT_STOP;
}

const char *setup_stage_name(int stage)
{
    static const char *const name[] = { "off", "starting", "waiting", "page", "trying", "checking", "done", "failed" };
    return stage >= SETUP_OFF && stage <= SETUP_FAILED ? name[stage] : "?";
}

const char *setup_fail_name(int fail_code)
{
    static const char *const name[] = { "none", "password", "notfound", "nointernet", "other" };
    return fail_code >= FAIL_NONE && fail_code <= FAIL_OTHER ? name[fail_code] : "other";
}

void setup_line(const setup_t *s, char *out, size_t room)
{
    if (s->stage == SETUP_FAILED)
        snprintf(out, room, "setup: failed, %s, radio reason %d", setup_fail_name(s->fail), s->reason);
    else if (s->stage == SETUP_DONE && s->fail) snprintf(out, room, "setup: done, the time server did not answer");
    else snprintf(out, room, "setup: %s", setup_stage_name(s->stage));
}

uint32_t net_pause_ms(int attempt)
{
    if (attempt < 0) attempt = 0;
    const uint32_t ms = attempt >= 8 ? 300000u : 2000u << attempt;
    return ms > 300000u ? 300000u : ms;
}
