/*
 * The recorder on a PC, on libopus as built for the board: the file it makes is taken apart page by
 * page and played back with libopus's own decoder. All sound here is made by the test.
 *   ./test_voice [file.ogg]     also writes one recording, for ffmpeg to read
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "opus.h"
#include "voice.h"

static int s_checks, s_failed;
#define CHECK(ok, ...) do { s_checks++; if (!(ok)) { s_failed++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

/* a voice-like sound: a buzz that glides, shaped into syllables, with a little hiss */
static void speak(int16_t *out, int n)
{
    double phase = 0;
    uint32_t r = 1;
    for (int i = 0; i < n; i++) {
        const double t = (double)i / VOICE_RATE, f = 130 + 40 * sin(2 * M_PI * .7 * t);
        phase += 2 * M_PI * f / VOICE_RATE;
        double s = 0;
        for (int h = 1; h <= 12; h++) s += sin(h * phase) / h * (h == 3 || h == 4 ? 2.0 : 1.0);
        r = r * 1103515245u + 12345u;
        const double syllable = .55 + .45 * sin(2 * M_PI * 3.1 * t);
        out[i] = (int16_t)(syllable * (s * 4200 + (double)((r >> 16) & 1023) - 512));
    }
}

static uint32_t crc(const uint8_t *p, size_t n)
{
    uint32_t c = 0;
    for (size_t k = 0; k < n; k++) {
        const uint8_t b = k >= 22 && k < 26 ? 0 : p[k];
        c ^= (uint32_t)b << 24;
        for (int i = 0; i < 8; i++) c = c << 1 ^ (c & 0x80000000u ? 0x04c11db7u : 0);
    }
    return c;
}

static uint64_t le(const uint8_t *p, int n)
{
    uint64_t v = 0;
    for (int i = n - 1; i >= 0; i--) v = v << 8 | p[i];
    return v;
}

/* Reads the whole file; decodes into pcm (at 16 kHz), after the pre-skip. Returns the samples, or -1. */
static int read_back(const uint8_t *f, size_t len, int16_t *pcm, int most)
{
    int err;
    OpusDecoder *dec = opus_decoder_create(VOICE_RATE, 1, &err);
    size_t at = 0;
    uint32_t page = 0;
    int got = 0, skip = 0, packets = 0;
    uint64_t end = 0;
    bool last = false;
    while (at < len) {
        const uint8_t *p = f + at;
        if (last || len - at < 27 || memcmp(p, "OggS", 4) || p[4]) return -1;
        const int segments = p[26];
        size_t bytes = 0;
        for (int i = 0; i < segments; i++) bytes += p[27 + i];
        const size_t size = 27 + (size_t)segments + bytes;
        if (at + size > len || crc(p, size) != le(p + 22, 4) || le(p + 18, 4) != page) return -1;
        if ((page == 0) != !!(p[5] & 2)) return -1;
        last = p[5] & 4;
        const uint8_t *d = p + 27 + segments;
        for (int i = 0, n = 0; i < segments; i++) {
            n += p[27 + i];
            if (p[27 + i] == 255) continue;
            if (page == 0) {
                if (n != 19 || memcmp(d, "OpusHead", 8) || d[8] != 1 || d[9] != 1 || le(d + 12, 4) != VOICE_RATE)
                    return -1;
                skip = (int)le(d + 10, 2) / 3;
            } else if (page == 1) {
                if (memcmp(d, "OpusTags", 8)) return -1;
            } else {
                int16_t frame[VOICE_FRAME];
                if (opus_decode(dec, d, n, frame, VOICE_FRAME, 0) != VOICE_FRAME) return -1;
                packets++;
                for (int k = 0; k < VOICE_FRAME; k++) {
                    if (skip > 0) skip--;
                    else if (got < most) pcm[got++] = frame[k];
                }
            }
            d += n;
            n = 0;
        }
        if (segments && p[27 + segments - 1] == 255) return -1;    /* no packet runs over a page here */
        if (page >= 2) end = le(p + 6, 8);
        page++;
        at += size;
    }
    opus_decoder_destroy(dec);
    if (!last || !packets) return -1;
    /* the last page's position, less the pre-skip, is the true length */
    int err2 = (int)(end / 3) - (int)(le(f + 27 + 1 + 10, 2) / 3);
    return err2 <= got ? err2 : -1;
}

/*
 * How alike, 1 is the same. Opus keeps what is heard, not the exact wave, so this compares the best of
 * a few samples' shift.
 */
static double alike(const int16_t *a, const int16_t *b, int n)
{
    double best = 0;
    for (int lag = -4; lag <= 4; lag++) {
        double ab = 0, aa = 0, bb = 0;
        for (int i = 4; i < n - 4; i++) {
            ab += (double)a[i] * b[i + lag];
            aa += (double)a[i] * a[i];
            bb += (double)b[i + lag] * b[i + lag];
        }
        if (aa && bb && ab / sqrt(aa * bb) > best) best = ab / sqrt(aa * bb);
    }
    return best;
}

/* the same for how loud each 20 ms is */
static double loudness_alike(const int16_t *a, const int16_t *b, int n)
{
    double ab = 0, aa = 0, bb = 0;
    for (int at = 0; at + VOICE_FRAME <= n; at += VOICE_FRAME) {
        double x = 0, y = 0;
        for (int i = at; i < at + VOICE_FRAME; i++) { x += (double)a[i] * a[i]; y += (double)b[i] * b[i]; }
        x = sqrt(x);
        y = sqrt(y);
        ab += x * y;
        aa += x * x;
        bb += y * y;
    }
    return aa && bb ? ab / sqrt(aa * bb) : 0;
}

int main(int argc, char **argv)
{
    enum { MOST = VOICE_RATE * 120, CAP = 512 * 1024 };
    int16_t *in = malloc(MOST * sizeof *in), *out = malloc((MOST + VOICE_FRAME) * sizeof *out);
    uint8_t *file = malloc(CAP);
    void *mem = malloc(voice_size());
    speak(in, MOST);
    CHECK(voice_size() > 10000 && voice_size() < 80000, "state is %zu bytes", voice_size());

    static const int lengths[] = { 1, 100, VOICE_FRAME - 1, VOICE_FRAME, VOICE_FRAME + 1, 9600, 16000,
                                   16000 * 3 + 77, 16000 * 60 };
    for (int effort = 0; effort <= 8; effort += 4)
        for (unsigned k = 0; k < sizeof lengths / sizeof *lengths; k++) {
            const int n = lengths[k];
            voice_t *v = voice_begin(mem, file, CAP, effort);
            CHECK(v, "begins");
            /* fed in pieces as a microphone gives them */
            for (int at = 0; at < n; at += 512) CHECK(voice_feed(v, in + at, n - at < 512 ? n - at : 512), "takes");
            CHECK(voice_samples(v) == (uint32_t)n, "counts %u of %d", (unsigned)voice_samples(v), n);
            const size_t len = voice_end(v);
            const int got = len ? read_back(file, len, out, MOST) : -1;
            CHECK(got == n, "effort %d, %d samples: %d come back from %zu bytes", effort, n, got, len);
            if (n >= 16000) {
                CHECK(alike(in, out, n) > .6, "effort %d, %d samples: alike %.2f", effort, n, alike(in, out, n));
                CHECK(loudness_alike(in, out, n) > .98, "effort %d, %d samples: loudness alike %.2f", effort, n,
                      loudness_alike(in, out, n));
                CHECK(len * 8.0 / ((double)n / VOICE_RATE) < 34000, "%.0f bit/s", len * 8.0 * VOICE_RATE / n);
            }
            if (effort == 4 && n == 16000 * 60)
                printf("60 s: %zu bytes, %.0f bit/s, wave alike %.3f, loudness alike %.3f, state %zu bytes\n", len,
                       len * 8.0 / 60, alike(in, out, n), loudness_alike(in, out, n), voice_size());
            if (effort == 4 && n == 16000 * 3 + 77 && argc > 1) {
                FILE *o = fopen(argv[1], "wb");
                CHECK(o && fwrite(file, 1, len, o) == len && !fclose(o), "written");
            }
        }

    /* nothing said: no file */
    voice_t *v = voice_begin(mem, file, CAP, 4);
    CHECK(voice_end(v) == 0, "an empty recording makes no file");

    /* every size of room, down to none: never past the end, and what there is reads back */
    for (size_t cap = 0; cap < 9000; cap += cap < 200 ? 1 : 97) {
        uint8_t *room = malloc(cap ? cap : 1);
        v = voice_begin(mem, room, cap, 0);
        if (v) {
            const bool all = voice_feed(v, in, 16000 * 4);
            const size_t len = voice_end(v);
            CHECK(len <= cap, "cap %zu: %zu", cap, len);
            if (len) {
                const int got = read_back(room, len, out, MOST);
                CHECK(got > 0 && got <= (int)voice_samples(v), "cap %zu: %d back of %u", cap, got,
                      (unsigned)voice_samples(v));
                CHECK(!all, "cap %zu took four seconds", cap);
            }
        }
        free(room);
    }

    /* a file that fills just after a page was written must not be lost: six seconds into many limits */
    int lost = 0;
    for (size_t cap = 400; cap <= 14000; cap += 23) {
        uint8_t *room = malloc(cap);
        v = voice_begin(mem, room, cap, 0);
        voice_feed(v, in, 16000 * 6);
        const size_t len = voice_end(v);
        lost += !len || len > cap || read_back(room, len, out, MOST) <= 0;
        free(room);
    }
    CHECK(!lost, "%d limits kept nothing", lost);

    printf("%d checks, %d failed\n", s_checks, s_failed);
    free(in); free(out); free(file); free(mem);
    return s_failed != 0;
}
