#include "voice.h"

#include <string.h>

#include "opus.h"

#define SEGMENTS_MOST 255
#define PACKETS_PER_PAGE 50         /* a second */
#define PACKET_MOST 400             /* 160 kbit/s for 20 ms: far over what 24 kbit/s makes */
#define PAGE_HEAD 27
#define SERIAL 0x4b435242u          /* "BRCK": one stream in a file, so any number does */
#define FLAG_FIRST 0x02
#define FLAG_LAST 0x04

struct voice {
    uint8_t *out;
    size_t cap, len;
    uint32_t page_no, samples, frames;
    int skip;                       /* the encoder's look-ahead, in samples at 16 kHz */
    bool full;
    int16_t frame[VOICE_FRAME];
    int held;                       /* samples waiting in frame */
    uint8_t page[VOICE_PAGE_MOST];
    uint8_t segment[SEGMENTS_MOST];
    int bytes, segments, packets;   /* of the page being filled */
    OpusEncoder *enc;               /* follows this struct */
};

#define STATE_ALIGN 16
#define HEAD_SIZE ((sizeof(struct voice) + STATE_ALIGN - 1) / STATE_ALIGN * STATE_ALIGN)

size_t voice_size(void)
{
    const int enc = opus_encoder_get_size(1);
    return enc > 0 ? HEAD_SIZE + (size_t)enc : 0;
}

static uint32_t crc(const uint8_t *p, size_t n, uint32_t c)
{
    while (n--) {
        c ^= (uint32_t)*p++ << 24;
        for (int i = 0; i < 8; i++) c = c << 1 ^ (c & 0x80000000u ? 0x04c11db7u : 0);
    }
    return c;
}

static void put_le(uint8_t *p, uint64_t v, int n)
{
    for (int i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8 * i));
}

/* Writes the page being filled. The room for it was kept when its packets were taken. */
static void page_out(voice_t *v, uint8_t flags, uint64_t granule)
{
    uint8_t *p = v->out + v->len;
    const size_t head = PAGE_HEAD + (size_t)v->segments;
    memcpy(p, "OggS", 4);
    p[4] = 0;
    p[5] = flags;
    put_le(p + 6, granule, 8);
    put_le(p + 14, SERIAL, 4);
    put_le(p + 18, v->page_no++, 4);
    put_le(p + 22, 0, 4);
    p[26] = (uint8_t)v->segments;
    memcpy(p + PAGE_HEAD, v->segment, (size_t)v->segments);
    memcpy(p + head, v->page, (size_t)v->bytes);
    put_le(p + 22, crc(p, head + (size_t)v->bytes, 0), 4);
    v->len += head + (size_t)v->bytes;
    v->bytes = v->segments = v->packets = 0;
}

/* Bytes the page being filled will take once written, with one more packet of n bytes. */
static size_t page_size(const voice_t *v, int n)
{
    return PAGE_HEAD + (size_t)(v->segments + n / 255 + 1) + (size_t)(v->bytes + n);
}

static void packet_in(voice_t *v, const uint8_t *data, int n)
{
    memcpy(v->page + v->bytes, data, (size_t)n);
    v->bytes += n;
    int left = n;
    for (; left >= 255; left -= 255) v->segment[v->segments++] = 255;
    v->segment[v->segments++] = (uint8_t)left;
    v->packets++;
}

/* Where the decoded sound stands after the frames so far, counted as Opus counts, at 48 kHz. */
static uint64_t granule(const voice_t *v) { return (uint64_t)v->frames * VOICE_FRAME * 3; }

static bool frame_in(voice_t *v)
{
    uint8_t packet[PACKET_MOST];
    const int n = opus_encode(v->enc, v->frame, VOICE_FRAME, packet, sizeof packet);
    if (n <= 0) return false;
    /* a page is written once it is known not to be the last, so that the last one can say so */
    if (v->packets >= PACKETS_PER_PAGE || v->bytes + n > VOICE_PAGE_MOST
        || v->segments + n / 255 + 1 > SEGMENTS_MOST) {
        /* only when the page after it can take this packet: a file that could get no further page would
         * be left without the one marked last, so this page is kept to be that one */
        if (v->len + page_size(v, 0) - 1 + PAGE_HEAD + (size_t)(n / 255 + 1) + (size_t)n > v->cap) return false;
        page_out(v, 0, granule(v));
    }
    if (v->len + page_size(v, n) > v->cap) return false;
    packet_in(v, packet, n);
    v->frames++;
    return true;
}

voice_t *voice_begin(void *mem, uint8_t *out, size_t cap, int effort)
{
    if (!mem || !out || !voice_size()) return NULL;
    voice_t *v = mem;
    memset(v, 0, sizeof *v);
    v->enc = (OpusEncoder *)((uint8_t *)mem + HEAD_SIZE);
    v->out = out;
    v->cap = cap;
    if (opus_encoder_init(v->enc, VOICE_RATE, 1, OPUS_APPLICATION_VOIP) != OPUS_OK) return NULL;
    opus_encoder_ctl(v->enc, OPUS_SET_BITRATE(VOICE_BITRATE));
    opus_encoder_ctl(v->enc, OPUS_SET_COMPLEXITY(effort));
    opus_encoder_ctl(v->enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    opus_int32 ahead = 0;
    if (opus_encoder_ctl(v->enc, OPUS_GET_LOOKAHEAD(&ahead)) != OPUS_OK || ahead < 0) return NULL;
    v->skip = (int)ahead;

    uint8_t head[19] = "OpusHead";
    head[8] = 1;                                    /* version */
    head[9] = 1;                                    /* one channel */
    put_le(head + 10, (uint64_t)v->skip * 3, 2);    /* to drop from the start, at 48 kHz */
    put_le(head + 12, VOICE_RATE, 4);
    static const uint8_t tags[] = { 'O', 'p', 'u', 's', 'T', 'a', 'g', 's', 5, 0, 0, 0,
                                    'b', 'r', 'i', 'c', 'k', 0, 0, 0, 0 };
    if (cap < 2 * PAGE_HEAD + 2 + sizeof head + sizeof tags) return NULL;
    packet_in(v, head, sizeof head);
    page_out(v, FLAG_FIRST, 0);
    packet_in(v, tags, sizeof tags);
    page_out(v, 0, 0);
    return v;
}

bool voice_feed(voice_t *v, const int16_t *pcm, int n)
{
    while (n > 0 && !v->full) {
        const int take = n < VOICE_FRAME - v->held ? n : VOICE_FRAME - v->held;
        memcpy(v->frame + v->held, pcm, (size_t)take * sizeof *pcm);
        v->held += take;
        v->samples += (uint32_t)take;
        pcm += take;
        n -= take;
        if (v->held == VOICE_FRAME) {
            v->held = 0;
            if (!frame_in(v)) v->full = true;
        }
    }
    return !v->full;
}

size_t voice_end(voice_t *v)
{
    if (!v->samples) return 0;
    /* silence after the last sample, until the look-ahead has come out the other side */
    const uint32_t want = v->samples + (uint32_t)v->skip;
    while (!v->full && v->frames * VOICE_FRAME < want) {
        memset(v->frame + v->held, 0, (size_t)(VOICE_FRAME - v->held) * sizeof *v->frame);
        v->held = 0;
        if (!frame_in(v)) v->full = true;
    }
    if (!v->packets) return 0;
    /* the last page says where the sound ends, so the padding is cut off again */
    const uint64_t end = v->frames * VOICE_FRAME >= want ? (uint64_t)want * 3 : granule(v);
    page_out(v, FLAG_LAST, end);
    return v->len;
}

uint32_t voice_samples(const voice_t *v) { return v->samples; }
