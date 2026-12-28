/*
 * PC tests for core/sound.c. `test_sound` runs the checks; `test_sound out_dir` also writes every
 * song and effect as a WAV file (the folder must exist), so a person can listen.
 */
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "answer.h"
#include "sound.h"

#define RATE 22050
#define BLOCK 256
#define FULL 32767

static int checks, failures;
#define CHECK(c, ...)                                  \
    do {                                               \
        checks++;                                      \
        if (!(c)) {                                    \
            failures++;                                \
            printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                       \
            printf("\n");                              \
        }                                              \
    } while (0)

/* ------------------------------------------------------------ helpers */

static void render(int16_t *out, int frames)
{
    for (int i = 0; i < frames; i += BLOCK)
        sound_render(out + i, frames - i < BLOCK ? frames - i : BLOCK, RATE);
}

static int peak(const int16_t *s, int n)
{
    int p = 0;
    for (int i = 0; i < n; i++)
        if (abs(s[i]) > p) p = abs(s[i]);
    return p;
}

static int biggest_step(const int16_t *s, int n)
{
    int p = 0, last = 0;
    for (int i = 0; i < n; i++) {
        if (abs(s[i] - last) > p) p = abs(s[i] - last);
        last = s[i];
    }
    return p;
}

static void write_wav(const char *dir, const char *name, const int16_t *s, int n)
{
    if (!dir) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.wav", dir, name);
    FILE *f = fopen(path, "wb");
    CHECK(f, "cannot write %s", path);
    if (!f) return;
    const unsigned data = (unsigned)n * 2;
    const unsigned head[11] = { 0x46464952, 36 + data, 0x45564157, 0x20746d66, 16,
                                1 | (1 << 16), RATE, RATE * 2, 2 | (16 << 16), 0x61746164, data };
    fwrite(head, 4, 11, f);
    fwrite(s, 2, (size_t)n, f);
    fclose(f);
}

/* ------------------------------------------------------------ the mock's effects */

typedef struct {
    float hz, seconds;
    wave_t wave;
    float level, delay, to_hz;
} fx_note_t;

typedef struct {
    const char *name;
    int count;
    fx_note_t n[4];
} effect_t;

#define T WAVE_TRIANGLE
#define Q WAVE_SQUARE
#define W WAVE_SAW
static const effect_t EFFECTS[] = {
    { "open-screen", 1, { { 520, .06f, T, .3f, 0, 0 } } },
    { "wall-bounce", 1, { { 183, .07f, T, .3f, 0, 0 } } },
    { "poke", 1, { { 260, .09f, T, .3f, 0, 430 } } },
    { "talk", 4, { { 320, .12f, T, .18f, 0, 0 }, { 420, .12f, T, .18f, .17f, 0 }, { 360, .12f, T, .18f, .34f, 0 }, { 450, .12f, T, .18f, .51f, 0 } } },
    { "ring-slide", 3, { { 500, .04f, T, .3f, 0, 0 }, { 540, .04f, T, .3f, .12f, 0 }, { 580, .04f, T, .3f, .24f, 0 } } },
    { "balance-edge", 1, { { 170, .06f, T, .3f, 0, 0 } } },
    { "balance-held", 3, { { 523, .2f, T, .3f, 0, 0 }, { 659, .2f, T, .3f, .09f, 0 }, { 784, .2f, T, .3f, .18f, 0 } } },
    { "drawing-wakes", 4, { { 392, .18f, T, .3f, 0, 0 }, { 523, .18f, T, .3f, .08f, 0 }, { 659, .18f, T, .3f, .16f, 0 }, { 784, .18f, T, .3f, .24f, 0 } } },
    { "pick-colour", 1, { { 700, .04f, T, .3f, 0, 0 } } },
    { "calculator-keys", 4, { { 420, .05f, T, .3f, 0, 0 }, { 508, .05f, T, .3f, .15f, 0 }, { 596, .05f, T, .3f, .3f, 0 }, { 750, .05f, T, .3f, .45f, 0 } } },
    { "focus-start", 1, { { 620, .12f, T, .3f, 0, 0 } } },
    { "focus-pause", 1, { { 420, .12f, T, .3f, 0, 0 } } },
    { "focus-done", 2, { { 660, .2f, T, .3f, 0, 0 }, { 880, .3f, T, .3f, .2f, 0 } } },
    { "pet-fed", 2, { { 660, .1f, T, .3f, 0, 0 }, { 880, .12f, T, .3f, .09f, 0 } } },
    { "pet-giggle", 1, { { 520, .08f, T, .3f, 0, 700 } } },
    { "bubble-pop", 3, { { 200, .05f, Q, .14f, 0, 80 }, { 300, .05f, Q, .14f, .2f, 80 }, { 250, .05f, Q, .14f, .4f, 80 } } },
    { "flappy-flap", 1, { { 420, .07f, T, .2f, 0, 620 } } },
    { "flappy-point", 1, { { 780, .09f, Q, .1f, 0, 0 } } },
    { "flappy-crash", 1, { { 180, .3f, W, .2f, 0, 60 } } },
    { "dizzy", 4, { { 500, .1f, T, .25f, 0, 0 }, { 440, .1f, T, .25f, .1f, 0 }, { 380, .1f, T, .25f, .2f, 0 }, { 320, .1f, T, .25f, .3f, 0 } } },
};
#undef T
#undef Q
#undef W
#define N_EFFECTS ((int)(sizeof EFFECTS / sizeof EFFECTS[0]))

static void play(const effect_t *e)
{
    for (int i = 0; i < e->count; i++) {
        const fx_note_t *n = &e->n[i];
        sound_note(n->hz, n->seconds, n->wave, n->level, n->delay, n->to_hz);
    }
}

static void test_effects(const char *dir)
{
    static int16_t out[2 * RATE];
    for (int i = 0; i < N_EFFECTS; i++) {
        const effect_t *e = &EFFECTS[i];
        float end = 0, level = 0, top_hz = 0;
        wave_t wave = e->n[0].wave;
        for (int j = 0; j < e->count; j++) {
            const fx_note_t *n = &e->n[j];
            if (n->delay + n->seconds > end) end = n->delay + n->seconds;
            if (n->level > level) level = n->level;
            if (n->hz > top_hz) top_hz = n->hz;
            if (n->to_hz > top_hz) top_hz = n->to_hz;
        }
        const int length = (int)((end + 0.3f) * RATE);

        sound_reset();
        play(e);
        CHECK(sound_busy(), "%s: nothing queued", e->name);
        render(out, length);
        const float full = level * SOUND_VOLUME_DEFAULT * 0.5f * FULL;
        const int p = peak(out, length);
        CHECK(p > full * 0.3f && p <= full * 1.5f, "%s: peak %d, expected about %.0f", e->name, p, full);
        CHECK(!sound_busy(), "%s: still busy after it ended", e->name);
        CHECK(peak(out, 8) < full * 0.05f, "%s: starts with a jump (%d)", e->name, peak(out, 8));
        const int last = (int)(end * RATE);
        CHECK(peak(out + last + 2, length - last - 2) == 0, "%s: does not end in silence", e->name);
        CHECK(peak(out + last - 8, 8) < full * 0.05f, "%s: ends with a jump", e->name);
        /* a triangle and the mock's steep rise cannot move faster than this; square and saw have edges */
        if (wave == WAVE_TRIANGLE) {
            const float rise = logf(level / 0.0001f) / (0.010f * RATE);
            const float most = full * (4 * top_hz / RATE + rise) * 1.3f + 4;
            CHECK(biggest_step(out, length) <= most, "%s: click, step %d over %.0f", e->name, biggest_step(out, length), most);
        }
        write_wav(dir, e->name, out, length);
    }
}

static void test_songs(const char *dir)
{
    static const char *NAME[MUSIC_TRACKS] = { "song-low-tide", "song-brick-by-brick", "song-desert-drive" };
    static const float BEAT[MUSIC_TRACKS] = { 0.42f, 0.24f, 0.32f };
    enum { SECONDS = 16 };
    static int16_t out[SECONDS * RATE];

    for (int k = 0; k < MUSIC_TRACKS; k++) {
        sound_reset();
        music_play(k);
        CHECK(music_playing() && music_track() == k && sound_busy(), "song %d did not start", k);
        render(out, BLOCK);
        CHECK(music_level() > 0.9f, "song %d: level %.2f on the first beat", k, music_level());
        render(out + BLOCK, (SECONDS - 3) * RATE - BLOCK);
        const int played = (SECONDS - 3) * RATE;
        const int p = peak(out, played);
        CHECK(p > 1000 && p < FULL * 0.7f, "song %d: peak %d", k, p);
        CHECK(peak(out, 8) < 150, "song %d: starts with a jump", k);
        /* the loudest honest slope here is small; a click would be far bigger */
        CHECK(biggest_step(out, played) < 1200, "song %d: step %d", k, biggest_step(out, played));
        music_pause();
        CHECK(!music_playing(), "song %d: still playing", k);
        render(out + played, 3 * RATE);
        CHECK(peak(out + SECONDS * RATE - RATE, RATE) == 0, "song %d: does not fall silent after pause", k);
        CHECK(music_level() == 0 && !sound_busy(), "song %d: level or busy left after pause", k);
        CHECK(biggest_step(out, SECONDS * RATE) < 1200, "song %d: click at pause", k);
        write_wav(dir, NAME[k], out, SECONDS * RATE);

        /* Long play (10 minutes, or SOUND_SECONDS=3600 for an hour): every pass of the eight steps must be the very same samples. */
        const int loop = 8 * (int)lroundf(BEAT[k] * RATE);
        int16_t *ref = malloc((size_t)loop * 2), *now = malloc((size_t)loop * 2);
        sound_reset();
        music_play(k);
        render(now, loop);                              /* the first pass has no tail before it */
        render(ref, loop);
        int different = 0, loud = 0;
        const char *env = getenv("SOUND_SECONDS");
        const long long long_play = (env ? atol(env) : 600) * (long long)RATE;
        for (long long i = 0; i * loop < long_play; i++) {
            render(now, loop);
            if (memcmp(ref, now, (size_t)loop * 2)) different++;
            if (peak(now, loop) > loud) loud = peak(now, loop);
        }
        CHECK(different == 0, "song %d: %d passes differ", k, different);
        CHECK(loud == peak(ref, loop), "song %d: loudness drifted", k);
        free(ref);
        free(now);
    }
}

static void test_volume_and_quiet(void)
{
    static int16_t out[RATE], loud[RATE];

    sound_reset();
    CHECK(fabsf(sound_volume() - SOUND_VOLUME_DEFAULT) < 0.001f, "default volume");
    sound_set_volume(0);
    music_play(1);
    for (int i = 0; i < N_EFFECTS; i += 4) play(&EFFECTS[i]);
    render(out, RATE);
    CHECK(peak(out, RATE) == 0, "volume 0 is not silent: %d", peak(out, RATE));
    CHECK(music_playing() && music_level() > 0, "the song should go on at volume 0");

    /* turned down while sounding: glides, then exactly nothing */
    sound_reset();
    sound_note(440, 2, WAVE_SINE, 0.3f, 0, 0);
    render(out, RATE / 2);
    sound_set_volume(0);
    render(out + RATE / 2, RATE / 2);
    CHECK(biggest_step(out, RATE) < 500, "volume change clicked: %d", biggest_step(out, RATE));
    CHECK(peak(out + RATE / 2 + RATE / 50, RATE / 4) == 0, "not silent 20 ms after volume 0");

    sound_reset();
    sound_set_volume(1);
    sound_note(440, 1, WAVE_SINE, 0.3f, 0, 0);
    render(out, RATE / 10);
    const int at_full = peak(out, RATE / 10);
    CHECK(abs(at_full - (int)(0.3f * 0.5f * FULL * 0.9f)) < 700, "volume 1 peak %d", at_full);
    sound_set_volume(NAN);
    CHECK(sound_volume() == 1, "a bad volume was taken");
    sound_set_volume(7);
    CHECK(sound_volume() == 1, "volume above 1");

    /* quiet: effects off, music unchanged */
    sound_reset();
    music_play(0);
    render(loud, RATE);
    sound_reset();
    sound_set_quiet(true);
    music_play(0);
    play(&EFFECTS[12]);
    render(out, RATE);
    CHECK(memcmp(out, loud, sizeof out) == 0, "quiet changed the music or let an effect through");
    music_pause();
    render(out, RATE);
    render(out, RATE);
    CHECK(peak(out, RATE) == 0, "silence after pause");
    sound_note(660, 0.2f, WAVE_TRIANGLE, 0.3f, 0, 0);
    CHECK(!sound_busy(), "an effect was queued while quiet");
    sound_set_quiet(false);
    sound_note(660, 0.2f, WAVE_TRIANGLE, 0.3f, 0, 0);
    render(out, RATE);
    CHECK(peak(out, RATE) > 1000, "effects did not come back");

    /* quiet switched on in the middle of an effect: it fades, no click */
    sound_reset();
    sound_note(440, 1, WAVE_SINE, 0.3f, 0, 0);
    render(out, RATE / 4);
    sound_set_quiet(true);
    render(out + RATE / 4, RATE / 4);
    CHECK(biggest_step(out, RATE / 2) < 500, "quiet clicked");
    CHECK(peak(out + RATE / 4 + RATE / 50, RATE / 8) == 0, "effect went on under quiet");
}

/* a tone as the answer's voice, written as the decoder writes it: in pieces, while it plays */
static int say_tone(int16_t *out, int frames, int total, int *written)
{
    static int16_t piece[BLOCK];
    for (int i = 0; i < frames; i += BLOCK) {
        const int n = total - *written < BLOCK ? total - *written : BLOCK;
        if (n > 0 && sound_say_room() >= n) {
            for (int k = 0; k < n; k++) piece[k] = (int16_t)lrintf(12000 * sinf((float)(*written + k) * .12f));
            sound_say_write(piece, n);
            *written += n;
            if (*written == total) sound_say_end();
        }
        sound_render(out + i, frames - i < BLOCK ? frames - i : BLOCK, RATE);
    }
    return *written;
}

static void test_say(void)
{
    static int16_t out[3 * RATE], song[3 * RATE];
    static int16_t ring[8192];
    int written = 0;

    sound_reset();
    CHECK(!sound_say_begin() && !sound_say_active() && !sound_say_room(), "said with nowhere to put it");
    sound_say_set(ring, 8192);
    sound_set_volume(1);
    CHECK(sound_say_begin() && !sound_say_begin() && sound_busy(), "begin");
    say_tone(out, RATE, RATE / 2, &written);
    CHECK(peak(out, RATE / 2) > 11000 && peak(out, RATE / 2) <= 12000, "peak %d", peak(out, RATE / 2));
    CHECK(biggest_step(out, RATE) < 1600, "click: %d", biggest_step(out, RATE));
    CHECK(peak(out + RATE / 2 + RATE / 10, RATE / 4) == 0 && !sound_say_active() && !sound_busy(), "not over");

    /* volume 0 is silent, and it still comes to its end */
    sound_set_volume(0);
    render(out, RATE / 10);
    CHECK(sound_say_begin(), "again");
    written = 0;
    say_tone(out, RATE, RATE / 4, &written);
    CHECK(peak(out, RATE) == 0 && !sound_say_active(), "volume 0: %d", peak(out, RATE));

    /* quiet mode is for effects: the answer is heard */
    sound_reset();
    sound_say_set(ring, 8192);
    sound_set_quiet(true);
    sound_say_begin();
    written = 0;
    say_tone(out, RATE / 2, RATE / 4, &written);
    CHECK(peak(out, RATE / 2) > 5000, "quiet silenced the voice");

    /* cut short: gone in a few milliseconds, without a click, and ready for the next */
    sound_reset();
    sound_say_set(ring, 8192);
    sound_set_volume(1);
    sound_say_begin();
    written = 0;
    say_tone(out, RATE / 2, 2 * RATE, &written);
    CHECK(sound_say_level() > .5f && sound_say_left() > 0, "level %.2f", sound_say_level());
    sound_say_stop();
    CHECK(sound_say_room() == 0, "written after the cut");
    render(out + RATE / 2, RATE / 2);
    CHECK(!sound_say_active() && !sound_say_left() && sound_say_level() == 0, "still going after the cut");
    CHECK(biggest_step(out, RATE * 3 / 4) < 1600, "cut clicked: %d", biggest_step(out, RATE * 3 / 4));
    CHECK(peak(out + RATE / 2 + RATE / 50, RATE / 4) == 0, "sound after the cut");
    CHECK(sound_say_begin(), "after a cut");
    sound_say_stop();
    render(out, BLOCK);
    CHECK(!sound_say_active(), "cut before a sample");

    /* a speaker that has stopped takes nothing: what was to be said is dropped where it lies */
    CHECK(sound_say_begin(), "for a speaker that stops");
    written = 0;
    say_tone(out, RATE / 10, RATE, &written);
    sound_say_stop();
    CHECK(sound_say_active() && !sound_say_begin(), "cut by nobody");
    sound_say_drop();
    CHECK(!sound_say_active() && !sound_say_left() && sound_say_level() == 0 && sound_say_begin(), "not dropped");
    sound_say_stop();
    render(out, BLOCK);

    /* the music drops under it and comes back */
    sound_reset();
    music_play(1);
    render(song, 3 * RATE);
    sound_reset();
    sound_say_set(ring, 8192);
    music_play(1);
    render(out, RATE);
    sound_say_begin();
    static int16_t nothing[BLOCK];
    for (int i = RATE; i < 2 * RATE; i += BLOCK) {
        sound_say_write(nothing, BLOCK);        /* a silent voice: only the music is heard */
        sound_render(out + i, BLOCK < 2 * RATE - i ? BLOCK : 2 * RATE - i, RATE);
    }
    sound_say_end();
    render(out + 2 * RATE, RATE);
    CHECK(peak(out + RATE + RATE / 4, RATE / 2) * 6 < peak(song + RATE + RATE / 4, RATE / 2), "music not under: %d of %d",
          peak(out + RATE + RATE / 4, RATE / 2), peak(song + RATE + RATE / 4, RATE / 2));
    CHECK(peak(out + 2 * RATE + RATE * 3 / 4, RATE / 4) * 10 > peak(song + 2 * RATE + RATE * 3 / 4, RATE / 4) * 9,
          "music did not come back");
    CHECK(biggest_step(out, 3 * RATE) < 1600, "ducking clicked: %d", biggest_step(out, 3 * RATE));

    /* hushed for the microphones: everything fades to nothing, and fades back */
    sound_reset();
    music_play(1);
    render(out, RATE);
    sound_hush(true);
    render(out + RATE, RATE);
    CHECK(peak(out + RATE + RATE / 5, RATE / 2) == 0, "not hushed: %d", peak(out + RATE + RATE / 5, RATE / 2));
    sound_hush(false);
    render(out + 2 * RATE, RATE);
    CHECK(peak(out + 2 * RATE + RATE / 2, RATE / 2) > 1000, "did not come back");
    CHECK(biggest_step(out, 3 * RATE) < 1200, "hush clicked: %d", biggest_step(out, 3 * RATE));
}

/* The answer as the gateway sends it: MP3, one channel, 24 kHz, 48 kbit/s (made here by ffmpeg). */
static void test_answer(const char *dir)
{
    static uint8_t mp3[64 * 1024];
    static int16_t out[3 * RATE], ring[16384];
    FILE *p = popen("ffmpeg -v error -f lavfi -i sine=frequency=600:sample_rate=24000:duration=1.5 -ac 1 "
                    "-c:a libmp3lame -b:a 48k -f mp3 -", "r");
    const size_t len = p ? fread(mp3, 1, sizeof mp3, p) : 0;
    if (p) pclose(p);
    CHECK(len > 8000, "ffmpeg made %zu bytes", len);
    if (len <= 8000) return;        /* nothing to decode */
    void *mem = malloc(answer_size());

    sound_reset();
    sound_say_set(ring, 16384);
    sound_set_volume(1);
    answer_t *a = answer_begin(mem, mp3, len, RATE);
    CHECK(a && !answer_begin(mem, mp3, len, RATE), "begin, and only one at a time");
    unsigned last = 0, halfway = 0;
    bool more = true;
    for (int i = 0; i < 3 * RATE; i += BLOCK) {
        if (more) more = answer_step(a);
        sound_render(out + i, 3 * RATE - i < BLOCK ? 3 * RATE - i : BLOCK, RATE);
        const unsigned at = answer_progress(a);
        CHECK(at >= last && at <= 1000, "progress went from %u to %u", last, at);
        last = at;
        if (i <= 3 * RATE / 4 && i + BLOCK > 3 * RATE / 4) halfway = at;
    }
    CHECK(!more && !sound_say_active() && last > 950, "not finished: %u", last);
    CHECK(halfway > 400 && halfway < 600, "half way says %u", halfway);
    /* the tone comes out at its own pitch, for its own length */
    int first = -1, end = 0, crossings = 0;
    for (int i = 1; i < 3 * RATE; i++) {
        if (abs(out[i]) > 500) {
            if (first < 0) first = i;
            end = i;
        }
        if (i > RATE / 2 && i <= 3 * RATE / 2 && out[i] >= 0 && out[i - 1] < 0) crossings++;
    }
    CHECK(abs(end - first - 3 * RATE / 2) < RATE / 5, "%d samples long", end - first);
    CHECK(abs(crossings - 600) <= 3, "%d Hz", crossings);
    CHECK(biggest_step(out, 3 * RATE) < 1000, "click: %d", biggest_step(out, 3 * RATE));
    write_wav(dir, "answer", out, 2 * RATE);

    /* cut short while decoding; junk and nothing are not an answer */
    a = answer_begin(mem, mp3, len, RATE);
    CHECK(a && answer_step(a), "again");
    sound_say_stop();
    CHECK(answer_step(a), "nothing more goes in, and nothing fails");
    render(out, BLOCK * 4);
    CHECK(!sound_say_active(), "cut");
    CHECK(!answer_begin(mem, mp3, 0, RATE), "an empty answer");
    static uint8_t junk[4096];
    for (int i = 0; i < 4096; i++) junk[i] = (uint8_t)(i * 7);
    a = answer_begin(mem, junk, sizeof junk, RATE);
    for (int i = 0; a && i < 10 && answer_step(a); i++) render(out, BLOCK);
    render(out, RATE);
    CHECK(a && !sound_say_active(), "junk plays for ever");
    free(mem);
}

static void test_pause_and_choose(void)
{
    static int16_t a[3 * RATE], b[3 * RATE];
    const int beat = (int)lroundf(0.24f * RATE);

    /* paused after three steps, it goes on with the fourth */
    sound_reset();
    music_play(1);
    render(a, 8 * beat);
    sound_reset();
    music_play(1);
    render(b, 3 * beat);
    music_pause();
    static int16_t gap[2 * RATE];
    render(gap, 2 * RATE);
    music_play(1);
    render(b, 2 * beat);
    int different = 0;
    /* the tail of earlier notes is gone, so compare the pitch through the zero crossings */
    int za = 0, zb = 0;
    for (int i = 1; i < beat / 2; i++) {
        za += (a[3 * beat + i] >= 0) != (a[3 * beat + i - 1] >= 0);
        zb += (b[i] >= 0) != (b[i - 1] >= 0);
    }
    different = abs(za - zb);
    CHECK(peak(b, beat / 4) > 500, "did not go on at once");
    CHECK(different < za, "resumed on another step: %d and %d crossings", za, zb);

    sound_reset();
    music_select(2);
    CHECK(music_track() == 2 && !music_playing() && !sound_busy(), "select should not start a song");
    music_select(-1);
    music_select(MUSIC_TRACKS);
    music_play(99);
    CHECK(music_track() == 2 && !music_playing(), "a bad track number was taken");

    /* choosing another song starts it from its first step */
    sound_reset();
    music_play(2);
    render(a, 2 * RATE);
    sound_reset();
    music_play(0);
    render(b, 3 * beat);
    music_pause();
    render(gap, 2 * RATE);
    music_play(2);
    render(b, 2 * RATE);
    /* the first 10 ms differ: from a fresh start the volume is still rising */
    CHECK(memcmp(a + RATE / 50, b + RATE / 50, (size_t)(2 * RATE - RATE / 50) * 2) == 0,
          "a newly chosen song did not start at the beginning");

    /* away and back between two writes of the speaker still counts as choosing again */
    sound_reset();
    music_play(2);
    render(b, 3 * beat);
    music_select(0);
    music_select(2);
    CHECK(music_track() == 2, "track after away and back");

    /* changing song while one plays starts the new one at once, not after the old one's beat */
    sound_reset();
    music_play(0);
    render(b, beat * 3 / 2);
    music_select(2);
    render(b, 64);
    CHECK(music_level() > .9f, "the new song waited: level %.2f", (double)music_level());
}

static void test_abuse(void)
{
    static int16_t out[RATE], small[RATE];

    sound_reset();
    sound_note(NAN, 1, WAVE_SINE, 0.3f, 0, 0);
    sound_note(440, INFINITY, WAVE_SINE, 0.3f, 0, 0);
    sound_note(440, 1, WAVE_SINE, NAN, 0, 0);
    sound_note(440, 1, WAVE_SINE, 0.3f, NAN, 0);
    sound_note(440, 1, WAVE_SINE, 0.3f, 0, NAN);
    sound_note(-5, 1, WAVE_SINE, 0.3f, 0, 0);
    sound_note(440, 0, WAVE_SINE, 0.3f, 0, 0);
    sound_note(440, 1, WAVE_SINE, 0, 0, 0);
    CHECK(!sound_busy(), "a bad note was taken");

    sound_note(1e9f, 1e9f, (wave_t)99, 50, -1, 1e9f);
    sound_note(0.001f, 0.0001f, WAVE_SAW, 0.3f, 0, 0.001f);
    render(out, RATE);
    CHECK(peak(out, RATE) < FULL, "odd values clipped");

    /* far more notes than there is room for: the extra are dropped, nothing clips or clicks hard */
    sound_reset();
    sound_set_volume(1);
    for (int i = 0; i < 1000; i++) sound_note(300.0f + (float)i, 0.3f, WAVE_SQUARE, 1, 0, 0);
    music_play(1);
    render(out, RATE);
    CHECK(peak(out, RATE) < FULL, "the limiter let %d through", peak(out, RATE));
    CHECK(peak(out, RATE) > FULL * 0.7f, "a pile of loud notes should reach the limiter");

    /* more notes than voices, one after another: the taken voices do not click */
    sound_reset();
    static int16_t many[RATE];
    for (int i = 0; i < 40; i++) {
        sound_note(200, 0.5f, WAVE_SINE, 0.05f, 0, 0);
        render(many + i * BLOCK, BLOCK);
    }
    CHECK(biggest_step(many, 40 * BLOCK) < 1000, "taking a voice clicked: %d", biggest_step(many, 40 * BLOCK));

    /* the size of the pieces makes no difference */
    sound_reset();
    music_play(0);
    play(&EFFECTS[7]);
    render(out, RATE);
    sound_reset();
    music_play(0);
    play(&EFFECTS[7]);
    for (int i = 0, n = 1; i < RATE; i += n, n = n % 977 + 7)
        sound_render(small + i, n < RATE - i ? n : RATE - i, RATE);
    CHECK(memcmp(out, small, sizeof out) == 0, "output depends on the block size");

    sound_render(NULL, 10, RATE);
    sound_render(out, 0, RATE);
    sound_render(out, 10, 0);
    CHECK(peak(out, 10) == 0, "a bad rate should give silence");
}

/* The drawing task and the speaker task at the same time. Run under -fsanitize=thread to look for races. */
static atomic_bool s_stop;

static void *speaker(void *arg)
{
    (void)arg;
    static int16_t out[BLOCK];
    while (!atomic_load(&s_stop)) sound_render(out, BLOCK, RATE);
    return NULL;
}

static void test_two_tasks(void)
{
    sound_reset();
    pthread_t t;
    CHECK(pthread_create(&t, NULL, speaker, NULL) == 0, "no thread");
    for (int i = 0; i < 200000; i++) {
        if (i % 7 == 0) sound_note(440, 0.05f, WAVE_TRIANGLE, 0.2f, 0, 0);
        if (i % 1001 == 0) music_play(i % 3);
        if (i % 3003 == 1500) music_pause();
        if (i % 5005 == 0) sound_set_volume((float)(i % 11) / 10);
        if (i % 9009 == 0) sound_set_quiet(i % 18018 == 0);
        (void)music_level();
        (void)sound_busy();
    }
    atomic_store(&s_stop, true);
    pthread_join(t, NULL);
    CHECK(music_track() >= 0 && music_track() < MUSIC_TRACKS, "track after the race");
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : NULL;
    test_effects(dir);
    test_songs(dir);
    test_volume_and_quiet();
    test_say();
    test_answer(dir);
    test_pause_and_choose();
    test_abuse();
    test_two_tasks();
    printf("sound: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
