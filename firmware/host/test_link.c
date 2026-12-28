/*
 * Linking, on a PC: the device's code against a small stand-in for the gateway and Orbit that checks
 * every signature and keeps the secret digests as Orbit does. The same run is repeated with the power
 * cut, the connection dropped and a "busy" answer at every single step.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "mbedtls/base64.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"

#include "link.h"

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

/* ---------------------------------------------------------------- the board */

typedef struct {
    link_t l;
    link_secrets_t nv_s;
    link_bricks_t nv_b;
    bool has_s, has_b;
    char nv_front[LINK_ID_ROOM];
    int front_keeps, brick_keeps;
    bool open, opening;
    char out[4][LINK_SENT_ROOM];    /* said, not yet heard */
    int n_out;
    int opens, closes, wipes, keeps;
    bool fail_keep, fail_wipe;
    int64_t now;
    uint32_t seed;
    char notes[64][40];
    int n_notes;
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

static bool io_open(void *ctx)
{
    board_t *b = ctx;
    b->opening = true;
    b->open = false;
    b->n_out = 0;
    b->opens++;
    return true;
}

static void io_close(void *ctx)
{
    board_t *b = ctx;
    b->open = b->opening = false;
    b->closes++;
}

static bool io_send(void *ctx, const char *text, size_t len)
{
    board_t *b = ctx;
    CHECK(b->open, "sent with no connection: %.40s", text);
    CHECK(len < LINK_SENT_ROOM && strlen(text) == len, "length");
    if (b->n_out >= 4) return false;
    memcpy(b->out[b->n_out], text, len + 1);
    b->n_out++;
    return true;
}

static bool io_keep_secrets(void *ctx, const link_secrets_t *s)
{
    board_t *b = ctx;
    if (b->fail_keep) return false;
    b->nv_s = *s;
    b->has_s = true;
    b->keeps++;
    return true;
}

static bool io_keep_bricks(void *ctx, const link_bricks_t *k)
{
    board_t *b = ctx;
    if (b->fail_keep) return false;
    b->nv_b = *k;
    b->has_b = true;
    b->brick_keeps++;
    return true;
}

static bool io_keep_front(void *ctx, const char seat[LINK_ID_ROOM])
{
    board_t *b = ctx;
    if (b->fail_keep) return false;
    memcpy(b->nv_front, seat, LINK_ID_ROOM);
    b->front_keeps++;
    return true;
}

static bool io_wipe(void *ctx)
{
    board_t *b = ctx;
    if (b->fail_wipe) return false;
    memset(b->nv_front, 0, sizeof b->nv_front);
    memset(&b->nv_s, 0, sizeof b->nv_s);
    memset(&b->nv_b, 0, sizeof b->nv_b);
    b->has_s = b->has_b = false;
    b->wipes++;
    return true;
}

static void io_note(void *ctx, const char *words)
{
    board_t *b = ctx;
    if (b->n_notes < 64) snprintf(b->notes[b->n_notes++], 40, "%s", words);
}

/* switched on, with whatever was last kept */
static void boot(board_t *b)
{
    const link_io_t io = { .ctx = b, .open = io_open, .close = io_close, .send = io_send,
                           .keep_secrets = io_keep_secrets, .keep_bricks = io_keep_bricks, .keep_front = io_keep_front, .wipe = io_wipe,
                           .note = io_note, .rng = rng, .rng_ctx = &b->seed };
    b->open = b->opening = false;
    b->n_out = 0;
    b->now = 0;
    link_init(&b->l, &io, "Brick with a round screen", "0.6.0", b->has_s ? &b->nv_s : NULL,
              b->has_b ? &b->nv_b : NULL, b->nv_front[0] ? b->nv_front : NULL);
}

static void board_new(board_t *b, uint32_t seed)
{
    memset(b, 0, sizeof *b);
    b->seed = seed;
    boot(b);
}

static void tick(board_t *b, int ms, bool can)
{
    b->now += ms;
    link_tick(&b->l, b->now, can, true);
}

static void hear(board_t *b, const char *text)
{
    link_message(&b->l, text, strlen(text));
}

/* ---------------------------------------------------------------- the gateway and Orbit */

typedef struct {
    /* Orbit, which outlives connections */
    bool linked;
    char current[LINK_DIGEST_ROOM], previous[LINK_DIGEST_ROOM];
    char public_key[LINK_PUBLIC_ROOM];
    int copied, signins, links;
    enum { P_NONE, P_CODE, P_CONFIRM, P_LINKED, P_ENDED } pairing;
    char device_code[40];
    int made;               /* pairings made */
    int n_bricks;
    char names[40][48];
    char looks[40][24];
    /* one connection */
    bool greeted, watching, shown, in;
    char challenge[40];
    int challenges;
    char box[6][5000];      /* to the device */
    int n_box;
} gw_t;

static void gw_drop(gw_t *g)
{
    g->greeted = g->watching = g->shown = g->in = false;
    g->challenge[0] = 0;
    g->n_box = 0;
}

static void gw_say(gw_t *g, const char *text)
{
    if (g->n_box < 6) snprintf(g->box[g->n_box++], sizeof g->box[0], "%s", text);
}

static void gw_challenge(gw_t *g)
{
    char m[96];
    snprintf(g->challenge, sizeof g->challenge, "challenge-%d", ++g->challenges);
    snprintf(m, sizeof m, "{\"t\":\"challenge\",\"challenge\":\"%s\"}", g->challenge);
    g->greeted = true;
    gw_say(g, m);
}

static void gw_list(const gw_t *g, char *m, size_t room, bool seats)
{
    size_t n = strlen(m);
    for (int i = 0; i < g->n_bricks; i++) {
        char id[72] = "";
        if (seats) snprintf(id, sizeof id, "\"seat\":\"seat-%s\",", g->names[i][0] ? g->names[i] : "x");
        for (char *p = id; *p; p++)
            if (*p == ' ') *p = '-';
        n += (size_t)snprintf(m + n, room - n, "%s{%s\"name\":\"%s\",\"look\":\"%s\"}", i ? "," : "", id, g->names[i],
                              g->looks[i]);
    }
    snprintf(m + n, room - n, "]}");
}

static void gw_linked(gw_t *g, const char *t)
{
    char m[5000];
    snprintf(m, sizeof m, "{\"t\":\"%s\",\"name\":\"Pocket Brick\",\"seats\":[", t);
    gw_list(g, m, sizeof m, true);
    gw_say(g, m);
}

static void gw_confirm(gw_t *g)
{
    char m[5000];
    snprintf(m, sizeof m, "{\"t\":\"confirm\",\"owner\":\"Amal\",\"approval\":\"approval-%d\",\"bricks\":[", g->made);
    gw_list(g, m, sizeof m, false);
    gw_say(g, m);
    g->shown = true;
}

static const char *str(const cJSON *o, const char *name)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, name);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static int unbase64url(const char *in, unsigned char *out, size_t room)
{
    char b[256];
    size_t n = strlen(in), len = 0;
    if (n >= sizeof b - 4) return -1;
    for (size_t i = 0; i < n; i++) b[i] = in[i] == '-' ? '+' : in[i] == '_' ? '/' : in[i];
    while (n % 4) b[n++] = '=';
    b[n] = 0;
    if (mbedtls_base64_decode(out, room, &len, (const unsigned char *)b, n)) return -1;
    return (int)len;
}

static bool verified(const char *public_key, const char *text, const char *signature)
{
    unsigned char der[200], sig[120], hash[32];
    const int dn = unbase64url(public_key, der, sizeof der);
    const int sn = signature ? unbase64url(signature, sig, sizeof sig) : -1;
    if (dn <= 0 || sn <= 0) return false;
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    mbedtls_sha256((const unsigned char *)text, strlen(text), hash, 0);
    const bool ok = !mbedtls_pk_parse_public_key(&pk, der, (size_t)dn)
                    && !mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, sizeof hash, sig, (size_t)sn);
    mbedtls_pk_free(&pk);
    return ok;
}

/* the field names must be exactly these: the gateway closes on anything else */
static void only(const cJSON *o, const char *names)
{
    int n = 0;
    const cJSON *v;
    cJSON_ArrayForEach(v, o)
    {
        char k[40];
        snprintf(k, sizeof k, " %s ", v->string);
        CHECK(strstr(names, k), "field %s", v->string);
        if (strcmp(v->string, "v")) CHECK(cJSON_IsString(v) && strlen(v->valuestring) <= 200, "value of %s", v->string);
        n++;
    }
    int want = 0;
    for (const char *p = names; p[1]; p++)
        if (*p == ' ') want++;
    CHECK(n == want, "%d fields, not %d:%s", n, want, names);
}

/* the gateway hears one thing */
static void gw_hear(gw_t *g, const char *text)
{
    cJSON *o = cJSON_Parse(text);
    CHECK(o, "not JSON");
    const char *t = str(o, "t");
    CHECK(t, "no type");
    char s[600], m[200];
    if (!strcmp(t, "hello")) {
        only(o, " t v publicKey ");
        CHECK(!g->greeted && !g->watching && !g->in, "hello twice");
        snprintf(g->public_key, sizeof g->public_key, "%s", str(o, "publicKey"));
        gw_challenge(g);
    } else if (!strcmp(t, "start")) {
        only(o, " t algorithm model firmwareVersion challenge signature ");
        CHECK(!g->watching && !g->in, "start at the wrong time");
        snprintf(s, sizeof s, "universe-device:v1\nstart\n%s\n%s\n%s\n%s", str(o, "challenge"), g->public_key,
                 str(o, "model"), str(o, "firmwareVersion"));
        CHECK(verified(g->public_key, s, str(o, "signature")), "start signature");
        if (strcmp(str(o, "challenge"), g->challenge)) {
            gw_challenge(g);
        } else {
            g->challenge[0] = 0;
            g->pairing = P_CODE;
            g->made++;
            g->watching = true;
            g->shown = false;
            snprintf(g->device_code, sizeof g->device_code, "device-code-%d", g->made);
            snprintf(m, sizeof m, "{\"t\":\"pairing\",\"deviceCode\":\"%s\",\"code\":\"123456\",\"link\":"
                     "\"https://play.example.test/#device=abc\",\"expiresIn\":600}", g->device_code);
            gw_say(g, m);
        }
    } else if (!strcmp(t, "again")) {
        only(o, " t deviceCode ");
        CHECK(!g->watching && !g->in, "again at the wrong time");
        const bool this_one = !strcmp(str(o, "deviceCode"), g->device_code);
        const char *state = !this_one ? "ended" : g->pairing == P_CODE ? "show_code" : g->pairing == P_CONFIRM ? "confirm"
                            : g->pairing == P_LINKED ? "linked" : "ended";
        snprintf(m, sizeof m, "{\"t\":\"pairing_state\",\"state\":\"%s\"}", state);
        gw_say(g, m);
        if (!strcmp(state, "linked")) {
            gw_challenge(g);
        } else if (strcmp(state, "ended")) {
            g->watching = true;
            g->shown = false;
        }
    } else if (!strcmp(t, "answer")) {
        only(o, " t deviceCode answer approval nextDigest signature ");
        CHECK(!g->in, "answer while linked");
        const char *a = str(o, "answer"), *d = str(o, "nextDigest");
        snprintf(s, sizeof s, "universe-device:v1\nconfirm\n%s\n%s\n%s\n%s", str(o, "deviceCode"), a, str(o, "approval"), d);
        CHECK(verified(g->public_key, s, str(o, "signature")), "answer signature");
        CHECK(!strcmp(a, "link") ? strlen(d) == 64 : !*d, "digest with %s", a);
        snprintf(m, sizeof m, "approval-%d", g->made);
        const bool taken = g->pairing == P_CONFIRM && !strcmp(str(o, "deviceCode"), g->device_code)
                           && !strcmp(str(o, "approval"), m);
        if (taken && !strcmp(a, "link")) {
            g->linked = true;
            g->links++;
            g->pairing = P_LINKED;
            snprintf(g->current, sizeof g->current, "%s", d);
            g->previous[0] = 0;
            g->watching = false;
            g->in = true;
            gw_linked(g, "linked");
        } else if (taken) {
            g->pairing = P_ENDED;
            g->watching = false;
            gw_say(g, "{\"t\":\"ended\"}");
        } else if (g->pairing == P_LINKED) {
            g->watching = false;
            gw_say(g, "{\"t\":\"pairing_state\",\"state\":\"linked\"}");
            gw_challenge(g);
        } else {
            g->watching = false;
            gw_say(g, "{\"t\":\"ended\"}");
        }
    } else if (!strcmp(t, "signin")) {
        only(o, " t firmwareVersion challenge secret nextDigest signature ");
        CHECK(!g->watching, "signin while pairing");
        const char *secret = str(o, "secret"), *next = str(o, "nextDigest");
        char digest[LINK_DIGEST_ROOM];
        link_digest(secret, digest);
        snprintf(s, sizeof s, "universe-device:v1\nsignin\n%s\n%s\n%s\n%s\n%s", str(o, "challenge"), g->public_key,
                 str(o, "firmwareVersion"), digest, next);
        CHECK(verified(g->public_key, s, str(o, "signature")), "signin signature");
        CHECK(strcmp(digest, next), "next digest is the current one");
        if (strcmp(str(o, "challenge"), g->challenge)) {
            gw_challenge(g);
        } else if (!g->linked) {
            g->challenge[0] = 0;
            gw_say(g, "{\"t\":\"refused\"}");
        } else if (!strcmp(digest, g->current)) {
            g->challenge[0] = 0;
            memcpy(g->previous, g->current, sizeof g->previous);
            snprintf(g->current, sizeof g->current, "%s", next);
            g->in = true;
            g->signins++;
            gw_linked(g, "linked");
        } else if (!strcmp(digest, g->previous) && !strcmp(next, g->current)) {
            g->challenge[0] = 0;
            g->in = true;
            g->signins++;
            gw_linked(g, "linked");
        } else {
            g->challenge[0] = 0;
            g->linked = false;
            g->copied++;
            gw_say(g, "{\"t\":\"refused\"}");
        }
    } else {
        CHECK(0, "unknown type %s", t);
    }
    cJSON_Delete(o);
}

/* what the gateway notices by asking Orbit */
static void gw_poll(gw_t *g)
{
    if (!g->watching) return;
    if (g->pairing == P_CONFIRM && !g->shown) gw_confirm(g);
    else if (g->pairing == P_LINKED) {
        g->watching = false;
        gw_say(g, "{\"t\":\"pairing_state\",\"state\":\"linked\"}");
        gw_challenge(g);
    } else if (g->pairing == P_ENDED) {
        g->watching = false;
        gw_say(g, "{\"t\":\"ended\"}");
    }
}

static void gw_new(gw_t *g, int bricks)
{
    static const char *const COL[] = { "orange", "teal", "sky", "violet", "red", "amber" };
    memset(g, 0, sizeof *g);
    g->n_bricks = bricks;
    for (int i = 0; i < bricks; i++) {
        snprintf(g->names[i], sizeof g->names[i], "Brick %c", 'A' + i % 26);
        snprintf(g->looks[i], sizeof g->looks[i], "brick-%s", COL[i % 6]);
    }
}

/* ---------------------------------------------------------------- one whole story, with one thing going wrong */

enum { NOTHING, POWER_CUT, DROP, BUSY, KEEP_FAILS, N_TROUBLES };
static const char *const TROUBLE[] = { "nothing", "power cut", "drop", "busy", "not kept" };

/* one step: something connects, is heard or arrives. Returns false when nothing happened. */
static bool move(board_t *b, gw_t *g)
{
    if (b->opening) {
        b->opening = false;
        b->open = true;
        gw_drop(g);
        link_opened(&b->l);
        return true;
    }
    if (!b->open) {
        gw_drop(g);
        return false;
    }
    if (g->n_box) {
        char m[5000];
        memcpy(m, g->box[0], sizeof m);
        memmove(g->box[0], g->box[1], sizeof g->box[0] * (size_t)--g->n_box);
        hear(b, m);
        return true;
    }
    if (b->n_out) {
        char m[LINK_SENT_ROOM];
        memcpy(m, b->out[0], sizeof m);
        memmove(b->out[0], b->out[1], sizeof b->out[0] * (size_t)--b->n_out);
        gw_hear(g, m);
        return true;
    }
    const int before = g->n_box;
    gw_poll(g);
    return g->n_box != before;
}

/* returns the number of steps the story took */
static int story(int trouble, int at, uint32_t seed)
{
    static board_t b;
    static gw_t g;
    board_new(&b, seed);
    gw_new(&g, 2);
    int step = 0, slept = 0, renewed = 0, asked = 0, quiet = 0;
    for (int i = 0; i < 4000; i++) {
        const bool sleeping = slept > 0 && slept < 8;
        if (sleeping) slept++;
        tick(&b, 500, !sleeping);
        if (b.fail_keep && trouble == KEEP_FAILS && ++quiet > 20) b.fail_keep = false;
        if (!b.open && !b.opening) gw_drop(&g);

        bool moved = false;
        if (b.open || b.opening) {
            const bool hearing = b.open && !g.n_box && b.n_out;
            if (trouble == BUSY && step + 1 == at && hearing) {
                /* the gateway could not reach Orbit: it says so and does nothing */
                b.n_out = 0;
                gw_say(&g, "{\"t\":\"busy\",\"retryIn\":15}");
                step++;
                moved = true;
            } else if (move(&b, &g)) {
                step++;
                moved = true;
            }
        }
        if (moved && step == at) {
            if (trouble == POWER_CUT) {
                boot(&b);
                gw_drop(&g);
            } else if (trouble == DROP && b.open) {
                b.n_out = 0;
                gw_drop(&g);
                b.open = false;
                link_closed(&b.l);
            } else if (trouble == KEEP_FAILS) {
                b.fail_keep = true;
            }
        }

        /* the person */
        const linkview_t *v = link_view(&b.l);
        if (v->stage == LINKV_CODE && g.pairing == P_CODE) g.pairing = P_CONFIRM;      /* approved on the phone */
        if (v->stage == LINKV_CONFIRM) link_request(&b.l, LINKREQ_YES, 0);
        if (!v->linked && (v->stage == LINKV_NONE || v->stage == LINKV_FAILED) && asked < 6
            && b.l.s.stage == LINK_KEPT_NONE) {
            CHECK(!g.linked, "%s at %d: Orbit holds a link the board forgot", TROUBLE[trouble], at);
            asked++;
            link_request(&b.l, LINKREQ_BEGIN, 0);
        }
        CHECK(!(v->linked && b.l.s.stage != LINK_KEPT_LINKED), "view says linked");

        /* once linked: the screen sleeps, wakes, and later the token runs out */
        if (v->linked && v->online && !slept) slept = 1;
        else if (v->linked && v->online && slept >= 8 && !renewed && !g.n_box && !b.n_out) {
            gw_challenge(&g);
            renewed = 1;
        } else if (renewed && v->linked && v->online && !g.n_box && !b.n_out && b.l.deadline == 0 && g.signins >= 2) {
            break;
        }
        CHECK(b.l.v.lost_rev == 0, "%s at %d: said Not linked any more", TROUBLE[trouble], at);
        if (b.l.v.lost_rev) break;
    }
    const linkview_t *v = link_view(&b.l);
    CHECK(g.copied == 0, "%s at %d: taken for a copy", TROUBLE[trouble], at);
    CHECK(v->linked && v->online && g.linked, "%s at %d (seed %u): not linked at the end (stage %d kept %d orbit %d)",
          TROUBLE[trouble], at, (unsigned)seed, v->stage, b.l.s.stage, g.linked);
    CHECK(v->n == 2 && !strcmp(v->brick[1].name, "Brick B"), "Bricks");
    CHECK(b.has_s && b.nv_s.stage == LINK_KEPT_LINKED && b.has_b && b.nv_b.n == 2, "not kept");
    if (trouble == NOTHING) CHECK(g.links == 1 && g.signins >= 2 && asked == 1 && b.wipes == 1, "%d %d %d %d", g.links,
                                  g.signins, asked, b.wipes);
    return step;
}

/* ---------------------------------------------------------------- single things */

static void run(board_t *b, gw_t *g, int n)
{
    for (int i = 0; i < n; i++) {
        tick(b, 100, true);
        move(b, g);
    }
}

static void link_up(board_t *b, gw_t *g, int bricks, uint32_t seed)
{
    board_new(b, seed);
    gw_new(g, bricks);
    link_request(&b->l, LINKREQ_BEGIN, 0);
    run(b, g, 10);
    g->pairing = P_CONFIRM;
    run(b, g, 10);
    link_request(&b->l, LINKREQ_YES, 0);
    run(b, g, 10);
}

/* spoken turns go through the link: to the Brick in front, only while signed in, and end with the link */
static size_t s_said_sound;
static int s_released;

static bool io_send_binary(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    (void)data;
    s_said_sound += len;
    return true;
}

static void io_release(void *ctx, uint8_t *rec)
{
    (void)ctx;
    (void)rec;
    s_released++;
}

static void spoken(void)
{
    static board_t b;
    static gw_t g;
    static talk_t talk;
    static uint8_t rec[6000], sound[8000];
    link_up(&b, &g, 2, 77);
    b.l.io.send_binary = io_send_binary;
    b.l.io.release = io_release;
    link_set_talk(&b.l, &talk, sound, sizeof sound);
    tick(&b, 100, true);
    memset(rec, 5, sizeof rec);
    b.n_out = 0;
    link_talk(&b.l, rec, sizeof rec, 2);
    CHECK(b.n_out == 1 && strstr(b.out[0], "{\"t\":\"turn\"") && strstr(b.out[0], "\"seat\":\"seat-"), "turn: %s", b.out[0]);
    char m[300], turn[LINK_TURN_ROOM];
    memcpy(turn, talk.turn, sizeof turn);
    b.n_out = 0;
    snprintf(m, sizeof m, "{\"t\":\"turn_go\",\"turn\":\"%s\",\"have\":0}", turn);
    hear(&b, m);
    while (talk_pump(&talk)) {}
    CHECK(s_said_sound == sizeof rec && b.n_out == 1 && strstr(b.out[0], "turn_end"), "%zu bytes of sound", s_said_sound);
    snprintf(m, sizeof m, "{\"t\":\"turn_state\",\"turn\":\"%s\",\"state\":\"heard\"}", turn);
    hear(&b, m);
    CHECK(s_released == 1 && !rec[0] && talk_view(&talk)->stage == TALKV_THINKING, "heard");
    snprintf(m, sizeof m, "{\"t\":\"answer\",\"turn\":\"%s\",\"caption\":\"Yes.\",\"more\":false}", turn);
    hear(&b, m);
    static const uint8_t mp3[3] = { 1, 2, 3 };
    char sha[LINK_DIGEST_ROOM];
    link_digest_bytes(mp3, 3, sha);
    snprintf(m, sizeof m, "{\"t\":\"sound\",\"turn\":\"%s\",\"bytes\":3,\"sha256\":\"%s\",\"format\":\"mp3\"}", turn, sha);
    hear(&b, m);
    link_binary(&b.l, mp3, 3);
    snprintf(m, sizeof m, "{\"t\":\"sound_end\",\"turn\":\"%s\"}", turn);
    hear(&b, m);
    CHECK(talk_view(&talk)->sound_ready && !memcmp(sound, mp3, 3), "sound through the link");
    link_request(&b.l, LINKREQ_UNLINK, 0);
    CHECK(talk_view(&talk)->stage == TALKV_NONE && !sound[0], "unlinked: forgotten");
    link_talk(&b.l, rec, sizeof rec, 2);
    CHECK(talk_view(&talk)->reason == TALK_NOT_LINKED && s_released == 2, "not linked");
}

static void singles(void)
{
    static board_t b;
    static gw_t g;
    const linkview_t *v;

    /* nothing happens until asked */
    board_new(&b, 1);
    for (int i = 0; i < 100; i++) tick(&b, 1000, true);
    CHECK(b.opens == 0 && !b.has_s, "connected unasked");

    /* no address built in */
    link_request(&b.l, LINKREQ_BEGIN, 0);
    link_tick(&b.l, 1000, true, false);
    CHECK(link_view(&b.l)->stage == LINKV_NOT_READY && b.opens == 0, "not ready");

    /* the whole path, and what is shown on the way */
    board_new(&b, 2);
    gw_new(&g, 2);
    link_request(&b.l, LINKREQ_BEGIN, 0);
    CHECK(link_view(&b.l)->stage == LINKV_STARTING, "starting");
    run(&b, &g, 10);
    v = link_view(&b.l);
    CHECK(v->stage == LINKV_CODE && !strcmp(v->code, "123456") && strstr(v->url, "#device="), "code");
    CHECK(b.has_s && b.nv_s.key_len > 60 && b.nv_s.stage == LINK_KEPT_NONE, "key kept");
    g.pairing = P_CONFIRM;
    run(&b, &g, 10);
    CHECK(v->stage == LINKV_CONFIRM && !strcmp(v->owner, "Amal") && v->n == 2 && v->more == 0, "confirm");
    CHECK(v->brick[0].color == 0 && v->brick[1].color == 5, "colours %d %d", v->brick[0].color, v->brick[1].color);
    link_request(&b.l, LINKREQ_YES, 0);
    CHECK(b.nv_s.stage == LINK_KEPT_ANSWERING && b.nv_s.secret[0] && b.nv_s.next[0]
              && strcmp(b.nv_s.secret, b.nv_s.next), "kept before it is sent");
    run(&b, &g, 10);
    CHECK(v->linked && v->online && v->linked_rev == 1 && v->stage == LINKV_NONE, "linked");

    /* a swipe is kept late, as its own small value; the same Brick stays in front when the list changes */
    const int lists = b.brick_keeps, fronts = b.front_keeps;
    link_request(&b.l, LINKREQ_FRONT, 1);
    CHECK(v->front == 1 && b.front_keeps == fronts, "front shown, not yet kept");
    run(&b, &g, 15);
    link_request(&b.l, LINKREQ_FRONT, 0);       /* another swipe: the wait starts again */
    run(&b, &g, 15);
    link_request(&b.l, LINKREQ_FRONT, 1);
    run(&b, &g, 19);
    CHECK(b.front_keeps == fronts, "kept too soon");
    run(&b, &g, 3);
    CHECK(b.front_keeps == fronts + 1 && b.brick_keeps == lists && !strcmp(b.nv_front, b.nv_b.brick[1].seat),
          "front kept alone: %d %d", b.front_keeps - fronts, b.brick_keeps - lists);
    boot(&b);
    v = link_view(&b.l);
    CHECK(v->front == 1 && !strcmp(v->brick[1].name, "Brick B"), "front after a restart: %d", v->front);
    run(&b, &g, 30);
    CHECK(v->online && v->front == 1, "signed in again");
    gw_linked(&g, "bricks");
    run(&b, &g, 5);
    CHECK(v->front == 1, "front stays");
    /* a new one in front of it: still the same Brick shown */
    g.n_bricks = 3;
    strcpy(g.names[2], g.names[1]);
    strcpy(g.names[1], "New");
    strcpy(g.looks[1], "brick-pink");
    gw_linked(&g, "bricks");
    run(&b, &g, 5);
    CHECK(v->n == 3 && v->front == 2 && !strcmp(v->brick[2].name, "Brick B"), "front follows the Brick: %d", v->front);
    /* the one in front taken off: a challenge, a sign-in, the new list */
    g.n_bricks = 2;
    const int signins = g.signins;
    gw_challenge(&g);
    run(&b, &g, 10);
    CHECK(g.signins == signins + 1 && g.copied == 0 && v->n == 2 && v->front == 1, "taken off: %d %d", v->n, v->front);
    /* all of them */
    g.n_bricks = 0;
    gw_linked(&g, "bricks");
    run(&b, &g, 5);
    CHECK(v->linked && v->n == 0 && v->front == 0, "none");

    /* a swipe made over a list that has changed since chooses nothing */
    link_up(&b, &g, 3, 5);
    v = link_view(&b.l);
    const unsigned list = v->bricks_rev;
    g.n_bricks = 2;
    gw_linked(&g, "bricks");
    run(&b, &g, 2);
    const int was_front = v->front;
    link_request(&b.l, LINKREQ_FRONT | LINKREQ_SEEN(list), 1);
    CHECK(v->bricks_rev != list && v->front == was_front, "a swipe over the old list was taken: %d", v->front);
    link_request(&b.l, LINKREQ_FRONT | LINKREQ_SEEN(v->bricks_rev), 1);
    CHECK(v->front == 1, "a swipe over this list: %d", v->front);

    /* the list's record lost, the one in front kept: the new list brings the same one forward */
    link_up(&b, &g, 3, 5);
    link_request(&b.l, LINKREQ_FRONT, 1);
    run(&b, &g, 30);
    char chosen[LINK_ID_ROOM];
    memcpy(chosen, b.nv_front, sizeof chosen);
    CHECK(chosen[0] && !strcmp(chosen, b.nv_b.brick[1].seat), "the second one is kept in front");
    b.has_b = false;
    boot(&b);
    run(&b, &g, 30);
    v = link_view(&b.l);
    CHECK(v->linked && v->n == 3 && v->front == 1 && !strcmp(b.nv_front, chosen), "front lost: %d of %d", v->front, v->n);

    /* a new list while a swipe waits to be kept: what is kept agrees with what is shown */
    link_up(&b, &g, 3, 5);
    v = link_view(&b.l);
    link_request(&b.l, LINKREQ_FRONT, 2);
    g.n_bricks = 2;                              /* the one just chosen is taken off */
    gw_linked(&g, "bricks");
    run(&b, &g, 2);
    CHECK(v->front == 1 && !strcmp(b.nv_front, b.nv_b.brick[1].seat), "kept with the new list: %d", v->front);
    const int settled = b.front_keeps;
    run(&b, &g, 30);
    CHECK(b.front_keeps == settled, "nothing left waiting");

    /* unlinked while a swipe waits: nothing is written afterwards */
    link_request(&b.l, LINKREQ_FRONT, 0);
    link_request(&b.l, LINKREQ_UNLINK, 0);
    const int before = b.front_keeps;
    run(&b, &g, 30);
    CHECK(b.front_keeps == before && !b.nv_front[0] && !b.has_b, "left behind");

    /* a write or a wipe that fails is tried again until it works */
    link_up(&b, &g, 3, 6);
    v = link_view(&b.l);
    b.fail_keep = true;
    link_request(&b.l, LINKREQ_FRONT, 2);
    g.n_bricks = 2;
    gw_linked(&g, "bricks");
    run(&b, &g, 40);
    CHECK(b.nv_b.n == 3 && b.l.bricks_due, "the list was not to be written yet");
    b.fail_keep = false;
    run(&b, &g, 120);
    CHECK(b.nv_b.n == 2 && !b.l.bricks_due && !strcmp(b.nv_front, b.nv_b.brick[v->front].seat), "written in the end");
    b.fail_wipe = true;
    link_request(&b.l, LINKREQ_UNLINK, 0);
    run(&b, &g, 60);
    CHECK(b.has_s && b.nv_s.stage == LINK_KEPT_NONE && !b.nv_s.secret[0] && b.l.wipe_due && !v->linked,
          "unlinked, written over, the wipe still to do");
    boot(&b);                                   /* a restart before the wipe works */
    v = link_view(&b.l);
    CHECK(!v->linked && v->stage == LINKV_NONE, "the old link came back");
    b.fail_wipe = false;
    link_up(&b, &g, 3, 22);
    v = link_view(&b.l);
    b.fail_wipe = true;
    link_request(&b.l, LINKREQ_UNLINK, 0);
    run(&b, &g, 60);
    b.fail_wipe = false;
    run(&b, &g, 60);
    CHECK(!b.has_s && !b.has_b && !b.nv_front[0] && !b.l.wipe_due, "wiped in the end");
    boot(&b);
    CHECK(!link_view(&b.l)->linked, "came back after a restart");

    /* "unlinked" is said only when a restart could not bring the link back */
    link_up(&b, &g, 3, 23);
    v = link_view(&b.l);
    uint16_t gone = v->gone_rev;
    link_request(&b.l, LINKREQ_UNLINK, 0);
    CHECK(v->gone_rev != gone && !v->linked, "wiped at once, and not said");
    link_up(&b, &g, 3, 24);
    v = link_view(&b.l);
    gone = v->gone_rev;
    b.fail_wipe = true;
    link_request(&b.l, LINKREQ_UNLINK, 0);
    CHECK(v->gone_rev != gone, "written over is saved: the old link cannot be read");
    b.fail_wipe = false;
    link_up(&b, &g, 3, 25);
    v = link_view(&b.l);
    gone = v->gone_rev;
    b.fail_wipe = b.fail_keep = true;
    link_request(&b.l, LINKREQ_UNLINK, 0);
    run(&b, &g, 120);
    CHECK(v->gone_rev == gone && !v->linked && b.has_s && b.nv_s.stage == LINK_KEPT_LINKED,
          "said to be unlinked while the old link is still kept");
    boot(&b);                                   /* the reason it must not be said */
    CHECK(link_view(&b.l)->linked, "the old record was there to be read");
    v = link_view(&b.l);
    gone = v->gone_rev;
    link_request(&b.l, LINKREQ_UNLINK, 0);
    run(&b, &g, 60);
    CHECK(v->gone_rev == gone, "still nothing saved");
    b.fail_keep = false;                        /* writing works again, wiping not yet */
    run(&b, &g, 120);
    CHECK(v->gone_rev == (uint16_t)(gone + 1) && b.l.wipe_due && b.nv_s.stage == LINK_KEPT_NONE,
          "not written over once it could be");
    b.fail_wipe = false;
    run(&b, &g, 120);
    CHECK(v->gone_rev == (uint16_t)(gone + 1) && !b.has_s && !b.l.wipe_due, "said twice, or not wiped");
    boot(&b);
    CHECK(!link_view(&b.l)->linked, "came back after a restart");

    /* half a pairing message changes nothing */
    board_new(&b, 21);
    link_request(&b.l, LINKREQ_BEGIN, 0);
    tick(&b, 100, true);
    b.open = true;
    link_opened(&b.l);
    hear(&b, "{\"t\":\"challenge\",\"challenge\":\"abc\"}");
    hear(&b, "{\"t\":\"pairing\",\"deviceCode\":\"d\",\"code\":\"123\"}");
    tick(&b, 100, true);
    CHECK(link_view(&b.l)->stage == LINKV_STARTING && b.has_s && !b.l.device_code[0], "half a pairing was taken: %d",
          link_view(&b.l)->stage);

    /* twelve, long, foreign and missing names, strange looks, and `more` */
    link_up(&b, &g, 12, 3);
    v = link_view(&b.l);
    CHECK(v->linked && v->n == 12, "twelve");
    hear(&b, "{\"t\":\"bricks\",\"name\":\"x\",\"more\":3,\"seats\":["
             "{\"seat\":\"a\",\"name\":\"An extremely long name that goes on and on past forty characters\",\"look\":\"brick-teal\"},"
             "{\"seat\":\"b\",\"name\":\"\xd9\x84\xd8\xa8\xd9\x86\xd8\xa9\",\"look\":null},"
             "{\"seat\":\"c\",\"name\":\"   \",\"look\":\"cat-woka\"},"
             "{\"seat\":\"d\",\"name\":\"Say \\\"hi\\\"\",\"look\":\"brick-nope\"},"
             "{\"name\":\"no seat\"},{\"seat\":\"bad seat\"},7,null]}");
    CHECK(v->n == 4 && v->more == 3, "read %d and %d more", v->n, v->more);
    CHECK(strlen(v->brick[0].name) == 40 && !v->brick[1].name[0] && !v->brick[2].name[0], "names");
    CHECK(!strcmp(v->brick[3].name, "Say \"hi\"") && v->brick[3].color == 0 && v->brick[0].color == 5, "looks");
    CHECK(b.nv_b.n == 4 && b.nv_b.more == 3, "kept");

    /* what is kept is what comes back after a restart, offline */
    boot(&b);
    v = link_view(&b.l);
    CHECK(v->linked && !v->online && v->n == 4 && v->more == 3, "offline");

    /* more than fit on the device */
    link_up(&b, &g, 38, 4);
    v = link_view(&b.l);
    CHECK(v->linked && v->n == LINK_MAX_SEATS && v->more == 38 - LINK_MAX_SEATS, "over: %d %d", v->n, v->more);

    /* broken and unknown messages change nothing */
    link_up(&b, &g, 2, 5);
    const link_secrets_t was = b.nv_s;
    static const char *const BAD[] = {
        "", "{", "nonsense", "[]", "{}", "{\"t\":1}", "{\"t\":\"wave\"}", "{\"t\":\"challenge\"}",
        "{\"t\":\"challenge\",\"challenge\":\"a b\"}", "{\"t\":\"challenge\",\"challenge\":\"a\\nb\"}",
        "{\"t\":\"bricks\"}", "{\"t\":\"bricks\",\"seats\":7}", "{\"t\":\"pairing\",\"code\":\"12\"}",
        "{\"t\":\"confirm\",\"approval\":\"x\",\"bricks\":[]}", "{\"t\":\"ended\"}", "{\"t\":\"update\"}",
        "{\"t\":\"busy\"}", "{\"t\":\"pairing_state\",\"state\":\"ended\"}",
        "{\"t\":\"bricks\",\"seats\":[[[[[[[[[[[[[[[[[[[[[[[[1]]]]]]]]]]]]]]]]]]]]]]]]}",
    };
    for (size_t i = 0; i < sizeof BAD / sizeof *BAD; i++) hear(&b, BAD[i]);
    v = link_view(&b.l);
    CHECK(v->linked && v->online && v->n == 2 && !memcmp(&was, &b.nv_s, sizeof was) && b.n_out == 0, "moved by junk");
    static char big[LINK_MSG_MAX + 100];
    memset(big, ' ', sizeof big);
    memcpy(big, "{\"t\":\"unlinked\"}", 16);
    link_message(&b.l, big, sizeof big);
    CHECK(v->linked, "too long a message was read");
    /* a cut-off message of every length */
    const char *whole = "{\"t\":\"unlinked\"}";
    for (size_t n = 1; n < strlen(whole); n++) link_message(&b.l, whole, n);
    CHECK(v->linked, "half a message was read");

    /* unlinked and refused wipe everything */
    for (int which = 0; which < 2; which++) {
        link_up(&b, &g, 2, 6);
        const int wipes = b.wipes;
        hear(&b, which ? "{\"t\":\"unlinked\"}" : "{\"t\":\"refused\"}");
        v = link_view(&b.l);
        CHECK(!v->linked && v->lost_rev == 1 && v->n == 0 && b.wipes == wipes + 1 && !b.has_s && !b.open, "wiped");
        for (int i = 0; i < 100; i++) tick(&b, 10000, true);
        CHECK(!b.open && !b.opening, "stays away");
    }

    /* other trouble keeps the link: growing waits, five minutes at most */
    link_up(&b, &g, 2, 7);
    int64_t last = 0, wait = 0;
    int opens = b.opens;
    for (int i = 0; i < 4000; i++) {
        if (b.opening) {
            b.opening = false;
            link_closed(&b.l);
        }
        if (b.open) {
            b.open = false;
            link_closed(&b.l);
            last = b.now;
        }
        tick(&b, 500, true);
        if (b.opens != opens) {
            wait = b.now - last;
            last = b.now;
            opens = b.opens;
            CHECK(wait <= LINK_WAIT_MAX_MS + 1000, "waited %lld", (long long)wait);
        }
    }
    CHECK(link_view(&b.l)->linked && wait >= LINK_WAIT_MAX_MS - 1000 && opens < 25, "waits: %lld, %d tries", (long long)wait,
          opens);
    /* woken: at once */
    tick(&b, 500, false);
    tick(&b, 500, true);
    CHECK(b.opens == opens + 1, "at once after waking");

    /* no answer: hang up after twenty seconds */
    b.opening = false;
    b.open = true;
    gw_drop(&g);
    link_opened(&b.l);
    for (int i = 0; i < 30; i++) tick(&b, 1000, true);
    CHECK(!b.open && link_view(&b.l)->linked, "hung up");

    /* busy: the same words again on the same connection, after the wait */
    link_up(&b, &g, 2, 8);
    gw_challenge(&g);
    tick(&b, 100, true);
    move(&b, &g);
    CHECK(b.n_out == 1, "signing");
    char sent[LINK_SENT_ROOM];
    strcpy(sent, b.out[0]);
    b.n_out = 0;
    opens = b.opens;
    hear(&b, "{\"t\":\"busy\",\"retryIn\":60}");
    for (int i = 0; i < 59; i++) tick(&b, 1000, true);
    CHECK(b.n_out == 0 && b.open, "too soon");
    for (int i = 0; i < 3; i++) tick(&b, 1000, true);
    CHECK(b.n_out == 1 && !strcmp(sent, b.out[0]) && b.opens == opens, "again");
    /* and a drop does not shorten the wait */
    b.n_out = 0;
    hear(&b, "{\"t\":\"busy\",\"retryIn\":600}");
    b.open = false;
    link_closed(&b.l);
    for (int i = 0; i < 590; i++) tick(&b, 1000, true);
    CHECK(b.opens == opens, "came back early");
    for (int i = 0; i < 20; i++) tick(&b, 1000, true);
    CHECK(b.opens == opens + 1, "never came back");

    /* update needed: the link stays */
    link_up(&b, &g, 2, 9);
    gw_challenge(&g);
    tick(&b, 100, true);
    move(&b, &g);
    hear(&b, "{\"t\":\"update\"}");
    v = link_view(&b.l);
    CHECK(v->linked && v->update && !v->online && !b.open && b.has_s, "update");
    g.n_box = 0;
    b.n_out = 0;
    run(&b, &g, 200);
    CHECK(v->online && !v->update, "after the update");

    /* No: nothing is linked and nothing is kept */
    board_new(&b, 10);
    gw_new(&g, 2);
    link_request(&b.l, LINKREQ_BEGIN, 0);
    run(&b, &g, 10);
    g.pairing = P_CONFIRM;
    run(&b, &g, 10);
    link_request(&b.l, LINKREQ_NO, 0);
    CHECK(b.n_out == 1 && strstr(b.out[0], "refuse"), "said No");
    gw_hear(&g, b.out[0]);
    v = link_view(&b.l);
    CHECK(!v->linked && v->stage == LINKV_NONE && !b.has_s && !g.linked, "No");

    /* No as the screen sends it, with the leaving it causes: the gateway is still told */
    board_new(&b, 31);
    gw_new(&g, 2);
    link_request(&b.l, LINKREQ_BEGIN, 0);
    run(&b, &g, 10);
    g.pairing = P_CONFIRM;
    run(&b, &g, 10);
    link_request(&b.l, LINKREQ_NO | LINKREQ_CANCEL | LINKREQ_SEEN(link_view(&b.l)->confirm_rev), 0);
    CHECK(b.n_out == 1 && strstr(b.out[0], "refuse"), "No with the leaving");
    CHECK(link_view(&b.l)->stage == LINKV_NONE && !b.has_s && !b.open, "given up");

    /* a No to a question that has changed since answers nothing; leaving still gives the link up */
    board_new(&b, 32);
    gw_new(&g, 2);
    link_request(&b.l, LINKREQ_BEGIN, 0);
    run(&b, &g, 10);
    g.pairing = P_CONFIRM;
    run(&b, &g, 10);
    const unsigned old = link_view(&b.l)->confirm_rev;
    hear(&b, "{\"t\":\"confirm\",\"approval\":\"another\",\"owner\":\"Sam\",\"bricks\":[]}");
    link_request(&b.l, LINKREQ_NO | LINKREQ_SEEN(old), 0);
    CHECK(link_view(&b.l)->stage == LINKV_CONFIRM && !b.n_out, "an old No was taken");
    link_request(&b.l, LINKREQ_NO | LINKREQ_CANCEL | LINKREQ_SEEN(old), 0);
    CHECK(link_view(&b.l)->stage == LINKV_NONE && !b.n_out && !b.has_s, "left after an old No");

    /* a sign-in that brings the same list leaves it as it was; another list counts as new */
    link_up(&b, &g, 2, 33);
    v = link_view(&b.l);
    const unsigned kept_rev = v->bricks_rev;
    const int signed_in = g.signins;
    b.open = false;
    link_closed(&b.l);
    run(&b, &g, 200);
    CHECK(v->online && g.signins > signed_in && v->bricks_rev == kept_rev, "the same list counted as new");
    g.n_bricks = 3;
    b.open = false;
    link_closed(&b.l);
    run(&b, &g, 400);
    CHECK(v->online && v->n == 3 && v->bricks_rev != kept_rev, "another list");

    /* "linked" that cannot be kept: the answered pairing stays whole, to be asked about again */
    board_new(&b, 34);
    gw_new(&g, 2);
    link_request(&b.l, LINKREQ_BEGIN, 0);
    run(&b, &g, 10);
    g.pairing = P_CONFIRM;
    run(&b, &g, 10);
    link_request(&b.l, LINKREQ_YES, 0);
    b.fail_keep = true;
    hear(&b, "{\"t\":\"linked\",\"seats\":[]}");
    CHECK(b.l.s.stage == LINK_KEPT_ANSWERING && b.l.s.device_code[0] && b.l.s.approval[0], "pairing lost");
    b.fail_keep = false;
    gw_drop(&g);
    b.open = false;
    b.n_out = 0;
    run(&b, &g, 200);
    CHECK(link_view(&b.l)->linked && !g.copied, "linked on the second try");

    /* leaving the screen before the press links nothing; after it, the link goes on */
    board_new(&b, 11);
    gw_new(&g, 2);
    link_request(&b.l, LINKREQ_BEGIN, 0);
    run(&b, &g, 10);
    link_request(&b.l, LINKREQ_CANCEL, 0);
    CHECK(link_view(&b.l)->stage == LINKV_NONE && !b.has_s && !b.open, "left");
    for (int i = 0; i < 100; i++) tick(&b, 10000, true);
    CHECK(!b.open && !b.opening, "stays away");

    /* Link pressed while reconnecting: it is not lost, and is sent when the same question comes back */
    board_new(&b, 19);
    gw_new(&g, 2);
    link_request(&b.l, LINKREQ_BEGIN, 0);
    run(&b, &g, 10);
    g.pairing = P_CONFIRM;
    run(&b, &g, 10);
    b.open = false;
    link_closed(&b.l);
    link_request(&b.l, LINKREQ_YES, 0);
    CHECK(link_view(&b.l)->stage == LINKV_SENDING && b.nv_s.stage == LINK_KEPT_ANSWERING, "kept while away");
    run(&b, &g, 200);
    CHECK(link_view(&b.l)->linked && g.copied == 0 && g.links == 1, "sent on the way back");

    /* Link pressed while reconnecting, and the same approval comes back with other words: asked again */
    board_new(&b, 35);
    gw_new(&g, 2);
    link_request(&b.l, LINKREQ_BEGIN, 0);
    run(&b, &g, 10);
    g.pairing = P_CONFIRM;
    run(&b, &g, 10);
    b.open = false;
    link_closed(&b.l);
    link_request(&b.l, LINKREQ_YES, 0);
    snprintf(g.names[0], sizeof g.names[0], "Another Brick");
    run(&b, &g, 200);
    CHECK(link_view(&b.l)->stage == LINKV_CONFIRM && !g.links && b.l.s.stage == LINK_KEPT_NONE, "other words were said Yes to");
    link_request(&b.l, LINKREQ_YES | LINKREQ_SEEN(link_view(&b.l)->confirm_rev), 0);
    run(&b, &g, 20);
    CHECK(link_view(&b.l)->linked && g.links == 1, "linked after the second look");

    /* the same, and the take-back cannot be written: it is asked about again, not left at "Linking" */
    board_new(&b, 37);
    gw_new(&g, 2);
    link_request(&b.l, LINKREQ_BEGIN, 0);
    run(&b, &g, 10);
    g.pairing = P_CONFIRM;
    run(&b, &g, 10);
    b.open = false;
    link_closed(&b.l);
    link_request(&b.l, LINKREQ_YES, 0);
    snprintf(g.names[0], sizeof g.names[0], "Another Brick");
    b.fail_keep = true;
    const unsigned pressed = link_view(&b.l)->confirm_rev;
    run(&b, &g, 40);
    CHECK(b.l.s.stage == LINK_KEPT_ANSWERING && !g.links, "kept as it was");
    b.fail_keep = false;
    run(&b, &g, 400);
    CHECK(link_view(&b.l)->stage == LINKV_CONFIRM && !g.links, "stuck at Linking");
    CHECK(link_view(&b.l)->confirm_rev != pressed, "the new question has the old number");
    link_request(&b.l, LINKREQ_YES | LINKREQ_SEEN(pressed), 0);
    CHECK(link_view(&b.l)->stage == LINKV_CONFIRM && b.l.s.stage == LINK_KEPT_NONE, "a Yes to the old words was taken");

    /* a wipe that fails: the old list of Bricks is written over, not left for the next account */
    link_up(&b, &g, 2, 38);
    b.fail_wipe = true;
    link_request(&b.l, LINKREQ_UNLINK, 0);
    CHECK(!b.has_b || !b.nv_b.n, "the old list stayed: %u", (unsigned)b.nv_b.n);
    /* another link's list, left in the memory beside a new one, is not shown */
    link_up(&b, &g, 2, 39);
    static link_bricks_t old_list;
    old_list = b.nv_b;
    link_request(&b.l, LINKREQ_UNLINK, 0);
    link_up(&b, &g, 2, 40);
    boot(&b);
    CHECK(link_view(&b.l)->n == 2, "its own list was not shown");
    b.nv_b = old_list;
    b.has_b = true;
    boot(&b);
    CHECK(link_view(&b.l)->linked && !link_view(&b.l)->n, "another link's list was shown: %d", link_view(&b.l)->n);

    /* the list's revision never comes round to 0, which would mean "not said" */
    link_up(&b, &g, 2, 36);
    b.l.v.bricks_rev = 65535;
    hear(&b, "{\"t\":\"bricks\",\"seats\":[]}");
    CHECK(link_view(&b.l)->bricks_rev == 1, "revision %u", (unsigned)link_view(&b.l)->bricks_rev);

    /* the question changes under the finger: the Yes for the old one answers nothing */
    board_new(&b, 20);
    gw_new(&g, 2);
    link_request(&b.l, LINKREQ_BEGIN, 0);
    run(&b, &g, 10);
    g.pairing = P_CONFIRM;
    run(&b, &g, 10);
    v = link_view(&b.l);
    const unsigned first = v->confirm_rev;
    CHECK(v->stage == LINKV_CONFIRM && first, "asked");
    hear(&b, "{\"t\":\"confirm\",\"approval\":\"another\",\"owner\":\"Sam\",\"bricks\":[]}");
    CHECK(v->confirm_rev != first && !strcmp(v->owner, "Sam"), "a new question");
    link_request(&b.l, LINKREQ_YES | LINKREQ_SEEN(first), 0);
    CHECK(v->stage == LINKV_CONFIRM && b.l.s.stage == LINK_KEPT_NONE, "an old Yes was taken");
    /* the same approval with other words is another question; said again unchanged, it is not */
    const unsigned second = v->confirm_rev;
    hear(&b, "{\"t\":\"confirm\",\"approval\":\"another\",\"owner\":\"Sam\",\"bricks\":[]}");
    CHECK(v->confirm_rev == second, "asked again in the same words");
    hear(&b, "{\"t\":\"confirm\",\"approval\":\"another\",\"owner\":\"Kim\",\"bricks\":[]}");
    CHECK(v->confirm_rev != second && !strcmp(v->owner, "Kim"), "other words under one approval");
    link_request(&b.l, LINKREQ_YES | LINKREQ_SEEN(second), 0);
    CHECK(v->stage == LINKV_CONFIRM && b.l.s.stage == LINK_KEPT_NONE, "a Yes to the old words was taken");
    link_request(&b.l, LINKREQ_YES | LINKREQ_SEEN(v->confirm_rev), 0);
    CHECK(v->stage == LINKV_SENDING && !strcmp(b.nv_s.approval, "another"), "the new Yes");

    /* ten minutes without a press */
    board_new(&b, 12);
    gw_new(&g, 2);
    link_request(&b.l, LINKREQ_BEGIN, 0);
    run(&b, &g, 10);
    tick(&b, 601000, true);
    CHECK(link_view(&b.l)->stage == LINKV_FAILED && !b.has_s && !b.open, "ran out");

    /* Link pressed, the answer never arrived, and the pairing has ended: one sign-in, then forget */
    board_new(&b, 13);
    gw_new(&g, 2);
    link_request(&b.l, LINKREQ_BEGIN, 0);
    run(&b, &g, 10);
    g.pairing = P_CONFIRM;
    run(&b, &g, 10);
    link_request(&b.l, LINKREQ_YES, 0);
    b.n_out = 0;            /* lost */
    g.pairing = P_ENDED;
    g.watching = false;
    hear(&b, "{\"t\":\"ended\"}");
    CHECK(b.has_s && b.nv_s.stage == LINK_KEPT_ANSWERING, "not forgotten yet");
    run(&b, &g, 20);
    CHECK(link_view(&b.l)->stage == LINKV_FAILED && !b.has_s && g.copied == 0, "forgotten after the sign-in");

    /* the same, but the link had been made after all */
    board_new(&b, 14);
    gw_new(&g, 2);
    link_request(&b.l, LINKREQ_BEGIN, 0);
    run(&b, &g, 10);
    g.pairing = P_CONFIRM;
    run(&b, &g, 10);
    link_request(&b.l, LINKREQ_YES, 0);
    gw_hear(&g, b.out[0]);      /* taken, */
    b.n_out = 0;
    g.n_box = 0;                /* and the reply lost */
    hear(&b, "{\"t\":\"ended\"}");
    run(&b, &g, 20);
    CHECK(link_view(&b.l)->linked && g.copied == 0, "found by signing in");

    /* unlink on the device */
    link_up(&b, &g, 2, 15);
    link_request(&b.l, LINKREQ_UNLINK, 0);
    v = link_view(&b.l);
    CHECK(!v->linked && !b.has_s && !b.has_b && !b.open && v->lost_rev == 0, "unlinked here");
    for (int i = 0; i < 100; i++) tick(&b, 10000, true);
    CHECK(!b.open && !b.opening, "stays away");

    /* a kept record that is not whole */
    link_up(&b, &g, 2, 16);
    b.nv_s.secret[0] = 0;
    boot(&b);
    run(&b, &g, 20);
    CHECK(!link_view(&b.l)->linked && !b.has_s, "no secret: not linked");
    link_up(&b, &g, 2, 17);
    b.nv_s.next[0] = 0;
    boot(&b);
    run(&b, &g, 20);
    CHECK(link_view(&b.l)->online && g.copied == 0, "a next secret is made again");
    link_up(&b, &g, 2, 18);
    b.nv_s.version = 9;
    boot(&b);
    CHECK(!link_view(&b.l)->linked, "a record from another version");
}

/* real messages with bytes changed, cut and repeated: nothing may break (run with -DSANITIZE=ON) */
static void mangled(void)
{
    static const char *const REAL[] = {
        "{\"t\":\"challenge\",\"challenge\":\"challenge-1\"}",
        "{\"t\":\"pairing\",\"deviceCode\":\"d\",\"code\":\"123456\",\"link\":\"https://x.test/#a\",\"expiresIn\":600}",
        "{\"t\":\"confirm\",\"owner\":\"A\",\"approval\":\"a\",\"more\":2,\"bricks\":[{\"name\":\"B\",\"look\":\"brick-red\"}]}",
        "{\"t\":\"linked\",\"name\":\"P\",\"seats\":[{\"seat\":\"s\",\"name\":\"B\",\"look\":\"brick-red\"}]}",
        "{\"t\":\"pairing_state\",\"state\":\"linked\"}",
        "{\"t\":\"busy\",\"retryIn\":1e99}",
        "{\"t\":\"ended\"}",
    };
    static const char ALPHABET[] = "{}[]\":,\\ 0e-.tnu\x01\xff";
    static board_t b;
    uint32_t r = 7;
    board_new(&b, 20);
    for (int i = 0; i < 40000; i++) {
        unsigned char pick[8];
        rng(&r, pick, sizeof pick);
        const char *real = REAL[pick[0] % (sizeof REAL / sizeof *REAL)];
        size_t n = strlen(real);
        char *m = malloc(n);        /* exactly as long as said, so that a read past it is caught */
        memcpy(m, real, n);
        for (int k = 0; k < pick[1] % 4; k++) m[(size_t)(pick[2 + k] * 31) % n] = ALPHABET[pick[7 - k] % (sizeof ALPHABET - 1)];
        if (pick[6] % 8 == 0) n = 1 + pick[5] % n;
        if (!b.open && !b.opening) {
            if (b.l.s.stage == LINK_KEPT_NONE && !b.l.starting) link_request(&b.l, LINKREQ_BEGIN, 0);
            tick(&b, 400000, true);
        }
        if (b.opening) {
            b.opening = false;
            b.open = true;
            link_opened(&b.l);
        }
        link_message(&b.l, m, n);
        free(m);
        b.n_out = 0;
        tick(&b, 100, true);
        if (link_view(&b.l)->stage == LINKV_CONFIRM) link_request(&b.l, LINKREQ_YES, 0);
        b.n_out = 0;
    }
    checks++;
}

int main(void)
{
    singles();
    spoken();
    mangled();
    const int steps = story(NOTHING, 0, 100);
    for (int trouble = POWER_CUT; trouble < N_TROUBLES; trouble++)
        for (int at = 1; at <= steps; at++) story(trouble, at, 100 + (uint32_t)at);
    printf("a whole link is %d steps; each tried with a power cut, a drop, a busy answer and a failed save\n", steps);
    printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
