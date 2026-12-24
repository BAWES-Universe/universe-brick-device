/*
 * The linking code as a program driven line by line, so that a script can put it in front of a real
 * gateway: it reads what happened and writes what the board would do, each answer ended by ".".
 * For a test server and a test account; keys and secrets live only in this run.
 *
 *   in:  tick <milliseconds> <can connect>    opened    closed    message <json>
 *        request <bits> <front>               restart   view
 *   out: open    close    send <json>    note <words>    view ...
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "link.h"

static link_secrets_t nv_s;
static char nv_front[LINK_ID_ROOM];
static link_bricks_t nv_b;
static bool has_s, has_b;
static link_t l;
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
    static char line[LINK_MSG_MAX + 64];
    FILE *random = fopen("/dev/urandom", "rb");
    if (!random) return 1;
    const link_io_t io = { .open = io_open, .close = io_close, .send = io_send, .keep_secrets = io_keep_secrets,
                           .keep_bricks = io_keep_bricks, .keep_front = io_keep_front, .wipe = io_wipe, .note = io_note, .rng = rng,
                           .rng_ctx = random };
    link_init(&l, &io, "Brick with a round screen", "0.6.0", NULL, NULL, NULL);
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
            link_init(&l, &io, "Brick with a round screen", "0.6.0", has_s ? &nv_s : NULL, has_b ? &nv_b : NULL, nv_front);
        }
        const linkview_t *v = link_view(&l);
        printf("view %d %d %d %d %d %s|%s|", v->stage, v->linked, v->online, v->n, v->lost_rev, v->code, v->owner);
        for (int i = 0; i < v->n; i++) printf("%s%s:%d", i ? "," : "", v->brick[i].name, v->brick[i].color);
        puts("\n.");
        fflush(stdout);
    }
    fclose(random);
    return 0;
}
