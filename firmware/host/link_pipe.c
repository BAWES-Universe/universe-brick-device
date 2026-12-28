/*
 * The linking code as a program driven line by line, so that a script can put it in front of a real
 * gateway: it reads what happened and writes what the board would do, each answer ended by ".".
 * For a test server and a test account; keys and secrets live only in this run.
 *
 *   in:  tick <milliseconds> <can connect>    opened    closed    message <json>
 *        request <bits> <front>               restart   view
 *        talk <file> <seconds>    binary <base64>    stoptalk    donetalk
 *   out: open    close    send <json>    binary <base64>    note <words>    view ...    talk ...
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mbedtls/base64.h"

#include "link.h"

static link_secrets_t nv_s;
static char nv_front[LINK_ID_ROOM];
static link_bricks_t nv_b;
static bool has_s, has_b;
static link_t l;
static talk_t talk;
static uint8_t answer_sound[512 * 1024];
static int64_t now;

static int rng(void *ctx, unsigned char *out, size_t n)
{
    FILE *f = ctx;
    return fread(out, 1, n, f) == n ? 0 : -1;
}

static bool io_open(void *ctx)
{
    (void)ctx;
    puts("open");
    return true;
}
static void io_close(void *ctx)
{
    (void)ctx;
    puts("close");
}
static bool io_send(void *ctx, const char *text, size_t len)
{
    (void)ctx;
    printf("send %.*s\n", (int)len, text);
    return true;
}
static bool io_send_binary(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    static unsigned char b[TALK_CHUNK * 2];
    size_t n = 0;
    if (mbedtls_base64_encode(b, sizeof b, &n, data, len)) return false;
    printf("binary %.*s\n", (int)n, b);
    return true;
}
static void io_release(void *ctx, uint8_t *rec)
{
    (void)ctx;
    free(rec);
}
static bool io_keep_secrets(void *ctx, const link_secrets_t *s)
{
    (void)ctx;
    nv_s = *s;
    has_s = true;
    return true;
}
static bool io_keep_bricks(void *ctx, const link_bricks_t *b)
{
    (void)ctx;
    nv_b = *b;
    has_b = true;
    return true;
}
static bool io_keep_front(void *ctx, const char seat[LINK_ID_ROOM])
{
    (void)ctx;
    memcpy(nv_front, seat, LINK_ID_ROOM);
    return true;
}
static bool io_wipe(void *ctx)
{
    (void)ctx;
    nv_front[0] = 0;
    has_s = has_b = false;
    return true;
}
static void io_note(void *ctx, const char *words)
{
    (void)ctx;
    printf("note %s\n", words);
}

int main(void)
{
    static char line[LINK_MSG_MAX * 2 + 64];       /* a frame of sound in base64 */
    FILE *random = fopen("/dev/urandom", "rb");
    if (!random) return 1;
    const link_io_t io = { .open = io_open, .close = io_close, .send = io_send, .send_binary = io_send_binary,
                           .release = io_release, .keep_secrets = io_keep_secrets,
                           .keep_bricks = io_keep_bricks, .keep_front = io_keep_front, .wipe = io_wipe, .note = io_note, .rng = rng,
                           .rng_ctx = random };
    link_init(&l, &io, "Brick with a round screen", "0.6.0", NULL, NULL, NULL);
    link_set_talk(&l, &talk, answer_sound, sizeof answer_sound);
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\n")] = 0;
        char *rest = strchr(line, ' ');
        if (rest) *rest++ = 0;
        else rest = line + strlen(line);
        if (!strcmp(line, "tick")) {
            char *can = NULL;
            now += strtol(rest, &can, 10);
            link_tick(&l, now, atoi(can) != 0, true);
        } else if (!strcmp(line, "opened")) {
            link_opened(&l);
        } else if (!strcmp(line, "closed")) {
            link_closed(&l);
        } else if (!strcmp(line, "message")) {
            link_message(&l, rest, strlen(rest));
        } else if (!strcmp(line, "request")) {
            char *front = NULL;
            const unsigned bits = (unsigned)strtoul(rest, &front, 10);
            link_request(&l, bits, (unsigned)strtoul(front, NULL, 10));
        } else if (!strcmp(line, "restart")) {
            talk_forget(&talk);     /* lets go of a recording it still has */
            link_init(&l, &io, "Brick with a round screen", "0.6.0", has_s ? &nv_s : NULL, has_b ? &nv_b : NULL, nv_front);
            link_set_talk(&l, &talk, answer_sound, sizeof answer_sound);
        } else if (!strcmp(line, "talk")) {
            char *space = strchr(rest, ' ');
            if (space) *space++ = 0;
            FILE *f = fopen(rest, "rb");
            uint8_t *rec = malloc(1 << 20);
            const size_t n = f && rec ? fread(rec, 1, 1 << 20, f) : 0;
            if (f) fclose(f);
            if (n) link_talk(&l, rec, n, (unsigned)strtoul(space ? space : "1", NULL, 10));
            else free(rec);
        } else if (!strcmp(line, "binary")) {
            static unsigned char b[LINK_MSG_MAX + 4];
            size_t n = 0;
            if (!mbedtls_base64_decode(b, sizeof b, &n, (const unsigned char *)rest, strlen(rest))) link_binary(&l, b, n);
        } else if (!strcmp(line, "stoptalk")) {
            talk_stop(&talk);
        } else if (!strcmp(line, "donetalk")) {
            talk_done(&talk);
        }
        const linkview_t *v = link_view(&l);
        printf("view %d %d %d %d %d %s|%s|", v->stage, v->linked, v->online, v->n, v->lost_rev, v->code, v->owner);
        for (int i = 0; i < v->n; i++) printf("%s%s:%d", i ? "," : "", v->brick[i].name, v->brick[i].color);
        puts("");
        while (talk_pump(&talk)) {}
        const talkview_t *t = talk_view(&talk);
        char sha[LINK_DIGEST_ROOM] = "-";
        if (t->sound_ready) link_digest_bytes(answer_sound, t->sound_len, sha);
        printf("talk %d %d %d %s %s\n.\n", t->stage, t->reason, t->sound_ready, sha, t->caption);
        fflush(stdout);
    }
    fclose(random);
    return 0;
}
