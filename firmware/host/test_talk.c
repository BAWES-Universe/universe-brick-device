/*
 * A spoken turn, on a PC: the device's code against a stand-in for the gateway that keeps its rules
 * (device-gateway/src/turns.ts). The same turn is run with the connection dropped, short and long, and
 * the gateway restarted, at every single step.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "link_crypto.h"
#include "talk.h"

static int checks, failed;
#define CHECK(x, ...) \
    do { \
        checks++; \
        if (!(x)) { \
            failed++; \
            if (failed < 30) { \
                printf("FAIL %s:%d ", __FILE__, __LINE__); \
                printf(__VA_ARGS__); \
                printf("\n"); \
            } \
        } \
    } while (0)

enum { REC_MOST = 20000, SOUND_MOST = 30000, BOX = 64 };
typedef enum { G_NONE, G_RECEIVING, G_SENT, G_ANSWERED } gstate_t;

typedef struct {
    bool binary;
    int len;
    char data[TALK_CHUNK + 1];
} frame_t;

typedef struct {
    frame_t f[BOX];
    int n;
} box_t;

/* what the gateway will answer with */
typedef struct {
    const char *caption;
    bool more, needs_ok;
    const char *made;       /* NULL: none */
    int sound;              /* bytes of sound; 0: none */
    const char *no;         /* refuse the turn with this reason, at turn or at turn_end */
    bool no_at_end;
    bool silent;            /* never says anything after turn_end */
    bool no_end;            /* the sound stops coming half way */
} plan_t;

typedef struct {
    gstate_t state;
    char turn[LINK_TURN_ROOM], sha[LINK_DIGEST_ROOM];
    int bytes, have, step, started, asked_counts;
    uint8_t heard[REC_MOST];
    int stops, dones;
    box_t out;              /* to the board */
    plan_t plan;
} gw_t;

typedef struct {
    talk_t t;
    gw_t g;
    box_t out;              /* to the gateway */
    bool online;
    uint32_t conn;
    int64_t now;
    int released, begun;
    uint8_t recs[2][REC_MOST], sound[SOUND_MOST], want_rec[REC_MOST];
    uint8_t *rec;                   /* the one last handed over */
    int rec_len, lens[2], which;
    uint32_t seed;
    bool fail_send;
} board_t;

static int rng(void *ctx, unsigned char *out, size_t n)
{
    uint32_t *s = ctx;
    for (size_t i = 0; i < n; i++) {
        *s = *s * 1664525u + 1013904223u;
        out[i] = (unsigned char)(*s >> 23);
    }
    return 0;
}

static bool put(box_t *b, bool binary, const void *data, int len)
{
    if (b->n >= BOX) return false;
    frame_t *f = &b->f[b->n++];
    f->binary = binary;
    f->len = len;
    memcpy(f->data, data, (size_t)len);
    f->data[len] = 0;
    return true;
}

static bool io_text(void *ctx, const char *text, size_t len)
{
    board_t *b = ctx;
    CHECK(b->online, "sent with no connection: %.40s", text);
    CHECK(len <= TALK_CHUNK && strlen(text) == len, "length %zu", len);
    if (b->fail_send) return false;
    return put(&b->out, false, text, (int)len);
}

static bool io_binary(void *ctx, const uint8_t *data, size_t len)
{
    board_t *b = ctx;
    CHECK(b->online, "sound sent with no connection");
    CHECK(len && len <= TALK_CHUNK, "frame of %zu", len);
    if (b->fail_send) return false;
    return put(&b->out, true, data, (int)len);
}

static void io_release(void *ctx, uint8_t *rec)
{
    board_t *b = ctx;
    const int k = rec == b->recs[0] ? 0 : rec == b->recs[1] ? 1 : -1;
    CHECK(k >= 0, "released what was not handed over");
    for (int i = 0; k >= 0 && i < b->lens[k]; i++)
        if (rec[i]) {
            CHECK(false, "released without wiping");
            break;
        }
    b->released++;
}

static uint8_t sound_byte(int i) { return (uint8_t)(i * 31 + 7); }

static void say(gw_t *g, const char *text) { CHECK(put(&g->out, false, text, (int)strlen(text)), "box full"); }

static void say_no(gw_t *g, const char *turn, const char *reason)
{
    char m[200];
    snprintf(m, sizeof m, "{\"t\":\"turn_no\",\"turn\":\"%s\",\"reason\":\"%s\"}", turn, reason);
    say(g, m);
}

static void gw_forget(gw_t *g)
{
    g->state = G_NONE;
    g->turn[0] = 0;
    g->have = 0;
}

static void gw_hear(gw_t *g, const frame_t *f)
{
    if (f->binary) {
        if (g->state != G_RECEIVING) return;      /* let fall */
        CHECK(g->have + f->len <= g->bytes, "more than was said: %d + %d > %d", g->have, f->len, g->bytes);
        if (g->have + f->len > g->bytes) return;
        memcpy(g->heard + g->have, f->data, (size_t)f->len);
        g->have += f->len;
        return;
    }
    cJSON *o = cJSON_Parse(f->data);
    CHECK(o, "not JSON: %.60s", f->data);
    const char *t = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, "t"));
    const char *turn = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, "turn"));
    CHECK(t && turn && strlen(turn) == 26 && !strncmp(turn, "dev:", 4), "turn name");
    int fields = 0;
    for (const cJSON *v = o ? o->child : NULL; v; v = v->next) fields++;
    const bool mine = turn && !strcmp(turn, g->turn);
    char m[300];
    if (t && !strcmp(t, "turn")) {
        const cJSON *bytes = cJSON_GetObjectItemCaseSensitive(o, "bytes");
        const cJSON *seconds = cJSON_GetObjectItemCaseSensitive(o, "seconds");
        const char *seat = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, "seat"));
        const char *sha = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, "sha256"));
        CHECK(fields == 6 && seat && !strcmp(seat, "seat-one") && sha && strlen(sha) == 64, "turn's fields");
        CHECK(cJSON_IsNumber(bytes) && cJSON_IsNumber(seconds) && seconds->valuedouble >= 1, "turn's numbers");
        if (g->plan.no && !g->plan.no_at_end) {
            say_no(g, turn, g->plan.no);
        } else if (mine && g->state != G_NONE) {
            CHECK(!strcmp(sha, g->sha) && bytes->valueint == g->bytes, "same turn, other sound");
            if (g->state == G_RECEIVING) g->have = g->have;
            snprintf(m, sizeof m, "{\"t\":\"turn_go\",\"turn\":\"%s\",\"have\":%d}", turn, g->have);
            say(g, m);
        } else {
            gw_forget(g);
            g->state = G_RECEIVING;
            snprintf(g->turn, sizeof g->turn, "%s", turn);
            snprintf(g->sha, sizeof g->sha, "%s", sha);
            g->bytes = bytes->valueint;
            g->started++;
            CHECK(g->bytes <= REC_MOST, "bytes");
            snprintf(m, sizeof m, "{\"t\":\"turn_go\",\"turn\":\"%s\",\"have\":0}", turn);
            say(g, m);
        }
    } else {
        CHECK(fields == 2, "fields of %s: %d", t, fields);
        if (!strcmp(t, "turn_end")) {
            if (!mine || g->state == G_NONE) {
                say_no(g, turn, "unknown");
            } else if (g->state == G_RECEIVING) {
                char sha[LINK_DIGEST_ROOM];
                link_digest_bytes(g->heard, (size_t)g->have, sha);
                if (g->have != g->bytes || strcmp(sha, g->sha)) {
                    say_no(g, turn, "failed");
                    gw_forget(g);
                } else if (g->plan.no) {
                    say_no(g, turn, g->plan.no);
                    gw_forget(g);
                } else {
                    g->state = G_SENT;
                    g->step = 0;
                }
            } else {
                g->step = 0;    /* sent again: the answer again */
            }
        } else if (!strcmp(t, "turn_ask")) {
            g->asked_counts++;
            if (!mine || g->state == G_NONE || g->state == G_RECEIVING) say_no(g, turn, "unknown");
            else {
                g->state = G_SENT;
                g->step = 0;
            }
        } else if (!strcmp(t, "turn_stop")) {
            if (mine) {
                g->stops++;
                gw_forget(g);
            }
        } else if (!strcmp(t, "turn_done")) {
            if (mine) {
                g->dones++;
                gw_forget(g);
            }
        } else {
            CHECK(false, "unknown message %s", t);
        }
    }
    cJSON_Delete(o);
}

/* the answer comes out a piece at a time */
static void gw_work(gw_t *g)
{
    if (g->state != G_SENT || g->plan.silent || g->out.n > 4) return;
    char m[1200];
    const int s = g->step++;
    if (s == 0 || s == 1 || s == 2) {
        static const char *const states[] = { "heard", "thinking", "working" };
        snprintf(m, sizeof m, "{\"t\":\"turn_state\",\"turn\":\"%s\",\"state\":\"%s\"}", g->turn, states[s]);
        say(g, m);
        return;
    }
    if (s == 3) {
        char made[40] = "";
        if (g->plan.made) snprintf(made, sizeof made, ",\"made\":\"%s\"", g->plan.made);
        snprintf(m, sizeof m, "{\"t\":\"answer\",\"turn\":\"%s\",\"caption\":\"%s\",\"more\":%s%s%s}", g->turn,
                 g->plan.caption, g->plan.more ? "true" : "false", made, g->plan.needs_ok ? ",\"needsOk\":true" : "");
        say(g, m);
        if (!g->plan.sound) g->state = G_ANSWERED;
        return;
    }
    static uint8_t sound[SOUND_MOST];
    for (int i = 0; i < g->plan.sound; i++) sound[i] = sound_byte(i);
    if (s == 4) {
        char sha[LINK_DIGEST_ROOM];
        link_digest_bytes(sound, (size_t)g->plan.sound, sha);
        snprintf(m, sizeof m, "{\"t\":\"sound\",\"turn\":\"%s\",\"bytes\":%d,\"sha256\":\"%s\",\"format\":\"mp3\"}",
                 g->turn, g->plan.sound, sha);
        say(g, m);
        return;
    }
    const int at = (s - 5) * TALK_CHUNK;
    if (at < g->plan.sound) {
        if (g->plan.no_end && at >= g->plan.sound / 2) return;
        const int n = g->plan.sound - at < TALK_CHUNK ? g->plan.sound - at : TALK_CHUNK;
        CHECK(put(&g->out, true, sound + at, n), "box full");
        return;
    }
    snprintf(m, sizeof m, "{\"t\":\"sound_end\",\"turn\":\"%s\"}", g->turn);
    say(g, m);
    g->state = G_ANSWERED;
}

static void board_new(board_t *b, plan_t plan)
{
    memset(b, 0, sizeof *b);
    b->g.plan = plan;
    b->seed = 7;
    b->online = true;
    b->conn = 1;
    const talk_io_t io = { .ctx = b, .send_text = io_text, .send_binary = io_binary, .release = io_release,
                           .rng = rng, .rng_ctx = &b->seed };
    talk_init(&b->t, &io, b->sound, sizeof b->sound);
    talk_tick(&b->t, 0, true, 1);
}

static void begin(board_t *b, int len)
{
    /* each recording has its own memory, as on the board */
    b->which ^= 1;
    b->rec = b->recs[b->which];
    b->rec_len = b->lens[b->which] = len;
    for (int i = 0; i < len; i++) b->rec[i] = b->want_rec[i] = (uint8_t)(i * 13 + 1 + i / 251);
    b->begun++;
    talk_begin(&b->t, "seat-one", b->rec, (size_t)len, 3, b->online, b->conn, b->now);
}

static void deliver(box_t *from, board_t *b, bool to_board)
{
    if (!from->n) return;
    static frame_t f;
    f = from->f[0];
    memmove(from->f, from->f + 1, sizeof from->f[0] * (size_t)(--from->n));
    if (!to_board) {
        gw_hear(&b->g, &f);
    } else if (f.binary) {
        talk_binary(&b->t, (const uint8_t *)f.data, (size_t)f.len);
    } else {
        cJSON *o = cJSON_Parse(f.data);
        talk_message(&b->t, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, "t")), o);
        cJSON_Delete(o);
    }
}

/* one step of everything, ms later */
static void step(board_t *b, int ms)
{
    b->now += ms;
    talk_tick(&b->t, b->now, b->online, b->conn);
    if (b->online) talk_pump(&b->t);
    deliver(&b->out, b, false);
    if (b->online) {
        gw_work(&b->g);
        deliver(&b->g.out, b, true);
    }
}

static void drop(board_t *b)
{
    b->online = false;
    b->out.n = b->g.out.n = 0;
    if (b->g.state == G_SENT) b->g.step = 0;     /* it looks again when asked */
}

static void rejoin(board_t *b)
{
    b->online = true;
    b->conn++;
}

static const plan_t PLAIN = { .caption = "Sure, a quiz about space. First question: which planet is red?",
                              .sound = 9000 };

static bool settled(const board_t *b)
{
    const talkview_t *v = talk_view(&b->t);
    return v->stage == TALKV_FAILED || v->stage == TALKV_NONE
           || (v->stage == TALKV_ANSWER && !v->sound_wanted);
}

static void run(board_t *b, int steps, int ms)
{
    for (int i = 0; i < steps && !(settled(b) && !b->out.n && !b->g.out.n); i++) step(b, ms);
}

static void check_sound(const board_t *b, int want)
{
    const talkview_t *v = talk_view(&b->t);
    CHECK(v->sound_ready && v->sound_len == (uint32_t)want, "sound %d, %u", v->sound_ready, (unsigned)v->sound_len);
    for (int i = 0; i < want; i++)
        if (b->sound[i] != sound_byte(i)) {
            CHECK(false, "sound differs at %d", i);
            break;
        }
}

int main(void)
{
    static board_t b;
    /* the plain turn: every byte arrives, the answer and its sound come back, one turn counted */
    static const int lengths[] = { 1, 4095, 4096, 4097, 12000, REC_MOST };
    for (unsigned k = 0; k < sizeof lengths / sizeof *lengths; k++) {
        const int n = lengths[k];
        board_new(&b, PLAIN);
        begin(&b, n);
        CHECK(talk_view(&b.t)->stage == TALKV_SENDING, "sending");
        bool thinking = false, working = false;
        for (int i = 0; i < 100 && !(settled(&b) && !b.out.n && !b.g.out.n); i++) {
            step(&b, 100);
            thinking |= talk_view(&b.t)->stage == TALKV_THINKING;
            working |= talk_view(&b.t)->stage == TALKV_WORKING;
        }
        CHECK(thinking && working, "states shown");
        CHECK(!memcmp(b.g.heard, b.want_rec, (size_t)n), "the gateway has other sound");
        CHECK(b.g.started == 1 && b.released == 1, "%d started, %d released", b.g.started, b.released);
        CHECK(talk_view(&b.t)->stage == TALKV_ANSWER, "answer, stage %d", talk_view(&b.t)->stage);
        CHECK(!strcmp(talk_view(&b.t)->caption, PLAIN.caption) && talk_view(&b.t)->caption_shown, "caption");
        check_sound(&b, PLAIN.sound);
        talk_done(&b.t);
        step(&b, 100);
        CHECK(b.g.dones == 1 && talk_view(&b.t)->stage == TALKV_NONE, "done told");
        for (int i = 0; i < SOUND_MOST; i++)
            if (b.sound[i]) {
                CHECK(false, "answer's sound not wiped");
                break;
            }
    }

    /* the connection dropped at every step, briefly and for long; and the gateway restarted with it */
    for (int kind = 0; kind < 3; kind++)
        for (int at = 0; at < 60; at++) {
            board_new(&b, PLAIN);
            begin(&b, 14000);
            for (int i = 0; i < at; i++) step(&b, 100);
            if (settled(&b) && !b.out.n && !b.g.out.n) break;
            drop(&b);
            if (kind == 2) gw_forget(&b.g);
            const int away = kind == 1 ? TALK_GONE_MS + 1000 : 3000;
            for (int i = 0; i < away / 1000; i++) step(&b, 1000);
            const talkview_t *v = talk_view(&b.t);
            if (kind == 1) {
                CHECK(b.released == 1, "kind %d at %d: recording kept after a minute away", kind, at);
                CHECK(v->stage == TALKV_FAILED || v->stage == TALKV_ANSWER, "kind %d at %d: stage %d", kind, at,
                      v->stage);
            }
            rejoin(&b);
            run(&b, 400, 100);
            v = talk_view(&b.t);
            CHECK(settled(&b), "kind %d at %d: not settled, stage %d", kind, at, v->stage);
            CHECK(b.released == 1, "kind %d at %d: released %d times", kind, at, b.released);
            if (kind == 0) {
                CHECK(v->stage == TALKV_ANSWER, "a short drop at %d lost the turn: stage %d, reason %d", at, v->stage,
                      v->reason);
                if (v->stage == TALKV_ANSWER) {
                    check_sound(&b, PLAIN.sound);
                }
                CHECK(b.g.started == 1, "drop at %d: %d turns", at, b.g.started);
                CHECK(!memcmp(b.g.heard, b.want_rec, 14000), "drop at %d: other sound", at);
            }
            if (kind == 2) {
                /* a restarted gateway: the whole turn again if the recording is still here */
                CHECK(v->stage == TALKV_ANSWER || v->stage == TALKV_FAILED, "restart at %d: stage %d", at, v->stage);
                CHECK(b.g.started <= 2, "restart at %d: %d turns", at, b.g.started);
            }
        }

    /* a send that fails part way, then a new connection */
    for (int at = 0; at < 8; at++) {
        board_new(&b, PLAIN);
        begin(&b, 14000);
        for (int i = 0; i < at; i++) step(&b, 100);
        b.fail_send = true;
        step(&b, 100);
        b.fail_send = false;
        drop(&b);
        step(&b, 1000);
        rejoin(&b);
        run(&b, 300, 100);
        CHECK(talk_view(&b.t)->stage == TALKV_ANSWER && b.released == 1, "send failed at %d: stage %d", at,
              talk_view(&b.t)->stage);
    }

    /* every reason the gateway gives, at both points */
    static const char *const reasons[] = { "too-long", "limit", "busy", "no-hearing", "no-brick", "failed", "what" };
    for (unsigned k = 0; k < sizeof reasons / sizeof *reasons; k++)
        for (int end = 0; end < 2; end++) {
            plan_t p = PLAIN;
            p.no = reasons[k];
            p.no_at_end = end;
            board_new(&b, p);
            begin(&b, 9000);
            run(&b, 100, 100);
            const talkview_t *v = talk_view(&b.t);
            const talk_reason_t want = k < 5 ? (talk_reason_t)(TALK_TOO_LONG + k) : TALK_FAILED_THERE;
            CHECK(v->stage == TALKV_FAILED && v->reason == want && b.released == 1, "%s: stage %d reason %d",
                  reasons[k], v->stage, v->reason);
        }

    /* stopped at every step: nothing more, the recording gone */
    for (int at = 0; at < 30; at++) {
        board_new(&b, PLAIN);
        begin(&b, 14000);
        for (int i = 0; i < at; i++) step(&b, 100);
        talk_stop(&b.t);
        CHECK(talk_view(&b.t)->stage == TALKV_NONE && b.released == 1, "stop at %d", at);
        for (int i = 0; i < 40; i++) step(&b, 100);
        CHECK(talk_view(&b.t)->stage == TALKV_NONE && b.g.state == G_NONE, "stop at %d: still going", at);
    }

    /* a new hold in the middle: the old turn is stopped, the new one answered */
    for (int at = 1; at < 20; at += 3) {
        board_new(&b, PLAIN);
        begin(&b, 14000);
        for (int i = 0; i < at; i++) step(&b, 100);
        begin(&b, 5000);
        CHECK(b.released == 1, "new hold at %d: the old one kept, %d", at, b.released);
        run(&b, 100, 100);
        CHECK(talk_view(&b.t)->stage == TALKV_ANSWER && b.released == 2, "new hold at %d", at);
    }

    /* silence after turn_end: asked every 45 s, given up after ten minutes */
    plan_t p = PLAIN;
    p.silent = true;
    board_new(&b, p);
    begin(&b, 4000);
    for (int i = 0; i < 620; i++) step(&b, 1000);
    CHECK(talk_view(&b.t)->stage == TALKV_FAILED && talk_view(&b.t)->reason == TALK_TIMEOUT, "silent: %d",
          talk_view(&b.t)->stage);
    CHECK(b.g.asked_counts >= 12 && b.g.asked_counts <= 14, "asked %d times", b.g.asked_counts);
    CHECK(b.g.stops == 1 && b.released == 1, "stopped there");

    /* an answer with no sound, and a sound that stops half way */
    p = PLAIN;
    p.sound = 0;
    board_new(&b, p);
    begin(&b, 4000);
    run(&b, 100, 100);
    CHECK(talk_view(&b.t)->stage == TALKV_ANSWER && talk_view(&b.t)->sound_wanted, "waits for a sound");
    for (int i = 0; i < 40; i++) step(&b, 1000);
    CHECK(!talk_view(&b.t)->sound_wanted && !talk_view(&b.t)->sound_ready, "gives up the sound");
    p = PLAIN;
    p.sound = 20000;
    p.no_end = true;
    board_new(&b, p);
    begin(&b, 4000);
    for (int i = 0; i < 60; i++) step(&b, 1000);
    CHECK(talk_view(&b.t)->stage == TALKV_ANSWER && !talk_view(&b.t)->sound_wanted && !talk_view(&b.t)->sound_ready,
          "half a sound");

    /* a sound too big for the room: the words alone */
    p = PLAIN;
    p.sound = SOUND_MOST;
    board_new(&b, p);
    b.t.sound_cap = 100;
    begin(&b, 4000);
    run(&b, 100, 100);
    CHECK(talk_view(&b.t)->stage == TALKV_ANSWER && !talk_view(&b.t)->sound_ready, "too big");

    /* more, made and needsOk */
    static const char *const made[] = { "page", "picture", "file", "brick" };
    for (int k = 0; k < 4; k++) {
        p = PLAIN;
        p.made = made[k];
        p.more = true;
        p.needs_ok = true;
        board_new(&b, p);
        begin(&b, 4000);
        run(&b, 100, 100);
        CHECK(talk_view(&b.t)->made == TALK_MADE_PAGE + k && talk_view(&b.t)->more && talk_view(&b.t)->needs_ok,
              "made %s", made[k]);
    }

    /* captions: typographic marks made plain, pictures left out, other letters not shown */
    static const struct { const char *in, *out; } captions[] = {
        { "It\\u2019s \\u201chere\\u201d \\u2014 done\\u2026", "It's \"here\" - done..." },
        { "Great \\ud83c\\udf89\\ud83d\\ude80 ready", "Great ready" },
        { "  two\\n lines  ", "two lines" },
        { "20\\u00b0 today", "20\xc2\xb0 today" },
        { "\\u0645\\u0631\\u062d\\u0628\\u0627", NULL },
        { "Caf\\u00e9 \\u0141\\u00f3d\\u017a, 5\\u20ac", "Caf\xc3\xa9 \xc5\x81\xc3\xb3""d\xc5\xba, 5\xe2\x82\xac" },
        { "Cafe\\u0301 so\\u00adft", "Cafe soft" },
        { "Ho\\u1ec7 \\u00e9", NULL },
        { "", "" },
        /* a letter spelled longer than it should be is no letter at all */
        { "a\xf0\x80\x82\xa1" "b", NULL },
        { "\xf0\x82\x82\xac", NULL },
    };
    for (unsigned k = 0; k < sizeof captions / sizeof *captions; k++) {
        p = PLAIN;
        p.caption = captions[k].in;
        p.sound = 0;
        board_new(&b, p);
        begin(&b, 4000);
        run(&b, 100, 100);
        const talkview_t *v = talk_view(&b.t);
        if (captions[k].out)
            CHECK(v->caption_shown && !strcmp(v->caption, captions[k].out), "caption %u: '%s'", k, v->caption);
        else
            CHECK(!v->caption_shown && !v->caption[0], "caption %u shown: '%s'", k, v->caption);
    }

    /* said with no connection (waking, or a short drop): kept, and said when there is one */
    static const int later[] = { 1, 10, 29 };
    for (unsigned k = 0; k < 3; k++) {
        board_new(&b, PLAIN);
        drop(&b);
        talk_tick(&b.t, 10, false, 1);
        begin(&b, 9000);
        for (int i = 0; i < later[k]; i++) step(&b, 1000);
        CHECK(talk_view(&b.t)->stage == TALKV_CONNECTING && !b.released && !b.out.n, "%d s: stage %d", later[k],
              talk_view(&b.t)->stage);
        rejoin(&b);
        run(&b, 100, 100);
        CHECK(talk_view(&b.t)->stage == TALKV_ANSWER && b.released == 1 && b.g.have == 9000
                  && !memcmp(b.g.heard, b.want_rec, 9000),
              "online after %d s: stage %d", later[k], talk_view(&b.t)->stage);
        check_sound(&b, 9000);
    }
    board_new(&b, PLAIN);
    drop(&b);
    begin(&b, 4000);
    for (int i = 0; i < 299; i++) step(&b, 100);
    CHECK(talk_view(&b.t)->stage == TALKV_CONNECTING && !b.released, "still waiting at 29.9 s");
    step(&b, 100);
    CHECK(talk_view(&b.t)->stage == TALKV_FAILED && talk_view(&b.t)->reason == TALK_OFFLINE && b.released == 1,
          "never online");
    rejoin(&b);
    for (int i = 0; i < 40; i++) step(&b, 100);
    CHECK(b.g.state == G_NONE && !b.out.n, "a turn given up is never said");

    /* waiting, then stopped: nothing is said, not even the stop */
    board_new(&b, PLAIN);
    drop(&b);
    begin(&b, 4000);
    step(&b, 100);
    talk_stop(&b.t);
    CHECK(talk_view(&b.t)->stage == TALKV_NONE && b.released == 1 && !b.out.n, "stopped while waiting");

    /* a go-ahead that never comes: given up, and the gateway told to drop it */
    board_new(&b, PLAIN);
    begin(&b, 4000);
    b.out.n = 0;                                /* the turn is lost on the way */
    talk_tick(&b.t, b.now + TALK_GO_MS, true, 1);
    CHECK(talk_view(&b.t)->stage == TALKV_FAILED && b.released == 1 && b.out.n == 1
              && strstr(b.out.f[0].data, "\"turn_stop\""),
          "no go-ahead: %d messages", b.out.n);

    /* unlinked at the start */
    board_new(&b, PLAIN);
    b.rec = b.recs[0];
    b.rec_len = b.lens[0] = 100;
    talk_begin(&b.t, "", b.rec, 100, 1, true, 1, 0);
    CHECK(talk_view(&b.t)->reason == TALK_NOT_LINKED && b.released == 1 && !b.out.n, "not linked");

    /* messages of another turn, and junk, change nothing */
    board_new(&b, PLAIN);
    begin(&b, 4000);
    static const char *const junk[] = {
        "{\"t\":\"turn_go\",\"turn\":\"dev:AAAAAAAAAAAAAAAAAAAAAA\",\"have\":0}",
        "{\"t\":\"answer\",\"turn\":\"dev:AAAAAAAAAAAAAAAAAAAAAA\",\"caption\":\"no\"}",
        "{\"t\":\"turn_no\",\"reason\":\"busy\"}",
        "{\"t\":\"sound_end\"}",
    };
    for (unsigned k = 0; k < sizeof junk / sizeof *junk; k++) {
        cJSON *o = cJSON_Parse(junk[k]);
        talk_message(&b.t, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, "t")), o);
        cJSON_Delete(o);
    }
    talk_binary(&b.t, b.g.heard, 100);
    CHECK(talk_view(&b.t)->stage == TALKV_SENDING && !b.released, "junk");
    cJSON *o = cJSON_Parse("{\"t\":\"turn_go\",\"have\":999999}");
    cJSON_AddStringToObject(o, "turn", b.t.turn);
    talk_message(&b.t, "turn_go", o);
    cJSON_Delete(o);
    run(&b, 100, 100);
    CHECK(talk_view(&b.t)->stage == TALKV_ANSWER, "a have past the end is ignored");

    printf("talk: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
