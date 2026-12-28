#include "batch.h"

#include <stdlib.h>

static int16_t pair(const uint8_t *p, int swapped)
{
    return (int16_t)(swapped ? (uint16_t)(p[0] << 8 | p[1]) : (uint16_t)(p[1] << 8 | p[0]));
}

int batch_parse(const uint8_t *bytes, size_t len, int swapped, batch_raw_t *out, int most)
{
    int n = 0;
    for (size_t at = 0; at + BATCH_BYTES <= len && n < most; at += BATCH_BYTES, n++)
        out[n] = (batch_raw_t){ pair(bytes + at, swapped), pair(bytes + at + 2, swapped), pair(bytes + at + 4, swapped) };
    return n;
}

int batch_order(const uint8_t *newest, batch_raw_t now)
{
    int off[2];
    for (int swapped = 0; swapped < 2; swapped++) {
        batch_raw_t r;
        batch_parse(newest, BATCH_BYTES, swapped, &r, 1);
        off[swapped] = abs(r.x - now.x) + abs(r.y - now.y) + abs(r.z - now.z);
    }
    /* both close, or neither: this reading does not tell, so the next one is asked */
    const int near0 = off[0] < BATCH_NEAR, near1 = off[1] < BATCH_NEAR;
    return near0 == near1 ? -1 : near1;
}

float batch_spacing(uint32_t elapsed_us, int n)
{
    const uint32_t each = n > 0 ? elapsed_us / (uint32_t)n : 0;
    /* far from the sensor's rate: some were lost or the time says nothing, so the rate is taken */
    const int fits = each >= BATCH_SAMPLE_US * 3 / 4 && each <= BATCH_SAMPLE_US * 5 / 4;
    return (float)(fits ? each : BATCH_SAMPLE_US) / 1e6f;
}
