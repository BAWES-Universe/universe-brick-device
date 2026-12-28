#include "link.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"

enum {
    OFF,            /* no connection */
    OPENING,
    HELLO,          /* said hello, waiting for a challenge */
    STARTING,       /* sent start, waiting for the code */
    WATCHING,       /* a link is being made: the gateway tells us what to show */
    ANSWERED,       /* sent answer */
    AGAIN,          /* asked where the link being made stands */
    SIGNING,        /* sent signin */
    ON,             /* linked and connected */
};

static const char *const COLORS[] = { "orange", "red", "amber", "lime", "green", "teal",
                                      "sky", "blue", "violet", "pink", "white", "charcoal" };

static void note(const link_t *l, const char *words)
{
    if (l->io.note) l->io.note(l->io.ctx, words);
}

/* ---------------------------------------------------------------- what arrives */

/* a value we will sign or send back: short, and of characters that need no escaping */
static bool token(const cJSON *o, const char *name, char *out, size_t room)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, name);
    if (!cJSON_IsString(v) || !v->valuestring) return false;
    const size_t n = strlen(v->valuestring);
    if (!n || n >= room) return false;
    for (const char *p = v->valuestring; *p; p++) {
        const char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("-_.~+/=:", c)))
            return false;
    }
    memcpy(out, v->valuestring, n + 1);
    return true;
}

/* a name to show: empty if it has letters our font lacks, or none at all */
static void shown_name(const cJSON *o, const char *name, char out[LINK_NAME_ROOM])
{
    out[0] = 0;
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, name);
    if (!cJSON_IsString(v) || !v->valuestring) return;
    size_t n = 0;
    bool seen = false;
    for (const unsigned char *p = (const unsigned char *)v->valuestring; *p && n < LINK_NAME_ROOM - 1; p++) {
        if (*p < 32 || *p > 126) {
            out[0] = 0;
            return;
        }
        if (*p != ' ') seen = true;
        out[n++] = (char)*p;
    }
    out[seen ? n : 0] = 0;
}

static uint8_t color_of(const cJSON *o)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, "look");
    if (cJSON_IsString(v) && v->valuestring && !strncmp(v->valuestring, "brick-", 6))
        for (size_t i = 0; i < sizeof COLORS / sizeof *COLORS; i++)
            if (!strcmp(v->valuestring + 6, COLORS[i])) return (uint8_t)i;
    return 0;       /* any other look: the orange Brick */
}

static double number(const cJSON *o, const char *name, double fallback, double lo, double hi)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, name);
    if (!cJSON_IsNumber(v)) return fallback;
    const double d = v->valuedouble;
    return d >= lo ? (d <= hi ? d : hi) : lo;
}

/* deeper than any message of ours is refused before it is read: the reader goes down by calling itself */
static bool too_deep(const char *text, size_t len)
{
    int depth = 0;
    bool in_string = false;
    for (size_t i = 0; i < len; i++) {
        const char c = text[i];
        if (in_string) {
            if (c == '\\') i++;
            else if (c == '"') in_string = false;
        } else if (c == '"') in_string = true;
        else if (c == '{' || c == '[') {
            if (++depth > 4) return true;
        } else if (c == '}' || c == ']') depth--;
    }
    return false;
}

/* ---------------------------------------------------------------- the view and what is kept */

/* a revision never comes round to 0, which in a request means "not said" */
static uint16_t next_rev(uint16_t rev)
{
    return rev == 65535 ? 1 : (uint16_t)(rev + 1);
}

static void show_bricks(link_t *l)
{
    l->v.n = l->b.n;
    for (int i = 0; i < l->b.n; i++) {
        memcpy(l->v.brick[i].name, l->b.brick[i].name, LINK_NAME_ROOM);
        l->v.brick[i].color = l->b.brick[i].color;
    }
    l->v.front = l->b.front;
    l->v.more = l->b.more;
    l->v.front_rev++;
    l->v.bricks_rev = next_rev(l->v.bricks_rev);
}

/* one number for the link's key, kept with its list of Bricks: FNV */
static uint32_t link_tag(const link_secrets_t *s)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < s->key_len && i < LINK_KEY_ROOM; i++) h = (h ^ s->key[i]) * 16777619u;
    return h;
}

static bool keep(link_t *l)
{
    if (l->io.keep_secrets(l->io.ctx, &l->s)) {
        l->wipe_due = false;        /* written over: what was to be wiped is gone, and this must stay */
        l->old_kept = false;
        return true;
    }
    note(l, "could not keep the link");
    return false;
}

/* the list kept with the Bricks has an older idea of which is in front; this one overrides it */
static void keep_front(link_t *l)
{
    char seat[LINK_ID_ROOM] = "";
    if (l->b.front < l->b.n) snprintf(seat, sizeof seat, "%s", l->b.brick[l->b.front].seat);
    l->front_at = 0;
    if (!strcmp(seat, l->kept_front)) return;
    if (l->io.keep_front(l->io.ctx, seat)) {
        memcpy(l->kept_front, seat, sizeof seat);
    } else {
        l->front_at = l->now + LINK_KEEP_AGAIN_MS;
        note(l, "could not keep the Brick in front");
    }
}

static void keep_bricks(link_t *l)
{
    l->bricks_due = !l->io.keep_bricks(l->io.ctx, &l->b);
    if (l->bricks_due) {
        l->store_at = l->now + LINK_KEEP_AGAIN_MS;
        note(l, "could not keep the Bricks");
    }
}

static void hang_up(link_t *l)
{
    if (l->phase != OFF) l->io.close(l->io.ctx);
    l->phase = OFF;
    l->v.online = false;
    l->resend_at = 0;
}

/* wait longer each time: 2 s, 4, 8 and so on to 5 minutes */
static void later(link_t *l)
{
    hang_up(l);
    const int shift = l->tries < 8 ? l->tries : 8;
    int64_t wait = (int64_t)2000 << shift;
    if (wait > LINK_WAIT_MAX_MS) wait = LINK_WAIT_MAX_MS;
    l->retry_at = l->now + wait;
    if (l->tries < 30) l->tries++;
}

static void forget(link_t *l)
{
    l->wipe_due = !l->io.wipe(l->io.ctx);
    l->bricks_due = false;
    l->store_at = l->now + LINK_KEEP_AGAIN_MS;
    memset(&l->s, 0, sizeof l->s);
    memset(&l->b, 0, sizeof l->b);
    memset(l->v.brick, 0, sizeof l->v.brick);
    l->s.version = LINK_KEPT_VERSION;
    l->b.version = LINK_KEPT_VERSION;
    l->old_kept = false;
    /* a wipe that failed: an empty record over the old one, so that a restart cannot bring it back */
    if (l->wipe_due) {
        l->old_kept = !l->io.keep_secrets(l->io.ctx, &l->s);
        l->io.keep_bricks(l->io.ctx, &l->b);
    }
    l->public_key[0] = 0;
    l->device_code[0] = l->approval[0] = 0;
    l->starting = l->checking = false;
    memset(l->sent, 0, sizeof l->sent);
    memset(l->kept_front, 0, sizeof l->kept_front);     /* wiped with the rest */
    l->front_at = 0;
    l->v.linked = l->v.update = false;
    l->v.code[0] = l->v.url[0] = l->v.owner[0] = 0;
    l->v.stage = LINKV_NONE;
    show_bricks(l);
    if (l->talk) talk_forget(l->talk);
}

/* An unlink asked for on the screen is said to be done only once a restart could not undo it. */
static void say_gone(link_t *l)
{
    if (!l->unlinking || l->old_kept) return;
    l->unlinking = false;
    l->v.gone_rev++;
    note(l, "unlinked here");
}

/* the gateway or the person said no */
static void refused(link_t *l)
{
    const bool was_linked = l->s.stage == LINK_KEPT_LINKED;
    const bool wanted = l->starting || l->s.stage == LINK_KEPT_ANSWERING || l->v.stage != LINKV_NONE;
    hang_up(l);
    forget(l);
    l->tries = 0;
    l->retry_at = 0;
    if (was_linked) {
        l->v.lost_rev++;
        note(l, "not linked any more");
    } else if (wanted) {
        l->v.stage = LINKV_FAILED;
        note(l, "the link was not made");
    }
}

/* ---------------------------------------------------------------- what we say */

static bool send_sent(link_t *l)
{
    l->resend_at = 0;
    if (l->io.send(l->io.ctx, l->sent, strlen(l->sent))) {
        l->deadline = l->now + LINK_REPLY_MS;
        return true;
    }
    later(l);
    return false;
}

static bool say(link_t *l, const char *text)
{
    snprintf(l->sent, sizeof l->sent, "%s", text);
    return send_sent(l);
}

/* a new secret, never the same as `other`: the gateway refuses a next digest equal to the current one */
static bool new_secret(link_t *l, char out[LINK_SECRET_ROOM], const char *other)
{
    for (int i = 0; i < 3; i++)
        if (link_secret_make(out, l->io.rng, l->io.rng_ctx) && strcmp(out, other)) return true;
    return false;
}

static bool have_key(link_t *l)
{
    if (!l->s.key_len) {
        if (!link_key_make(l->s.key, sizeof l->s.key, &l->s.key_len, l->io.rng, l->io.rng_ctx)) return false;
        l->public_key[0] = 0;
        if (!keep(l)) return false;
    }
    if (!l->public_key[0]
        && !link_key_public(l->s.key, l->s.key_len, l->public_key, sizeof l->public_key, l->io.rng, l->io.rng_ctx))
        return false;
    return true;
}

static bool sign(link_t *l, const char *text, char out[LINK_SIGNATURE_ROOM])
{
    return link_key_sign(l->s.key, l->s.key_len, text, out, LINK_SIGNATURE_ROOM, l->io.rng, l->io.rng_ctx);
}

static void say_hello(link_t *l)
{
    /* the key is made here, with the radio on, so the chip's random numbers are good */
    if (!have_key(l)) {
        note(l, "no key");
        later(l);
        return;
    }
    char m[64 + LINK_PUBLIC_ROOM];
    snprintf(m, sizeof m, "{\"t\":\"hello\",\"v\":1,\"publicKey\":\"%s\"}", l->public_key);
    l->phase = HELLO;
    say(l, m);
}

static void say_start(link_t *l, const char *challenge)
{
    char text[512], signature[LINK_SIGNATURE_ROOM], m[640];
    snprintf(text, sizeof text, "universe-device:v1\nstart\n%s\n%s\n%s\n%s", challenge, l->public_key, l->model, l->firmware);
    if (!sign(l, text, signature)) {
        later(l);
        return;
    }
    snprintf(m, sizeof m,
             "{\"t\":\"start\",\"algorithm\":\"ES256\",\"model\":\"%s\",\"firmwareVersion\":\"%s\",\"challenge\":\"%s\","
             "\"signature\":\"%s\"}", l->model, l->firmware, challenge, signature);
    l->phase = STARTING;
    say(l, m);
}

static void say_signin(link_t *l, const char *challenge)
{
    char digest[LINK_DIGEST_ROOM], next[LINK_DIGEST_ROOM], signature[LINK_SIGNATURE_ROOM];
    char text[512], m[640];
    if (!l->s.secret[0]) {
        refused(l);     /* what was kept is not whole: nothing to sign in with */
        return;
    }
    if (!l->s.next[0] || !strcmp(l->s.secret, l->s.next)) {
        if (!new_secret(l, l->s.next, l->s.secret) || !keep(l)) {
            l->s.next[0] = 0;
            later(l);
            return;
        }
    }
    if (!link_digest(l->s.secret, digest) || !link_digest(l->s.next, next)) {
        later(l);
        return;
    }
    snprintf(text, sizeof text, "universe-device:v1\nsignin\n%s\n%s\n%s\n%s\n%s", challenge, l->public_key, l->firmware,
             digest, next);
    if (!sign(l, text, signature)) {
        later(l);
        return;
    }
    snprintf(m, sizeof m,
             "{\"t\":\"signin\",\"firmwareVersion\":\"%s\",\"challenge\":\"%s\",\"secret\":\"%s\",\"nextDigest\":\"%s\","
             "\"signature\":\"%s\"}", l->firmware, challenge, l->s.secret, next, signature);
    l->phase = SIGNING;
    say(l, m);
}

/* Link or No. For Link, the two secrets are already kept. */
static void say_answer(link_t *l, bool yes, const char *code, const char *approval)
{
    char digest[LINK_DIGEST_ROOM] = "", signature[LINK_SIGNATURE_ROOM], text[512], m[640];
    const char *answer = yes ? "link" : "refuse";
    if (yes && !link_digest(l->s.secret, digest)) {
        later(l);
        return;
    }
    snprintf(text, sizeof text, "universe-device:v1\nconfirm\n%s\n%s\n%s\n%s", code, answer, approval, digest);
    if (!sign(l, text, signature)) {
        later(l);
        return;
    }
    snprintf(m, sizeof m,
             "{\"t\":\"answer\",\"deviceCode\":\"%s\",\"answer\":\"%s\",\"approval\":\"%s\",\"nextDigest\":\"%s\","
             "\"signature\":\"%s\"}", code, answer, approval, digest, signature);
    l->phase = ANSWERED;
    say(l, m);
}

static void say_again(link_t *l, const char *code)
{
    char m[64 + LINK_ID_ROOM];
    snprintf(m, sizeof m, "{\"t\":\"again\",\"deviceCode\":\"%s\"}", code);
    l->phase = AGAIN;
    say(l, m);
}

/* the link being made is over, or cannot be asked about: an answered one is checked by signing in */
static void check_by_signing_in(link_t *l)
{
    l->checking = true;
    l->tries = 0;
    hang_up(l);
    l->retry_at = 0;
}

/* ---------------------------------------------------------------- what the gateway says */

static bool read_seats(link_t *l, const cJSON *o)
{
    const cJSON *seats = cJSON_GetObjectItemCaseSensitive(o, "seats");
    if (!cJSON_IsArray(seats)) return false;
    link_bricks_t b = { .version = LINK_KEPT_VERSION, .link = link_tag(&l->s) };
    int more = (int)number(o, "more", 0, 0, 255);
    const cJSON *s;
    cJSON_ArrayForEach(s, seats)
    {
        if (b.n >= LINK_MAX_SEATS) {
            more++;
            continue;
        }
        if (!cJSON_IsObject(s) || !token(s, "seat", b.brick[b.n].seat, LINK_ID_ROOM)) continue;
        shown_name(s, "name", b.brick[b.n].name);
        b.brick[b.n].color = color_of(s);
        b.n++;
    }
    b.more = (uint8_t)(more > 255 ? 255 : more);
    /* the one in front stays in front; with no list yet (its record did not read), the one last
     * kept; if it was taken off, the one now in its place does */
    b.front = l->b.front < b.n ? l->b.front : b.n ? (uint8_t)(b.n - 1) : 0;
    const char *want = l->b.front < l->b.n ? l->b.brick[l->b.front].seat : l->kept_front;
    for (int i = 0; want[0] && i < b.n; i++)
        if (!strcmp(b.brick[i].seat, want)) b.front = (uint8_t)i;
    if (memcmp(&b, &l->b, sizeof b) || l->v.n != b.n) {
        l->b = b;
        keep_bricks(l);
        keep_front(l);
        show_bricks(l);
    }
    return true;
}

static void on_linked(link_t *l, const cJSON *o)
{
    if (l->phase == ON) {       /* said again unasked: a new list */
        read_seats(l, o);
        return;
    }
    if (l->phase != ANSWERED && l->phase != SIGNING) return;
    const bool newly = l->s.stage != LINK_KEPT_LINKED;
    const link_secrets_t was = l->s;
    if (l->phase == SIGNING) {
        /* the one whose digest we sent is now the one to show, and a fresh one follows it */
        char fresh[LINK_SECRET_ROOM];
        if (!new_secret(l, fresh, l->s.next)) return;
        memcpy(l->s.secret, l->s.next, sizeof l->s.secret);
        memcpy(l->s.next, fresh, sizeof l->s.next);
    }
    l->s.stage = LINK_KEPT_LINKED;
    l->s.device_code[0] = l->s.approval[0] = 0;
    if (!keep(l)) {
        l->s = was;     /* asking the same again is safe */
        later(l);
        return;
    }
    /* the question's Bricks must not be left in the list; after a sign-in the same list stays as it
     * is, so that a swipe over it still counts */
    if (newly) {
        l->b.front = 0;
        l->v.n = 255;
    }
    if (!read_seats(l, o) && newly) show_bricks(l);
    l->phase = ON;
    l->conn++;
    l->deadline = 0;
    l->tries = 0;
    l->starting = l->checking = false;
    l->v.linked = l->v.online = true;
    l->v.update = false;
    l->v.stage = LINKV_NONE;
    l->v.code[0] = l->v.url[0] = 0;
    l->device_code[0] = l->approval[0] = 0;
    if (newly) l->v.linked_rev++;
    note(l, newly ? "linked" : "signed in");
}

/* What the question shows, in one number: the same approval may come with other words. */
static uint32_t shown_question(const linkview_t *v)
{
    uint32_t h = 2166136261u;
#define MIX(byte) (h = (h ^ (uint8_t)(byte)) * 16777619u)
    for (const char *p = v->owner; *p; p++) MIX(*p);
    MIX(0), MIX(v->n), MIX(v->more);
    for (int i = 0; i < v->n; i++) {
        for (const char *p = v->brick[i].name; *p; p++) MIX(*p);
        MIX(0), MIX(v->brick[i].color);
    }
#undef MIX
    return h;
}

static void on_confirm(link_t *l, const cJSON *o)
{
    if (l->phase != WATCHING && l->phase != AGAIN) return;
    char approval[LINK_TEXT_ROOM];
    if (!token(o, "approval", approval, sizeof approval)) return;
    const cJSON *bricks = cJSON_GetObjectItemCaseSensitive(o, "bricks");
    if (!cJSON_IsArray(bricks)) return;
    const uint32_t before = shown_question(&l->v);
    shown_name(o, "owner", l->v.owner);
    l->v.n = 0;
    int more = (int)number(o, "more", 0, 0, 255);
    const cJSON *s;
    cJSON_ArrayForEach(s, bricks)
    {
        if (!cJSON_IsObject(s)) continue;
        if (l->v.n >= LINK_MAX_SEATS) {
            more++;
            continue;
        }
        shown_name(s, "name", l->v.brick[l->v.n].name);
        l->v.brick[l->v.n].color = color_of(s);
        l->v.n++;
    }
    l->v.more = (uint8_t)(more > 255 ? 255 : more);
    const uint32_t shown = shown_question(&l->v);
    l->deadline = 0;
    bool taken_back = false;
    if (l->s.stage == LINK_KEPT_ANSWERING) {
        /* cut off after Link was pressed: the same answer again, if it is still the same question,
         * read the same way */
        if (!strcmp(approval, l->s.approval) && shown == l->s.shown) {
            say_answer(l, true, l->s.device_code, l->s.approval);
            return;
        }
        const link_secrets_t was = l->s;
        l->s.stage = LINK_KEPT_NONE;        /* it changed: the person is asked again */
        memcpy(l->device_code, l->s.device_code, sizeof l->device_code);
        if (l->expires_at <= l->now) l->expires_at = l->now + 600000;       /* not known after a restart */
        if (!keep(l)) {
            l->s = was;     /* asked about again on the next connection */
            later(l);
            return;
        }
        taken_back = true;
    }
    const bool other = strcmp(approval, l->approval) != 0;
    memcpy(l->approval, approval, sizeof approval);
    if (other || taken_back || shown != before) l->v.confirm_rev = next_rev(l->v.confirm_rev);
    l->v.bricks_rev = next_rev(l->v.bricks_rev);
    l->phase = WATCHING;
    l->v.stage = LINKV_CONFIRM;
}

static void on_pairing(link_t *l, const cJSON *o)
{
    if (l->phase != STARTING) return;
    const cJSON *code = cJSON_GetObjectItemCaseSensitive(o, "code");
    const cJSON *url = cJSON_GetObjectItemCaseSensitive(o, "link");
    char device[LINK_ID_ROOM];
    if (!token(o, "deviceCode", device, sizeof device) || !cJSON_IsString(code) || !cJSON_IsString(url)
        || strlen(code->valuestring) != 6 || strspn(code->valuestring, "0123456789") != 6
        || !url->valuestring[0] || strlen(url->valuestring) >= LINK_URL_ROOM)
        return;
    memcpy(l->device_code, device, sizeof l->device_code);
    memcpy(l->v.code, code->valuestring, 7);
    memcpy(l->v.url, url->valuestring, strlen(url->valuestring) + 1);
    l->expires_at = l->now + (int64_t)(number(o, "expiresIn", 600, 10, 3600) * 1000);
    l->phase = WATCHING;
    l->deadline = 0;
    l->tries = 0;
    l->v.update = false;
    l->v.stage = LINKV_CODE;
}

static void on_pairing_state(link_t *l, const cJSON *o)
{
    const cJSON *state = cJSON_GetObjectItemCaseSensitive(o, "state");
    if (!cJSON_IsString(state)) return;
    const bool answered = l->s.stage == LINK_KEPT_ANSWERING;
    const bool made = !strcmp(state->valuestring, "linked");
    if (made && answered && (l->phase == AGAIN || l->phase == ANSWERED || l->phase == WATCHING)) {
        /* a challenge follows: sign in with what was kept, and do not send the answer again */
        l->checking = true;
        l->phase = HELLO;
        l->resend_at = 0;
        l->deadline = l->now + LINK_REPLY_MS;
        return;
    }
    if (l->phase != AGAIN) return;
    l->deadline = 0;
    if (!strcmp(state->valuestring, "show_code") || !strcmp(state->valuestring, "confirm")) {
        l->phase = WATCHING;
        if (!answered && !strcmp(state->valuestring, "show_code")) l->v.stage = LINKV_CODE;
    } else if (answered) {
        check_by_signing_in(l);     /* "ended", which it may also say after linking */
    } else {
        refused(l);
    }
}

/* a challenge may come at any time and replaces the one before: answer it with what we were doing */
static void on_challenge(link_t *l, const char *challenge)
{
    if (l->s.stage == LINK_KEPT_LINKED || l->checking) {
        if (l->phase == HELLO || l->phase == SIGNING || l->phase == ON) say_signin(l, challenge);
    } else if (l->phase == STARTING) {
        say_start(l, challenge);
    } else if (l->phase == HELLO) {
        if (l->s.stage == LINK_KEPT_ANSWERING) say_again(l, l->s.device_code);
        else if (l->device_code[0]) say_again(l, l->device_code);
        else if (l->starting) say_start(l, challenge);
        else hang_up(l);
    }
}

void link_message(link_t *l, const char *text, size_t len)
{
    if (l->phase == OFF || !len || len > LINK_MSG_MAX || too_deep(text, len)) return;
    cJSON *o = cJSON_ParseWithLength(text, len);
    const cJSON *t = cJSON_IsObject(o) ? cJSON_GetObjectItemCaseSensitive(o, "t") : NULL;
    const char *kind = cJSON_IsString(t) ? t->valuestring : "";
    char challenge[LINK_TEXT_ROOM];

    if (!strcmp(kind, "challenge")) {
        if (token(o, "challenge", challenge, sizeof challenge)) on_challenge(l, challenge);
    } else if (!strcmp(kind, "pairing")) {
        on_pairing(l, o);
    } else if (!strcmp(kind, "confirm")) {
        on_confirm(l, o);
    } else if (!strcmp(kind, "pairing_state")) {
        on_pairing_state(l, o);
    } else if (!strcmp(kind, "linked")) {
        on_linked(l, o);
    } else if (!strcmp(kind, "bricks")) {
        if (l->phase == ON) read_seats(l, o);
    } else if (!strcmp(kind, "ended")) {
        if (l->s.stage == LINK_KEPT_ANSWERING && !l->checking) check_by_signing_in(l);
        else if (l->s.stage == LINK_KEPT_NONE && (l->phase == WATCHING || l->phase == ANSWERED || l->phase == AGAIN
                                                  || l->phase == STARTING)) refused(l);
    } else if (!strcmp(kind, "refused") || !strcmp(kind, "unlinked")) {
        refused(l);
    } else if (!strcmp(kind, "busy")) {
        /* the same again after the wait, on this connection; never less than 3 s, it counts our messages */
        if (l->phase == HELLO || l->phase == STARTING || l->phase == ANSWERED || l->phase == AGAIN || l->phase == SIGNING) {
            l->resend_at = l->now + (int64_t)(number(o, "retryIn", 30, 3, 3600) * 1000);
            l->deadline = 0;
            note(l, "the gateway is busy");
        }
    } else if (!strcmp(kind, "turn_go") || !strcmp(kind, "turn_no") || !strcmp(kind, "turn_state")
               || !strcmp(kind, "answer") || !strcmp(kind, "sound") || !strcmp(kind, "sound_end")) {
        if (l->phase == ON && l->talk) talk_message(l->talk, kind, o);
    } else if (!strcmp(kind, "update")) {
        if (l->phase == SIGNING || l->phase == STARTING) {
            l->v.update = true;
            later(l);
            note(l, "an update is needed");
        }
    }
    cJSON_Delete(o);
}

/* ---------------------------------------------------------------- the connection */

void link_opened(link_t *l)
{
    if (l->phase == OPENING) say_hello(l);
}

void link_closed(link_t *l)
{
    if (l->phase == OFF) return;
    const int64_t told = l->resend_at;
    l->phase = OFF;     /* already closed: nothing to hang up */
    note(l, "the connection closed");
    later(l);
    if (l->retry_at < told) l->retry_at = told;     /* asked to wait: a drop does not shorten it */
}

/* is there anything to connect for? */
static bool wanted(const link_t *l)
{
    return l->s.stage != LINK_KEPT_NONE || l->starting || l->device_code[0];
}

void link_tick(link_t *l, int64_t now_ms, bool can_connect, bool has_address)
{
    l->now = now_ms;
    if (l->talk) talk_tick(l->talk, now_ms, l->phase == ON, l->conn);
    if (l->front_at && now_ms >= l->front_at) keep_front(l);
    if ((l->wipe_due || l->bricks_due) && now_ms >= l->store_at) {
        l->store_at = now_ms + LINK_KEEP_AGAIN_MS;
        if (l->wipe_due) {
            l->wipe_due = !l->io.wipe(l->io.ctx);
            if (!l->wipe_due) l->old_kept = false;
            /* still not wiped, and the empty record has yet to go over the old one */
            else if (l->old_kept && l->s.stage == LINK_KEPT_NONE) l->old_kept = !l->io.keep_secrets(l->io.ctx, &l->s);
        } else {
            keep_bricks(l);
        }
    }
    say_gone(l);
    const bool can = can_connect && has_address;
    if (can && !l->can) {       /* woken, or back on Wi-Fi: try at once */
        l->retry_at = 0;
        l->tries = 0;
    }
    l->can = can;

    if (!has_address && l->starting) l->v.stage = LINKV_NOT_READY;
    if (l->device_code[0] && l->s.stage == LINK_KEPT_NONE && now_ms >= l->expires_at) {
        refused(l);     /* the ten minutes are over */
        return;
    }
    if (!can || !wanted(l)) {
        hang_up(l);
        return;
    }
    if (l->phase == OFF) {
        if (now_ms < l->retry_at) return;
        l->phase = OPENING;
        l->deadline = now_ms + LINK_REPLY_MS;
        if (!l->io.open(l->io.ctx)) {
            l->phase = OFF;
            later(l);
        }
    } else if (l->resend_at) {
        if (now_ms >= l->resend_at) send_sent(l);
    } else if (l->deadline && now_ms >= l->deadline) {
        note(l, "no answer");
        later(l);
    }
}

/* ---------------------------------------------------------------- spoken turns */

static bool talk_text(void *ctx, const char *text, size_t len)
{
    link_t *l = ctx;
    if (l->phase != ON) return false;
    if (l->io.send(l->io.ctx, text, len)) return true;
    later(l);
    return false;
}

static bool talk_sound(void *ctx, const uint8_t *data, size_t len)
{
    link_t *l = ctx;
    if (l->phase != ON || !l->io.send_binary) return false;
    if (l->io.send_binary(l->io.ctx, data, len)) return true;
    later(l);
    return false;
}

static void talk_note(void *ctx, const char *words) { note(ctx, words); }

static void talk_unready(void *ctx)
{
    link_t *l = ctx;
    if (l->io.unready) l->io.unready(l->io.ctx);
}

static void talk_release(void *ctx, uint8_t *rec)
{
    link_t *l = ctx;
    if (l->io.release) l->io.release(l->io.ctx, rec);
}

void link_set_talk(link_t *l, talk_t *t, uint8_t *sound, size_t cap)
{
    const talk_io_t io = { .ctx = l, .send_text = talk_text, .send_binary = talk_sound, .note = talk_note,
                           .release = talk_release, .unready = talk_unready, .rng = l->io.rng, .rng_ctx = l->io.rng_ctx };
    talk_init(t, &io, sound, cap);
    l->talk = t;
}

void link_talk(link_t *l, uint8_t *rec, size_t len, unsigned seconds)
{
    if (!l->talk) {
        memset(rec, 0, len);
        if (l->io.release) l->io.release(l->io.ctx, rec);
        return;
    }
    const bool linked = l->s.stage == LINK_KEPT_LINKED && l->b.front < l->b.n;
    talk_begin(l->talk, linked ? l->b.brick[l->b.front].seat : "", rec, len, seconds, l->phase == ON, l->conn,
               l->now);
}

void link_binary(link_t *l, const uint8_t *data, size_t len)
{
    if (l->phase == ON && l->talk && len && len <= LINK_MSG_MAX) talk_binary(l->talk, data, len);
}

/* ---------------------------------------------------------------- the screens */

void link_request(link_t *l, unsigned requests, unsigned front)
{
    if (requests & LINKREQ_UNLINK) {
        hang_up(l);
        forget(l);
        l->unlinking = true;
        if (l->old_kept) note(l, "unlinking: not saved yet");
        say_gone(l);
    }
    const unsigned seen = requests >> 8;   /* 0: not said */
    if ((requests & LINKREQ_FRONT) && seen && seen != l->v.bricks_rev) {
        note(l, "the list changed: the swipe is dropped");
    } else if ((requests & LINKREQ_FRONT) && l->s.stage == LINK_KEPT_LINKED && front < l->b.n && front != l->b.front) {
        l->b.front = (uint8_t)front;
        l->v.front = (uint8_t)front;
        l->front_at = l->now + LINK_FRONT_WAIT_MS;     /* not now: the new one is still sliding in */
    }
    /* No comes with the leaving it causes: the gateway is told first, while the question is still here */
    if ((requests & LINKREQ_NO) && l->v.stage == LINKV_CONFIRM && l->device_code[0]
        && (!seen || seen == l->v.confirm_rev)) {
        if (l->phase == WATCHING) say_answer(l, false, l->device_code, l->approval);
        hang_up(l);
        forget(l);
    }
    if ((requests & LINKREQ_CANCEL) && l->s.stage != LINK_KEPT_LINKED) {
        /* left the screen: nothing was linked, unless Link was already pressed, which goes on */
        if (l->s.stage == LINK_KEPT_NONE && (l->starting || l->device_code[0])) {
            hang_up(l);
            forget(l);
        }
        l->v.stage = LINKV_NONE;
    }
    if ((requests & LINKREQ_BEGIN) && l->s.stage == LINK_KEPT_NONE) {
        hang_up(l);
        forget(l);
        l->starting = true;
        l->tries = 0;
        l->retry_at = 0;
        l->v.stage = LINKV_STARTING;
    }
    if (l->v.stage == LINKV_CONFIRM && l->device_code[0]) {
        /* pressed while reconnecting: it is kept, and sent when the same question comes again */
        const bool there = l->phase == WATCHING;
        if ((requests & LINKREQ_YES) && seen && seen != l->v.confirm_rev) {
            note(l, "the question changed: asked again");
        } else if (requests & LINKREQ_YES) {
            l->s.stage = LINK_KEPT_ANSWERING;
            memcpy(l->s.device_code, l->device_code, sizeof l->s.device_code);
            memcpy(l->s.approval, l->approval, sizeof l->s.approval);
            l->s.shown = shown_question(&l->v);
            /* kept before anything is sent, so that a cut leaves the same answer to repeat */
            if (!link_secret_make(l->s.secret, l->io.rng, l->io.rng_ctx) || !new_secret(l, l->s.next, l->s.secret)
                || !keep(l)) {
                l->s.stage = LINK_KEPT_NONE;
                return;
            }
            l->v.stage = LINKV_SENDING;
            if (there) say_answer(l, true, l->s.device_code, l->s.approval);
        }
    }
}

const linkview_t *link_view(const link_t *l) { return &l->v; }

void link_init(link_t *l, const link_io_t *io, const char *model, const char *firmware,
               const link_secrets_t *kept, const link_bricks_t *bricks, const char *front)
{
    memset(l, 0, sizeof *l);
    l->io = *io;
    snprintf(l->model, sizeof l->model, "%s", model);
    snprintf(l->firmware, sizeof l->firmware, "%s", firmware);
    l->s.version = l->b.version = LINK_KEPT_VERSION;
    if (kept && kept->version == LINK_KEPT_VERSION && kept->stage <= LINK_KEPT_LINKED && kept->key_len <= LINK_KEY_ROOM) {
        l->s = *kept;
        l->s.secret[LINK_SECRET_ROOM - 1] = l->s.next[LINK_SECRET_ROOM - 1] = 0;
        l->s.device_code[LINK_ID_ROOM - 1] = l->s.approval[LINK_TEXT_ROOM - 1] = 0;
    }
    if (l->s.stage == LINK_KEPT_LINKED && bricks && bricks->version == LINK_KEPT_VERSION && bricks->n <= LINK_MAX_SEATS
        && bricks->link == link_tag(&l->s)) {
        l->b = *bricks;
        for (int i = 0; i < LINK_MAX_SEATS; i++) l->b.brick[i].seat[LINK_ID_ROOM - 1] = l->b.brick[i].name[LINK_NAME_ROOM - 1] = 0;
        if (l->b.front >= l->b.n) l->b.front = 0;
    }
    if (front) snprintf(l->kept_front, sizeof l->kept_front, "%.*s", LINK_ID_ROOM - 1, front);
    for (int i = 0; l->kept_front[0] && i < l->b.n; i++)
        if (!strcmp(l->b.brick[i].seat, l->kept_front)) l->b.front = (uint8_t)i;
    l->v.linked = l->s.stage == LINK_KEPT_LINKED;
    l->v.stage = l->s.stage == LINK_KEPT_ANSWERING ? LINKV_SENDING : LINKV_NONE;
    show_bricks(l);
}
