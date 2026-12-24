#include "player.h"

#include <math.h>
#include <string.h>

#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "minimp3.h"
#include "sound.h"

#define IN_SIZE 8192            /* compressed bytes waiting to be decoded */
#define IN_LOW 4096             /* refilled below this; the largest frame is well under it */
#define OUT_SIZE 4096           /* one frame after a change of rate, the largest case */
#define JUNK_LIMIT 65536        /* this much without a single sample: not a song */

typedef enum { ST_WAIT, ST_CHECK, ST_PLAY, ST_DONE, ST_BAD } state_t;

struct player {
    library_t lib;
    player_log_t log;
    int rate;

    uint32_t song;              /* the selection being served; see sound_song() */
    int track, direction;
    state_t state;
    int failed_in_row;
    uint8_t bad[256];

    int have, used;             /* in[used..have) is still to be decoded */
    bool at_end, first;
    uint32_t skip, junk, made;

    int in_hz;
    float x[4], t;              /* the last four samples and the place between them, for changing rate */

    mp3dec_t dec;
    uint8_t in[IN_SIZE];
    int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    int16_t out[OUT_SIZE];
    /* the decoder's working memory follows */
};

static size_t scratch_at(void)
{
    return (sizeof(struct player) + 15) & ~(size_t)15;
}

size_t player_size(void)
{
    return scratch_at() + mp3dec_scratch_size();
}

player_t *player_init(void *mem, const library_t *lib, int rate, player_log_t log)
{
    player_t *p = mem;
    memset(p, 0, player_size());
    p->lib = *lib;
    p->log = log;
    p->rate = rate;
    p->song = UINT32_MAX;
    p->direction = 1;
    mp3dec_set_scratch((uint8_t *)mem + scratch_at());
    return p;
}

/* The song cannot be played: say so once and move past it, or stop if none can. */
static void fail(player_t *p, const char *why)
{
    p->state = ST_BAD;
    if (!p->bad[p->track]) {
        p->bad[p->track] = 1;
        if (p->log) p->log(p->track, why);
    }
    if (++p->failed_in_row >= p->lib.count) {
        p->failed_in_row = 0;
        music_pause();
        return;
    }
    sound_stream_skip(p->song, p->direction);
}

static void start_song(player_t *p)
{
    p->lib.open(p->lib.ctx, p->track);
    mp3dec_init(&p->dec);
    p->have = p->used = 0;
    p->at_end = false;
    p->first = true;
    p->skip = p->junk = p->made = 0;
    p->in_hz = 0;
}

static int16_t clip16(float v)
{
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : lrintf(v));
}

/* One decoded frame to the mixer's rate, one channel. Returns the number of samples in out. */
static int convert(player_t *p, int samples, int channels, int hz)
{
    if (hz != p->in_hz) {
        p->in_hz = hz;
        p->x[0] = p->x[1] = p->x[2] = p->x[3] = 0;
        p->t = 0;
    }
    const float step = (float)hz / (float)p->rate;
    int n = 0;
    for (int i = 0; i < samples; i++) {
        const int mono = channels == 2 ? (p->pcm[2 * i] + p->pcm[2 * i + 1]) / 2 : p->pcm[i];
        if (hz == p->rate) {
            p->out[n++] = (int16_t)mono;
            continue;
        }
        float *x = p->x;
        x[0] = x[1], x[1] = x[2], x[2] = x[3], x[3] = (float)mono;
        while (p->t < 1 && n < OUT_SIZE) {      /* a smooth curve through the four samples */
            const float c1 = .5f * (x[2] - x[0]), c2 = x[0] - 2.5f * x[1] + 2 * x[2] - .5f * x[3],
                        c3 = .5f * (x[3] - x[0]) + 1.5f * (x[1] - x[2]);
            p->out[n++] = clip16(((c3 * p->t + c2) * p->t + c1) * p->t + x[1]);
            p->t += step;
        }
        p->t -= 1;
    }
    return n;
}

static player_work_t finish(player_t *p)
{
    if (!p->made) {
        fail(p, "has no sound in it");
        return PLAYER_READING;
    }
    sound_stream_end(p->song);
    p->state = ST_DONE;
    return PLAYER_READING;
}

static player_work_t play(player_t *p)
{
    if (sound_stream_room(p->song) < OUT_SIZE) return PLAYER_IDLE;

    if (!p->at_end && p->have - p->used < IN_LOW) {
        memmove(p->in, p->in + p->used, (size_t)(p->have - p->used));
        p->have -= p->used;
        p->used = 0;
        const int got = p->lib.read(p->lib.ctx, p->in + p->have, IN_SIZE - p->have);
        if (got < 0 || got > IN_SIZE - p->have) {
            fail(p, "could not be read");
            return PLAYER_READING;
        }
        if (got == 0) p->at_end = true;
        p->have += got;
        if (!p->at_end && p->have < IN_LOW) return PLAYER_READING;
    }

    const uint8_t *at = p->in + p->used;
    int left = p->have - p->used;

    /* A tag at the front (with its cover picture) is stepped over, not searched for sound. */
    if (p->first) {
        p->first = false;
        if (left >= 10 && !memcmp(at, "ID3", 3))
            p->skip = 10 + ((uint32_t)(at[6] & 127) << 21 | (uint32_t)(at[7] & 127) << 14
                            | (uint32_t)(at[8] & 127) << 7 | (uint32_t)(at[9] & 127))
                      + ((at[5] & 0x10) ? 10 : 0);
    }
    if (p->skip) {
        const int n = p->skip < (uint32_t)left ? (int)p->skip : left;
        p->skip -= (uint32_t)n;
        p->used += n;
        if (p->at_end && p->used == p->have) return finish(p);
        return PLAYER_READING;
    }
    if (left == 0) return p->at_end ? finish(p) : PLAYER_READING;

    mp3dec_frame_info_t info = { 0 };
    const int samples = mp3dec_decode_frame(&p->dec, at, left, p->pcm, &info);
    int eaten = info.frame_bytes;
    if (eaten < 0 || eaten > left) eaten = left;
    p->used += eaten;

    if (samples <= 0 || info.hz < 8000 || info.hz > 48000 || info.channels < 1 || info.channels > 2) {
        if (eaten == 0) {
            if (p->at_end) return finish(p);
            if (left >= IN_LOW) p->used++, eaten = 1;   /* never sit on the same bytes */
        }
        p->junk += (uint32_t)eaten;
        if (p->junk > JUNK_LIMIT) fail(p, "is not an MP3 this player understands");
        return PLAYER_READING;
    }
    p->junk = 0;
    p->failed_in_row = 0;
    const int n = convert(p, samples, info.channels, info.hz);
    p->made += (uint32_t)n;
    sound_stream_write(p->song, p->out, n);
    return PLAYER_DECODED;
}

player_work_t player_step(player_t *p)
{
    if (p->lib.count <= 0) return PLAYER_IDLE;

    const uint32_t sel = sound_song();
    if (sel != p->song) {
        const int was = p->track;
        p->song = sel;
        p->track = (int)(sel & 0xff) % p->lib.count;
        /* one back from the last one: the person is going backwards, so skip backwards too */
        p->direction = p->lib.count > 2 && p->track == (was + p->lib.count - 1) % p->lib.count ? -1 : 1;
        p->state = ST_WAIT;
    }
    if (!music_playing()) return PLAYER_IDLE;

    switch (p->state) {
    case ST_WAIT:
        if (sound_stream_room(p->song) < 0) return PLAYER_IDLE;    /* the last song is still leaving */
        start_song(p);
        p->state = ST_CHECK;
        return PLAYER_READING;
    case ST_CHECK: {
        const int ok = p->lib.check(p->lib.ctx);
        if (ok == 0) return PLAYER_CHECKING;
        if (ok < 0) fail(p, "did not pass its check");
        else {
            p->lib.open(p->lib.ctx, p->track);
            p->state = ST_PLAY;
        }
        return PLAYER_READING;
    }
    case ST_PLAY:
        return play(p);
    case ST_DONE:
        if (sound_stream_done(p->song)) sound_stream_skip(p->song, 1);
        return PLAYER_IDLE;
    default:    /* ST_BAD: play was pressed on a song already known to be unusable */
        fail(p, "");
        return PLAYER_IDLE;
    }
}
