#include "pack.h"

#include <string.h>

uint32_t pack_crc32(uint32_t crc, const void *data, uint32_t len)
{
    static const uint32_t NIBBLE[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
    };
    const uint8_t *d = data;
    crc = ~crc;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= d[i];
        crc = (crc >> 4) ^ NIBBLE[crc & 15];
        crc = (crc >> 4) ^ NIBBLE[crc & 15];
    }
    return ~crc;
}

static uint32_t u32(const uint8_t *b)
{
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

bool pack_open(pack_t *p, pack_read_t read, void *ctx, uint32_t room)
{
    memset(p, 0, sizeof *p);
    p->read = read;
    p->ctx = ctx;

    uint8_t head[PACK_HEADER];
    if (room < PACK_HEADER || !read(ctx, 0, head, sizeof head)) return false;
    if (memcmp(head, "BRSG", 4) || head[4] != PACK_VERSION || head[5] != 0) return false;
    const uint32_t count = (uint32_t)head[6] | (uint32_t)head[7] << 8;
    const uint32_t size = u32(head + 8), table_crc = u32(head + 12);
    if (count < 1 || count > PACK_MAX_SONGS) return false;
    const uint32_t first = PACK_HEADER + count * PACK_ENTRY;
    if (size > room || size < first) return false;

    uint32_t crc = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint8_t e[PACK_ENTRY];
        if (!read(ctx, PACK_HEADER + i * PACK_ENTRY, e, sizeof e)) return false;
        crc = pack_crc32(crc, e, sizeof e);
    }
    if (crc != table_crc) return false;

    const uint32_t end = size < PACK_LIMIT ? size : PACK_LIMIT;
    uint32_t free_from = first;
    for (uint32_t i = 0; i < count; i++) {
        uint8_t e[PACK_ENTRY];
        if (!read(ctx, PACK_HEADER + i * PACK_ENTRY, e, sizeof e)) return false;
        const uint32_t at = u32(e + PACK_TITLE), length = u32(e + PACK_TITLE + 4);
        /* inside the pack, after the table and after the song before it */
        if (length == 0 || at < free_from || at > end || length > end - at) {
            p->dropped++;
            continue;
        }
        free_from = at + length;
        pack_song_t *s = &p->song[p->count++];
        int n = 0;
        for (int k = 0; k < PACK_TITLE - 1 && e[k]; k++)
            if (e[k] >= 32 && e[k] < 127) s->title[n++] = (char)e[k];   /* the font has plain letters only */
        s->title[n] = 0;
        s->at = at;
        s->length = length;
        s->seconds = u32(e + PACK_TITLE + 8);
        s->crc = u32(e + PACK_TITLE + 12);
    }
    return p->count > 0;
}

/* ------------------------------------------------------------ as a library for the player */

static const char *title(void *ctx, int i)
{
    pack_t *p = ctx;
    return i >= 0 && i < p->count ? p->song[i].title : "";
}

static void open_song(void *ctx, int i)
{
    pack_t *p = ctx;
    p->now = i >= 0 && i < p->count ? i : 0;
    p->done = 0;
    p->crc = 0;
}

/* One piece of the song at a time, so checking a long one never holds anything up. */
static int check(void *ctx)
{
    pack_t *p = ctx;
    const pack_song_t *s = &p->song[p->now];
    if (p->sound[p->now]) return 1;
    uint32_t n = s->length - p->done;
    if (n > PACK_CHUNK) n = PACK_CHUNK;
    if (!p->read(p->ctx, s->at + p->done, p->chunk, n)) return -1;
    p->crc = pack_crc32(p->crc, p->chunk, n);
    p->done += n;
    if (p->done < s->length) return 0;
    if (p->crc != s->crc) return -1;
    p->sound[p->now] = 1;
    p->done = 0;
    return 1;
}

static int read_song(void *ctx, void *dst, int cap)
{
    pack_t *p = ctx;
    const pack_song_t *s = &p->song[p->now];
    uint32_t n = s->length - p->done;
    if (cap <= 0) return 0;
    if (n > (uint32_t)cap) n = (uint32_t)cap;
    if (n > PACK_CHUNK) n = PACK_CHUNK;
    if (n == 0) return 0;
    if (!p->read(p->ctx, s->at + p->done, dst, n)) return -1;
    p->done += n;
    return (int)n;
}

library_t pack_library(pack_t *p)
{
    return (library_t){ .count = p->count, .ctx = p, .title = title, .open = open_song, .check = check, .read = read_song };
}
