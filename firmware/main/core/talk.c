#include "talk.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"

enum {
    IDLE,
    WAITING,        /* recorded with no connection: waiting for one */
    ASKED,          /* said turn, waiting for turn_go */
    SENDING,        /* sending the frames */
    SENT,           /* said turn_end: waiting for the answer */
    ANSWERED,       /* the answer is here, its sound maybe coming */
    SOUNDING,       /* the sound is coming */
    HERE,           /* all of it here, being shown */
    FAILED,
};

static const char *const REASONS[] = { "too-long", "limit", "busy", "no-hearing", "no-brick", "unknown", "failed" };
static const char *const MADE[] = { "page", "picture", "file", "brick" };

static void note(const talk_t *t, const char *words)
{
    if (t->io.note) t->io.note(t->io.ctx, words);
}

static void changed(talk_t *t) { t->v.rev++; }

static void stage(talk_t *t, talkview_stage_t s)
{
    if (t->v.stage == s) return;
    t->v.stage = (uint8_t)s;
    changed(t);
}

/* The recording is gone for good. */
static void wipe(talk_t *t)
{
    if (t->rec) {
        memset(t->rec, 0, t->rec_len);
        if (t->io.release) t->io.release(t->io.ctx, t->rec);
    }
    t->rec = NULL;
    t->rec_len = 0;
}

static void drop_sound(talk_t *t)
{
    if (t->v.sound_ready && t->io.unready) t->io.unready(t->io.ctx);
    if (t->sound && t->sound_got) memset(t->sound, 0, t->sound_got);
    t->sound_want = t->sound_got = 0;
    t->v.sound_wanted = t->v.sound_ready = false;
    t->v.sound_len = 0;
}

static void clear_answer(talk_t *t)
{
    drop_sound(t);
    memset(t->v.caption, 0, sizeof t->v.caption);
    t->v.caption_shown = t->v.more = t->v.needs_ok = false;
    t->v.made = TALK_MADE_NOTHING;
}

/* Says a message with the turn's name. A send that fails is a lost connection: link.c reconnects. */
static bool say(talk_t *t, const char *kind)
{
    char m[64 + LINK_TURN_ROOM];
    const int n = snprintf(m, sizeof m, "{\"t\":\"%s\",\"turn\":\"%s\"}", kind, t->turn);
    return t->online && t->io.send_text(t->io.ctx, m, (size_t)n);
}

static void fail(talk_t *t, talk_reason_t reason)
{
    wipe(t);
    clear_answer(t);
    t->phase = FAILED;
    t->v.reason = (uint8_t)reason;
    t->v.stage = TALKV_FAILED;
    changed(t);
}

static void say_turn(talk_t *t)
{
    char m[320];
    const int n = snprintf(m, sizeof m,
                           "{\"t\":\"turn\",\"turn\":\"%s\",\"seat\":\"%s\",\"bytes\":%u,\"sha256\":\"%s\",\"seconds\":%u}",
                           t->turn, t->seat, (unsigned)t->rec_len, t->sha256, (unsigned)t->seconds);
    t->phase = ASKED;
    t->heard_at = t->now;
    t->sent = 0;
    if (n > 0 && (size_t)n < sizeof m) t->io.send_text(t->io.ctx, m, (size_t)n);
}

void talk_init(talk_t *t, const talk_io_t *io, uint8_t *sound, size_t cap)
{
    memset(t, 0, sizeof *t);
    t->io = *io;
    t->sound = sound;
    t->sound_cap = (uint32_t)cap;
}

void talk_forget(talk_t *t)
{
    wipe(t);
    clear_answer(t);
    t->phase = IDLE;
    t->v.reason = TALK_NO_REASON;
    stage(t, TALKV_NONE);
}

void talk_stop(talk_t *t)
{
    if (t->phase != IDLE && t->phase != FAILED) {
        if (t->phase != WAITING) say(t, "turn_stop");     /* one not said yet is nothing to the gateway */
        note(t, "turn stopped");
    }
    talk_forget(t);
}

void talk_done(talk_t *t)
{
    if (t->phase == FAILED) {
        talk_forget(t);
        return;
    }
    if (t->phase != ANSWERED && t->phase != SOUNDING && t->phase != HERE) return;
    say(t, "turn_done");
    talk_forget(t);
}

/* The turn is named and said. Only on a connection: the radio is on, so the name is truly random. */
static void start(talk_t *t)
{
    if (!link_digest_bytes(t->rec, t->rec_len, t->sha256) || !link_turn_make(t->turn, t->io.rng, t->io.rng_ctx)) {
        fail(t, TALK_FAILED_THERE);
        return;
    }
    stage(t, TALKV_SENDING);
    note(t, "turn started");
    say_turn(t);
}

void talk_begin(talk_t *t, const char *seat, uint8_t *rec, size_t len, unsigned seconds, bool online,
                uint32_t conn, int64_t now_ms)
{
    talk_stop(t);
    t->now = now_ms;
    t->online = online;
    t->conn = conn;
    t->rec = rec;
    t->rec_len = (uint32_t)len;
    t->seconds = seconds ? seconds : 1;
    t->resent = false;
    t->gone_at = 0;
    t->turn[0] = 0;
    changed(t);
    if (!seat || !seat[0] || strlen(seat) >= TALK_SEAT_ROOM) {
        fail(t, TALK_NOT_LINKED);
        return;
    }
    snprintf(t->seat, sizeof t->seat, "%s", seat);
    if (!rec || !len) {
        fail(t, TALK_FAILED_THERE);
        return;
    }
    if (online) {
        start(t);
        return;
    }
    t->phase = WAITING;
    t->heard_at = now_ms;
    stage(t, TALKV_CONNECTING);
    note(t, "turn waiting for a connection");
}

bool talk_pump(talk_t *t)
{
    if (t->phase != SENDING || !t->online) return false;
    if (t->sent < t->rec_len) {
        const uint32_t left = t->rec_len - t->sent, n = left < TALK_CHUNK ? left : TALK_CHUNK;
        if (!t->io.send_binary(t->io.ctx, t->rec + t->sent, n)) return false;
        t->sent += n;
        t->heard_at = t->now;
        return true;
    }
    if (!say(t, "turn_end")) return false;
    t->phase = SENT;
    t->ended_at = t->v.since = t->heard_at = t->now;
    changed(t);
    return false;
}

/* Back on a connection with the turn still open. */
static void resume(talk_t *t)
{
    switch (t->phase) {
    case ASKED:
    case SENDING:
        say_turn(t);        /* the same name: turn_go says how much is already there */
        break;
    case SENT:
    case ANSWERED:
    case SOUNDING:
        drop_sound(t);      /* it comes again whole */
        t->v.sound_wanted = t->phase != SENT && t->sound;
        changed(t);
        if (t->phase == SOUNDING) t->phase = ANSWERED;
        t->heard_at = t->now;
        say(t, "turn_ask");
        break;
    default:
        break;
    }
}

void talk_tick(talk_t *t, int64_t now_ms, bool online, uint32_t conn)
{
    t->now = now_ms;
    const bool again = online && (!t->online || conn != t->conn);
    t->online = online;
    t->conn = conn;
    if (t->phase == WAITING) {
        if (online) {
            t->gone_at = 0;
            start(t);
        } else if (now_ms - t->heard_at >= TALK_CONNECT_MS) {
            note(t, "turn dropped: no connection");
            fail(t, TALK_OFFLINE);
        }
        return;
    }
    const bool open = t->phase >= ASKED && t->phase <= SOUNDING;
    if (!online) {
        if (!t->gone_at) t->gone_at = now_ms;
        if (open && now_ms - t->gone_at >= TALK_GONE_MS) {
            note(t, "turn dropped: no connection");
            if (t->phase == ANSWERED || t->phase == SOUNDING) {
                drop_sound(t);      /* the words are here: they stay */
                wipe(t);
                t->phase = HERE;
                changed(t);
            } else {
                fail(t, TALK_OFFLINE);
            }
        }
        return;
    }
    t->gone_at = 0;
    if (again && open) {
        resume(t);
        return;
    }
    switch (t->phase) {
    case ASKED:
        if (now_ms - t->heard_at >= TALK_GO_MS) {
            say(t, "turn_stop");      /* or the gateway may still hold it, and answer the next one "busy" */
            fail(t, TALK_FAILED_THERE);
        }
        break;
    case SENT:
        if (now_ms - t->ended_at >= TALK_MOST_MS) {
            say(t, "turn_stop");
            fail(t, TALK_TIMEOUT);
        } else if (now_ms - t->heard_at >= TALK_ASK_MS) {
            t->heard_at = now_ms;
            say(t, "turn_ask");
        }
        break;
    case ANSWERED:
    case SOUNDING:
        if (now_ms - t->heard_at >= (t->phase == ANSWERED ? TALK_SOUND_WAIT_MS : TALK_FRAME_MS)) {
            drop_sound(t);
            t->phase = HERE;
            changed(t);
            note(t, "no sound for the answer");
        }
        break;
    default:
        break;
    }
}

/*
 * A caption as our fonts can show it: ASCII, the Latin letters of U+00A1 to U+017F and the euro sign,
 * with the usual typographic marks written plainly and pictures (emoji and other symbols) left out.
 * False when it has other letters.
 */
static bool caption_plain(const char *in, char *out, size_t room)
{
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)in;
    bool space = true;      /* no space at the start, and never two */
    while (*p) {
        uint32_t c;
        int len;
        if (*p < 0x80) c = *p, len = 1;
        else if ((*p & 0xe0) == 0xc0) c = *p & 0x1f, len = 2;
        else if ((*p & 0xf0) == 0xe0) c = *p & 0x0f, len = 3;
        else if ((*p & 0xf8) == 0xf0) c = *p & 0x07, len = 4;
        else return false;
        for (int i = 1; i < len; i++) {
            if ((p[i] & 0xc0) != 0x80) return false;
            c = c << 6 | (p[i] & 0x3f);
        }
        p += len;
        const char *as = NULL;
        char one[4] = { 0, 0, 0, 0 };
        if (c >= 32 && c <= 126) one[0] = (char)c, as = one;
        else if (c == 0xad || (c >= 0x300 && c <= 0x36f)) as = "";      /* a soft hyphen; a loose accent */
        else if ((c >= 0xa1 && c <= 0x17f && c != 0xb7 && len == 2) || (c == 0x20ac && len == 3)) {
            /* only as they are properly written: a longer spelling of one would overfill `one` */
            memcpy(one, p - len, (size_t)len);      /* as it came: two bytes, or three for the euro */
            as = one;
        }
        else if (c == '\n' || c == '\t' || c == 0xa0 || (c >= 0x2000 && c <= 0x200b) || c == 0x202f) as = " ";
        else if (c == 0x2018 || c == 0x2019 || c == 0x2032) as = "'";
        else if (c == 0x201c || c == 0x201d || c == 0x2033) as = "\"";
        else if ((c >= 0x2010 && c <= 0x2015) || c == 0x2212) as = "-";
        else if (c == 0x2026) as = "...";
        else if (c == 0x2022 || c == 0xb7) as = "-";
        else if ((c >= 0x2190 && c <= 0x2bff) || (c >= 0x1f000 && c <= 0x1faff) || (c >= 0xfe00 && c <= 0xfe0f)
                 || c == 0x200c || c == 0x200d || (c >= 0xe0020 && c <= 0xe007f))
            as = "";
        else return false;
        for (; *as; as++) {
            if (*as == ' ' && space) continue;
            /* a letter of several bytes goes in whole or not at all */
            if ((as == one && (*as & 0xc0) == 0xc0 && n + strlen(as) >= room) || n + 1 >= room) break;
            out[n++] = *as;
            space = *as == ' ';
        }
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
    return true;
}

static void on_answer(talk_t *t, const cJSON *o)
{
    clear_answer(t);
    const cJSON *caption = cJSON_GetObjectItemCaseSensitive(o, "caption");
    const cJSON *made = cJSON_GetObjectItemCaseSensitive(o, "made");
    if (cJSON_IsString(caption) && caption->valuestring)
        t->v.caption_shown = caption_plain(caption->valuestring, t->v.caption, sizeof t->v.caption);
    if (!t->v.caption_shown) t->v.caption[0] = 0;
    t->v.more = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "more"));
    t->v.needs_ok = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "needsOk"));
    for (size_t i = 0; cJSON_IsString(made) && i < sizeof MADE / sizeof *MADE; i++)
        if (!strcmp(made->valuestring, MADE[i])) t->v.made = (uint8_t)(i + 1);
    wipe(t);
    t->phase = ANSWERED;
    t->v.sound_wanted = t->sound != NULL;
    t->heard_at = t->now;
    t->v.stage = TALKV_ANSWER;
    changed(t);
}

static void on_sound(talk_t *t, const cJSON *o)
{
    const cJSON *bytes = cJSON_GetObjectItemCaseSensitive(o, "bytes");
    const cJSON *sha = cJSON_GetObjectItemCaseSensitive(o, "sha256");
    const cJSON *format = cJSON_GetObjectItemCaseSensitive(o, "format");
    drop_sound(t);
    if (!t->sound || !cJSON_IsNumber(bytes) || !cJSON_IsString(sha) || !cJSON_IsString(format)
        || strcmp(format->valuestring, "mp3") || strlen(sha->valuestring) != 64 || bytes->valuedouble < 1
        || bytes->valuedouble > t->sound_cap) {
        t->phase = HERE;    /* one we cannot take: the words alone */
        changed(t);
        return;
    }
    t->sound_want = (uint32_t)bytes->valuedouble;
    memcpy(t->sound_sha, sha->valuestring, 65);
    t->v.sound_wanted = true;
    t->phase = SOUNDING;
    t->heard_at = t->now;
    changed(t);
}

static void on_sound_end(talk_t *t)
{
    char sha[LINK_DIGEST_ROOM];
    if (t->sound_got == t->sound_want && link_digest_bytes(t->sound, t->sound_got, sha) && !strcmp(sha, t->sound_sha)) {
        t->v.sound_ready = true;
        t->v.sound_len = t->sound_got;
        t->v.sound_wanted = false;
    } else {
        note(t, "the sound did not arrive whole");
        drop_sound(t);
    }
    t->phase = HERE;
    changed(t);
}

void talk_binary(talk_t *t, const uint8_t *data, size_t len)
{
    if (t->phase != SOUNDING) return;
    t->heard_at = t->now;
    if (len > t->sound_want - t->sound_got) {
        note(t, "the sound did not arrive whole");
        drop_sound(t);
        t->phase = HERE;
        changed(t);
        return;
    }
    memcpy(t->sound + t->sound_got, data, len);
    t->sound_got += (uint32_t)len;
}

void talk_message(talk_t *t, const char *kind, const cJSON *o)
{
    const cJSON *turn = cJSON_GetObjectItemCaseSensitive(o, "turn");
    if (t->phase == IDLE || t->phase == WAITING || t->phase == FAILED || !cJSON_IsString(turn)
        || strcmp(turn->valuestring, t->turn))
        return;

    if (!strcmp(kind, "turn_go")) {
        const cJSON *have = cJSON_GetObjectItemCaseSensitive(o, "have");
        if (t->phase != ASKED || !cJSON_IsNumber(have) || have->valuedouble < 0 || have->valuedouble > t->rec_len) return;
        t->sent = (uint32_t)have->valuedouble;
        t->phase = SENDING;
        t->heard_at = t->now;
    } else if (!strcmp(kind, "turn_no")) {
        const cJSON *reason = cJSON_GetObjectItemCaseSensitive(o, "reason");
        talk_reason_t why = TALK_FAILED_THERE;
        for (size_t i = 0; cJSON_IsString(reason) && i < sizeof REASONS / sizeof *REASONS; i++)
            if (!strcmp(reason->valuestring, REASONS[i])) why = (talk_reason_t)(TALK_TOO_LONG + i);
        if (why == TALK_UNKNOWN) {
            /* the gateway forgot it (it was restarted): the same turn again, once, while we still have it */
            if (t->phase == SENT && t->rec && !t->resent) {
                t->resent = true;
                say_turn(t);
                return;
            }
            if (t->phase == ANSWERED || t->phase == SOUNDING) {
                drop_sound(t);      /* asked after the answer: the words we have stand */
                t->phase = HERE;
                changed(t);
                return;
            }
        }
        if (t->phase >= ANSWERED) return;       /* the answer is already here */
        note(t, "turn refused");
        fail(t, why);
    } else if (!strcmp(kind, "turn_state")) {
        const cJSON *state = cJSON_GetObjectItemCaseSensitive(o, "state");
        if (t->phase != SENT || !cJSON_IsString(state)) return;
        t->heard_at = t->now;
        /* heard: the recording is not needed again */
        if (!strcmp(state->valuestring, "heard") || !strcmp(state->valuestring, "thinking")) {
            wipe(t);
            stage(t, TALKV_THINKING);
        } else if (!strcmp(state->valuestring, "working")) {
            wipe(t);
            stage(t, TALKV_WORKING);
        }
    } else if (!strcmp(kind, "answer")) {
        if (t->phase == SENT || t->phase == ANSWERED || t->phase == SOUNDING || t->phase == SENDING) on_answer(t, o);
    } else if (!strcmp(kind, "sound")) {
        if (t->phase == ANSWERED || t->phase == SOUNDING) on_sound(t, o);
    } else if (!strcmp(kind, "sound_end")) {
        if (t->phase == SOUNDING) on_sound_end(t);
    }
}

const talkview_t *talk_view(const talk_t *t) { return &t->v; }
