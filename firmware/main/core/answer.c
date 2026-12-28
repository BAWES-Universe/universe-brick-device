#include "answer.h"

#include <string.h>

#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "minimp3.h"
#include "resample.h"
#include "sound.h"

#define OUT_SIZE 8192           /* one frame at the mixer's rate: 1152 samples at 8 kHz make under this */

struct answer {
    const uint8_t *mp3;
    size_t len, used;
    int rate;
    uint32_t made, total;       /* samples handed to the voice, and how many there should be */
    bool over;
    resample_t change;
    mp3dec_t dec;
    int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    int16_t out[OUT_SIZE];
    /* the decoder's working memory follows */
};

static size_t scratch_at(void) { return (sizeof(struct answer) + 15) & ~(size_t)15; }

size_t answer_size(void) { return scratch_at() + mp3dec_scratch_size(); }

answer_t *answer_begin(void *mem, const uint8_t *mp3, size_t len, int rate)
{
    if (!mem || !mp3 || !len || rate < 8000 || len > (1u << 30)) return NULL;
    if (!sound_say_begin()) return NULL;
    answer_t *a = mem;
    memset(a, 0, answer_size());
    a->mp3 = mp3;
    a->len = len;
    a->rate = rate;
    mp3dec_init(&a->dec);
    return a;
}

static void over(answer_t *a)
{
    a->over = true;
    sound_say_end();
}

bool answer_step(answer_t *a)
{
    while (!a->over && sound_say_room() >= OUT_SIZE) {
        if (a->used >= a->len) {
            over(a);
            break;
        }
        mp3dec_frame_info_t info = { 0 };
        const int left = (int)(a->len - a->used);
        const int samples = mp3dec_decode_frame_in((uint8_t *)a + scratch_at(), &a->dec, a->mp3 + a->used, left,
                                                   a->pcm, &info);
        if (info.frame_bytes <= 0 || info.frame_bytes > left) {
            over(a);            /* what is left is no frame */
            break;
        }
        a->used += (size_t)info.frame_bytes;
        if (samples <= 0 || info.hz < 8000 || info.hz > 48000 || info.channels < 1 || info.channels > 2) continue;
        if (!a->total && info.bitrate_kbps > 0)
            a->total = (uint32_t)((uint64_t)a->len * 8 * (uint64_t)a->rate / ((uint64_t)info.bitrate_kbps * 1000));
        const int n = resample(&a->change, a->pcm, samples, info.channels, info.hz, a->rate, a->out, OUT_SIZE);
        a->made += (uint32_t)n;
        sound_say_write(a->out, n);
    }
    return !a->over;
}

unsigned answer_progress(const answer_t *a)
{
    if (!a->total) return 0;
    const uint32_t waiting = sound_say_left(), heard = a->made > waiting ? a->made - waiting : 0;
    const uint64_t far = (uint64_t)heard * 1000 / a->total;
    return far > 1000 ? 1000 : (unsigned)far;
}
