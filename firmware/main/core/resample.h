/* One decoded MP3 frame to the mixer's rate and one channel. Used by the songs and the answer's voice. */
#pragma once

#include <math.h>
#include <stdint.h>

typedef struct {
    int in_hz;
    float x[4], t;              /* the last four samples and the place between them */
} resample_t;

static inline int16_t resample_clip(float v)
{
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : lrintf(v));
}

/* samples frames of pcm (1 or 2 channels at hz) to out at rate. Returns how many went into out. */
static inline int resample(resample_t *r, const int16_t *pcm, int samples, int channels, int hz, int rate,
                           int16_t *out, int most)
{
    if (hz != r->in_hz) *r = (resample_t){ .in_hz = hz };
    const float step = (float)hz / (float)rate;
    int n = 0;
    for (int i = 0; i < samples; i++) {
        const int mono = channels == 2 ? (pcm[2 * i] + pcm[2 * i + 1]) / 2 : pcm[i];
        if (hz == rate) {
            if (n < most) out[n++] = (int16_t)mono;
            continue;
        }
        float *x = r->x;
        x[0] = x[1], x[1] = x[2], x[2] = x[3], x[3] = (float)mono;
        while (r->t < 1 && n < most) {          /* a smooth curve through the four samples */
            const float c1 = .5f * (x[2] - x[0]), c2 = x[0] - 2.5f * x[1] + 2 * x[2] - .5f * x[3],
                        c3 = .5f * (x[3] - x[0]) + 1.5f * (x[1] - x[2]);
            out[n++] = resample_clip(((c3 * r->t + c2) * r->t + c1) * r->t + x[1]);
            r->t += step;
        }
        r->t -= 1;
    }
    return n;
}
