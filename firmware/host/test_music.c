/*
 * PC tests for the songs: the pack reader, the decoder task's work (core/player.c) and its mixing in
 * core/sound.c. The songs are generated tones (host/tones; made with ffmpeg's aevalsrc and libmp3lame).
 */
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pack.h"
#include "player.h"
#include "sound.h"

#define RATE 44100
#define BLOCK 512
#define RING 32768
#define FULL 32767

static int checks, failures;
#define CHECK(c, ...)                                   \
    do {                                                \
        checks++;                                       \
        if (!(c)) {                                     \
            failures++;                                 \
            printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                        \
            printf("\n");                               \
        }                                               \
    } while (0)

/* ------------------------------------------------------------ tones and packs */

typedef struct {
    uint8_t *data;
    uint32_t size;
} blob_t;

enum { MONO44, MONO48, STEREO44, STEREO48, LOW48, PULSE44, LOUD44, TONES };
static blob_t tone[TONES];

static void load_tones(void)
{
    static const char *NAME[TONES] = { "mono44", "mono48", "stereo44", "stereo48", "low48", "pulse44", "loud44" };
    for (int i = 0; i < TONES; i++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s.mp3", TONES_DIR, NAME[i]);
        FILE *f = fopen(path, "rb");
        if (!f) {
            printf("cannot read %s\n", path);
            exit(1);
        }
        tone[i].data = malloc(100000);
        tone[i].size = (uint32_t)fread(tone[i].data, 1, 100000, f);
        fclose(f);
    }
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24);
}

static blob_t make_pack(const blob_t *songs, int count)
{
    uint32_t size = PACK_HEADER + (uint32_t)count * PACK_ENTRY;
    for (int i = 0; i < count; i++) size += songs[i].size;
    blob_t b = { calloc(1, size), size };
    memcpy(b.data, "BRSG", 4);
    b.data[4] = PACK_VERSION;
    b.data[6] = (uint8_t)count;
    put32(b.data + 8, size);
    uint32_t at = PACK_HEADER + (uint32_t)count * PACK_ENTRY;
    for (int i = 0; i < count; i++) {
        uint8_t *e = b.data + PACK_HEADER + i * PACK_ENTRY;
        snprintf((char *)e, PACK_TITLE, "Tone %d", i + 1);
        put32(e + PACK_TITLE, at);
        put32(e + PACK_TITLE + 4, songs[i].size);
        put32(e + PACK_TITLE + 8, 1);
        put32(e + PACK_TITLE + 12, pack_crc32(0, songs[i].data, songs[i].size));
        memcpy(b.data + at, songs[i].data, songs[i].size);
        at += songs[i].size;
    }
    put32(b.data + 12, pack_crc32(0, b.data + PACK_HEADER, (uint32_t)count * PACK_ENTRY));
    return b;
}

static void reseal(blob_t b)
{
    put32(b.data + 12, pack_crc32(0, b.data + PACK_HEADER, (uint32_t)b.data[6] * PACK_ENTRY));
}

/* reads from memory; anything outside it is a failure, which the checkers would also catch */
static bool mem_read(void *ctx, uint32_t at, void *dst, uint32_t len)
{
    const blob_t *b = ctx;
    if (at > b->size || len > b->size - at) return false;
    memcpy(dst, b->data + at, len);
    return true;
}

/* ------------------------------------------------------------ a device on the bench */

static pack_t pack;
static player_t *player;
static int16_t ring[RING];
static blob_t loaded;
static int skips, last_skipped;

static void skipped(int song, const char *why)
{
    (void)why;
    skips++;
    last_skipped = song;
}

static bool load(const int *which, int count, int rate)
{
    blob_t songs[16];
    for (int i = 0; i < count; i++) songs[i] = tone[which[i]];
    free(loaded.data);
    loaded = make_pack(songs, count);
    sound_reset();
    skips = 0;
    if (!pack_open(&pack, mem_read, &loaded, loaded.size)) return false;
    const library_t lib = pack_library(&pack);
    free(player);
    player = player_init(malloc(player_size()), &lib, rate, skipped);
    sound_set_songs(lib.count, lib.title, lib.ctx, ring, RING);
    return true;
}

static void decode(void)
{
    for (int i = 0; i < 4000 && player_step(player) != PLAYER_IDLE; i++) { }
}

static void run(int16_t *out, int frames, int rate)
{
    static int16_t scrap[BLOCK];
    for (int i = 0; i < frames; i += BLOCK) {
        const int n = frames - i < BLOCK ? frames - i : BLOCK;
        decode();
        sound_render(out ? out + i : scrap, n, rate);
    }
}

static int peak(const int16_t *s, int n)
{
    int p = 0;
    for (int i = 0; i < n; i++)
        if (abs(s[i]) > p) p = abs(s[i]);
    return p;
}

static float pitch(const int16_t *s, int n, int rate)
{
    int rises = 0, first = -1, last = -1;
    for (int i = 1; i < n; i++)
        if (s[i - 1] < 0 && s[i] >= 0) {
            if (first < 0) first = i;
            last = i;
            rises++;
        }
    return rises > 1 ? (float)(rises - 1) * (float)rate / (float)(last - first) : 0;
}

/* ------------------------------------------------------------ pack reader */

static bool opens(blob_t b, uint32_t room)
{
    static pack_t p;
    return pack_open(&p, mem_read, &b, room);
}

static void test_pack(void)
{
    CHECK(pack_crc32(0, "123456789", 9) == 0xCBF43926, "CRC-32 differs from zlib's");

    const blob_t three[3] = { tone[MONO44], tone[MONO48], tone[STEREO44] };
    blob_t good = make_pack(three, 3);
    static pack_t p;
    CHECK(pack_open(&p, mem_read, &good, good.size) && p.count == 3 && !p.dropped, "a good pack did not open");
    CHECK(!strcmp(p.song[1].title, "Tone 2"), "title %s", p.song[1].title);

    for (uint32_t cut = 0; cut < good.size; cut += cut < 300 ? 1 : 977) {
        blob_t b = { malloc(cut ? cut : 1), cut };
        memcpy(b.data, good.data, cut);
        CHECK(!opens(b, cut), "cut off at %u still opened", (unsigned)cut);
        free(b.data);
    }
    CHECK(!opens(good, good.size - 1), "bigger than the partition");

    blob_t b = { malloc(good.size), good.size };
#define AGAIN() memcpy(b.data, good.data, good.size)
    AGAIN(); b.data[0] = 'X'; CHECK(!opens(b, b.size), "foreign magic");
    AGAIN(); b.data[4] = 9; CHECK(!opens(b, b.size), "unknown version");
    AGAIN(); b.data[6] = 0; reseal(b); CHECK(!opens(b, b.size), "no songs");
    AGAIN(); b.data[6] = 200; CHECK(!opens(b, b.size), "too many songs");
    AGAIN(); b.data[7] = 255; CHECK(!opens(b, b.size), "far too many songs");
    AGAIN(); put32(b.data + 8, 0xFFFFFFFF); CHECK(!opens(b, b.size), "size beyond the partition");
    AGAIN(); put32(b.data + 8, 4); CHECK(!opens(b, b.size), "size smaller than the table");
    AGAIN(); b.data[PACK_HEADER] ^= 1; CHECK(!opens(b, b.size), "table does not match its CRC");
    memset(b.data, 0xFF, b.size); CHECK(!opens(b, b.size), "erased flash");
    memset(b.data, 0, b.size); CHECK(!opens(b, b.size), "zeros");

    uint8_t *e2 = b.data + PACK_HEADER + PACK_ENTRY;    /* the second entry */
    AGAIN(); put32(e2 + PACK_TITLE, p.song[0].at + 4); reseal(b);
    CHECK(pack_open(&p, mem_read, &b, b.size) && p.count == 2 && p.dropped == 1, "overlapping songs");
    AGAIN(); put32(e2 + PACK_TITLE, 0); reseal(b);
    CHECK(pack_open(&p, mem_read, &b, b.size) && p.count == 2, "a song over the header");
    AGAIN(); put32(e2 + PACK_TITLE + 4, 0xFFFFFFF0); reseal(b);
    CHECK(pack_open(&p, mem_read, &b, b.size) && p.count == 2, "a length that wraps round");
    AGAIN(); put32(e2 + PACK_TITLE, 0xFFFFFFF0); reseal(b);
    CHECK(pack_open(&p, mem_read, &b, b.size) && p.count == 2, "an offset past the end");
    AGAIN(); put32(e2 + PACK_TITLE + 4, 0); reseal(b);
    CHECK(pack_open(&p, mem_read, &b, b.size) && p.count == 2, "an empty song");
    AGAIN(); memset(e2, 'a', PACK_TITLE); reseal(b);
    CHECK(pack_open(&p, mem_read, &b, b.size) && strlen(p.song[1].title) == PACK_TITLE - 1, "a title without an end");
    AGAIN(); memcpy(e2, "A\xf0\x9f\x8e\xb5" "B\n\0", 8); reseal(b);
    CHECK(pack_open(&p, mem_read, &b, b.size) && !strcmp(p.song[1].title, "AB"), "letters the font lacks");

    /* past the space songs may use: left out */
    blob_t big = { calloc(1, PACK_LIMIT + 4096), PACK_LIMIT + 4096 };
    memcpy(big.data, good.data, PACK_HEADER + 3 * PACK_ENTRY);
    put32(big.data + 8, big.size);
    put32(big.data + PACK_HEADER + 2 * PACK_ENTRY + PACK_TITLE, PACK_LIMIT - 100);
    put32(big.data + PACK_HEADER + 2 * PACK_ENTRY + PACK_TITLE + 4, 200);
    reseal(big);
    CHECK(pack_open(&p, mem_read, &big, big.size) && p.count == 2, "a song reaching into the kept space");
    free(big.data);

    AGAIN(); b.data[b.size - 1] ^= 1;
    CHECK(pack_open(&p, mem_read, &b, b.size), "damaged data is found at play time");
    library_t lib = pack_library(&p);
    lib.open(lib.ctx, 2);
    int r;
    while ((r = lib.check(lib.ctx)) == 0) { }
    CHECK(r == -1, "a damaged song passed its check");
    lib.open(lib.ctx, 0);
    while ((r = lib.check(lib.ctx)) == 0) { }
    CHECK(r == 1, "a sound song failed its check");
    free(b.data);
    free(good.data);
#undef AGAIN
}

/* ------------------------------------------------------------ playing */

static void test_decode(void)
{
    static const struct { int tone; float share; } CASE[] = {
        { MONO44, 1 }, { MONO48, 1 }, { STEREO44, .5f }, { STEREO48, .5f },
    };
    for (int rate = 44100; rate <= 48000; rate += 3900)
        for (int i = 0; i < 4; i++) {
            const int which[2] = { CASE[i].tone, LOW48 };
            CHECK(load(which, 2, rate), "tone %d did not load", i);
            static int16_t out[48000];
            CHECK(!music_playing(), "playing before anyone asked");
            run(out, rate / 10, rate);
            CHECK(peak(out, rate / 10) == 0 && !sound_busy(), "sound before play was pressed");
            music_play(0);
            run(out, rate / 2, rate);
            const float f = pitch(out + rate / 10, rate * 3 / 10, rate);
            CHECK(fabsf(f - 440) < 3, "case %d at %d: %.1f Hz", i, rate, f);
            const float want = 0.5f * CASE[i].share * SOUND_VOLUME_DEFAULT * 0.8f * FULL;
            const int p = peak(out + rate / 10, rate * 3 / 10);
            CHECK(fabsf((float)p - want) < want * .08f, "case %d at %d: peak %d, wanted %.0f", i, rate, p, want);
            /* it ends and the next one (220 Hz) starts by itself */
            run(out, rate / 2, rate);
            CHECK(music_track() == 1 && music_playing(), "case %d: did not go on to the next song", i);
            run(out, rate / 2, rate);
            CHECK(fabsf(pitch(out, rate / 2, rate) - 220) < 3, "case %d: next song %.1f Hz", i, pitch(out, rate / 2, rate));
            CHECK(sound_stream_dry() == 0, "case %d: ran dry %u times", i, sound_stream_dry());
        }
}

static void test_controls(void)
{
    const int which[3] = { LOW48, PULSE44, MONO44 };
    static int16_t whole[RATE], broken[RATE], gap[RATE];

    CHECK(load(which, 3, RATE), "load");
    CHECK(music_count() == 3 && !strcmp(music_title(2), "Tone 3") && !strcmp(music_about(1), "2 of 3"), "names");
    music_play(0);
    run(whole, RATE, RATE);

    /* paused and resumed: it goes on where it was */
    CHECK(load(which, 3, RATE), "load");
    music_play(0);
    run(broken, RATE / 2, RATE);
    music_pause();
    run(gap, RATE, RATE);
    CHECK(peak(gap + RATE / 50, RATE - RATE / 50) == 0, "not silent when paused");
    int big = 0;
    for (int i = 1; i < RATE / 50; i++)
        if (abs(gap[i] - gap[i - 1]) > big) big = abs(gap[i] - gap[i - 1]);
    CHECK(big < 700, "pause clicked: %d", big);
    run(gap, RATE, RATE);                /* the dancing level takes under 2 s to die away */
    CHECK(!sound_busy(), "still busy while paused");
    music_play(music_track());
    run(broken + RATE / 2, RATE / 2, RATE);
    /* the fade out used up a few ms of the song; after the fade in, the samples must line up again */
    int used = 0, off = RATE;
    for (int d = 0; d <= RATE / 100 && off; d++) {
        off = 0;
        for (int i = RATE / 2 + RATE / 50; i < RATE - RATE / 100; i++)
            if (abs(broken[i] - whole[i + d]) > 1) off++;
        used = d;
    }
    CHECK(off == 0 && used > 0, "did not resume in place: %d samples differ", off);

    /* next and previous while playing, without a click */
    CHECK(load(which, 3, RATE), "load");
    music_play(0);
    run(whole, RATE / 4, RATE);
    music_play(2);
    run(broken, RATE / 4, RATE);
    CHECK(music_track() == 2 && fabsf(pitch(broken + RATE / 10, RATE / 8, RATE) - 440) < 4, "next song: track %d, %.1f Hz, peak %d, dry %u",
          music_track(), pitch(broken + RATE / 10, RATE / 8, RATE), peak(broken + RATE / 10, RATE / 8), sound_stream_dry());
    big = 0;
    for (int i = 1; i < RATE / 10; i++)
        if (abs(broken[i] - broken[i - 1]) > big) big = abs(broken[i] - broken[i - 1]);
    CHECK(big < 1200, "changing song clicked: %d", big);
    music_play(0);
    run(broken, RATE / 4, RATE);
    CHECK(fabsf(pitch(broken + RATE / 10, RATE / 8, RATE) - 220) < 4, "previous starts that song again");

    /* chosen while paused: nothing sounds, and play starts that one */
    music_pause();
    run(gap, RATE / 10, RATE);
    music_select(2);
    run(gap, RATE / 4, RATE);
    CHECK(!music_playing() && peak(gap + RATE / 50, RATE / 5) == 0, "select made a sound");
    run(gap, RATE, RATE);
    run(gap, RATE, RATE);
    CHECK(!sound_busy() && peak(gap, RATE) == 0, "not at rest after choosing while paused");
    music_play(2);
    run(broken, RATE / 4, RATE);
    CHECK(fabsf(pitch(broken + RATE / 10, RATE / 8, RATE) - 440) < 4, "play after select");

    /* the end of the last one goes round to the first; a single song starts over */
    run(broken, RATE, RATE);
    CHECK(music_track() == 0 || music_track() == 1, "did not wrap: %d", music_track());
    const int one[1] = { MONO44 };
    CHECK(load(one, 1, RATE), "load one");
    music_play(0);
    for (int k = 0; k < 3; k++) {
        run(broken, RATE, RATE);
        CHECK(peak(broken, RATE) > 5000 && music_playing(), "one song stopped on pass %d", k);
    }
}

static void test_effects_and_level(void)
{
    const int loud[1] = { LOUD44 };
    static int16_t out[RATE], alone[RATE];

    CHECK(load(loud, 1, RATE), "load");
    sound_set_volume(1);
    music_play(0);
    run(out, RATE / 4, RATE);
    run(alone, RATE / 4, RATE);
    const int before = peak(alone, RATE / 4);
    for (int i = 0; i < 12; i++) sound_note(500 + 90.0f * i, 0.3f, WAVE_SQUARE, 1, 0, 0);
    run(out, RATE / 4, RATE);
    CHECK(peak(out, RATE / 4) < FULL, "clipped: %d", peak(out, RATE / 4));

    /* a quiet effect: the song is turned down under it, then comes back */
    CHECK(load(loud, 1, RATE), "load");
    music_play(0);
    run(out, RATE / 4, RATE);
    run(alone, RATE / 8, RATE);
    sound_note(40, 0.4f, WAVE_SINE, 0.001f, 0, 0);      /* all but inaudible itself */
    run(out, RATE / 4, RATE);
    const float ducked = (float)peak(out + RATE / 10, RATE / 10) / (float)peak(alone, RATE / 8);
    CHECK(fabsf(ducked - 0.45f) < .05f, "under an effect the song is at %.2f (full %d)", ducked, before);
    run(out, RATE / 2, RATE);
    CHECK(peak(out + RATE / 3, RATE / 8) > peak(alone, RATE / 8) * .97f, "the song did not come back up");

    /* quiet: no effect, so nothing to turn down for */
    sound_set_quiet(true);
    sound_note(600, 0.4f, WAVE_SINE, 0.3f, 0, 0);
    run(out, RATE / 8, RATE);
    CHECK(peak(out, RATE / 8) > peak(alone, RATE / 8) * .97f, "quiet turned the song down");

    /* the Brick dances to the song: tone for half a second, near silence for half a second */
    const int pulse[1] = { PULSE44 };
    CHECK(load(pulse, 1, RATE), "load");
    music_play(0);
    float on = 0, off = 1;
    for (int i = 0; i < 250; i++) {
        run(NULL, BLOCK, RATE);
        const float t = (float)(i + 1) * BLOCK / RATE, in = fmodf(t, 1);
        if (in > .1f && in < .4f && music_level() > on) on = music_level();
        if (in > .85f && in < .99f && t < 2.9f && music_level() < off) off = music_level();
    }
    CHECK(on > .8f && off < .35f, "level on beats %.2f, between %.2f", on, off);

    sound_set_volume(0);
    run(out, RATE / 4, RATE);
    CHECK(peak(out + RATE / 50, RATE / 5) == 0, "volume 0 is not silent");
}

static void test_bad_songs(void)
{
    static int16_t out[RATE];
    const int which[3] = { LOW48, MONO44, MONO48 };
    CHECK(load(which, 3, RATE), "load");
    loaded.data[pack.song[1].at + 100] ^= 0x55;
    music_play(0);
    run(out, RATE, RATE);
    run(out, RATE, RATE);
    CHECK(skips == 1 && last_skipped == 1 && music_track() != 1 && music_playing(),
          "damaged song: %d skips, track %d", skips, music_track());

    /* backwards past it stays backwards */
    CHECK(load(which, 3, RATE), "load");
    loaded.data[pack.song[1].at + 100] ^= 0x55;
    music_play(2);
    run(out, RATE / 8, RATE);
    music_play(1);
    run(out, RATE / 4, RATE);
    CHECK(music_track() == 0, "going back over a bad song landed on %d", music_track());

    CHECK(load(which, 3, RATE), "load");
    for (int i = 0; i < 3; i++) loaded.data[pack.song[i].at + 100] ^= 0x55;
    music_play(0);
    run(out, RATE, RATE);
    CHECK(skips == 3 && !music_playing(), "all damaged: %d skips, playing %d", skips, music_playing());
    music_play(music_track());
    run(out, RATE, RATE);
    CHECK(skips == 3 && !music_playing() && peak(out, RATE) == 0, "pressing play again on bad songs");

    /* passes its CRC but is not an MP3 */
    static uint8_t noise[200000], zeros[2000];
    for (size_t i = 0; i < sizeof noise; i++) noise[i] = (uint8_t)((i * 2654435761u) >> 13) & 0x7F;
    const blob_t mixed[3] = { { noise, sizeof noise }, { zeros, sizeof zeros }, tone[MONO44] };
    sound_reset();
    skips = 0;
    free(loaded.data);
    loaded = make_pack(mixed, 3);
    CHECK(pack_open(&pack, mem_read, &loaded, loaded.size), "open");
    const library_t lib = pack_library(&pack);
    free(player);
    player = player_init(malloc(player_size()), &lib, RATE, skipped);
    sound_set_songs(lib.count, lib.title, lib.ctx, ring, RING);
    music_play(0);
    run(out, RATE / 2, RATE);
    CHECK(skips == 2 && music_track() == 2 && peak(out, RATE / 2) > 5000, "noise and zeros: %d skips, track %d", skips, music_track());
}

static uint32_t rnd(uint32_t *seed)
{
    *seed = *seed * 1103515245u + 12345u;
    return *seed >> 16;
}

/* Damaged and random input straight into the player: it must neither crash nor stick. */
static void test_fuzz(void)
{
    static uint8_t data[20000];
    uint32_t seed = 1;
    for (int round = 0; round < 1500; round++) {
        const blob_t *from = &tone[rnd(&seed) % 4];
        uint32_t n = from->size < sizeof data ? from->size : sizeof data;
        memcpy(data, from->data, n);
        if (round % 5 == 0)
            for (uint32_t i = 0; i < n; i++) data[i] = (uint8_t)rnd(&seed);
        else
            for (int k = 0, hits = 1 + (int)(rnd(&seed) % 60); k < hits; k++) {
                const uint32_t at = rnd(&seed) % n;
                data[at] = (uint8_t)rnd(&seed);
            }
        if (round % 7 == 0) n = 1 + rnd(&seed) % n;
        if (round % 11 == 0) memcpy(data, "ID3\3\0\0\x7f\x7f\x7f\x7f", n < 10 ? n : 10);
        const blob_t song = { data, n };
        sound_reset();
        free(loaded.data);
        loaded = make_pack(&song, 1);
        if (!pack_open(&pack, mem_read, &loaded, loaded.size)) continue;
        const library_t lib = pack_library(&pack);
        free(player);
        player = player_init(malloc(player_size()), &lib, RATE, skipped);
        sound_set_songs(1, lib.title, lib.ctx, ring, RING);
        music_play(0);
        int16_t out[BLOCK];
        for (int i = 0; i < 40; i++) {
            decode();
            sound_render(out, BLOCK, RATE);
        }
    }
    CHECK(true, "fuzz finished");
}

static atomic_bool s_stop;

static void *speaker(void *arg)
{
    (void)arg;
    static int16_t out[BLOCK];
    while (!atomic_load(&s_stop)) sound_render(out, BLOCK, RATE);
    return NULL;
}

static void *decoder(void *arg)
{
    (void)arg;
    while (!atomic_load(&s_stop)) player_step(player);
    return NULL;
}

/* The three tasks of the device at once; run under -fsanitize=thread to look for races. */
static void test_three_tasks(void)
{
    const int which[3] = { LOW48, MONO44, STEREO48 };
    CHECK(load(which, 3, RATE), "load");
    pthread_t a, d;
    CHECK(!pthread_create(&a, NULL, speaker, NULL) && !pthread_create(&d, NULL, decoder, NULL), "threads");
    for (int i = 0; i < 400000; i++) {
        if (i % 7001 == 0) music_play((i / 7001) % 3);
        if (i % 17003 == 9000) music_pause();
        if (i % 23011 == 100) music_select(i % 3);
        if (i % 3001 == 0) sound_note(440, 0.05f, WAVE_TRIANGLE, 0.2f, 0, 0);
        if (i % 50021 == 0) sound_set_volume((float)(i % 11) / 10);
        (void)music_level();
        (void)sound_busy();
        (void)music_title(music_track());
    }
    atomic_store(&s_stop, true);
    pthread_join(a, NULL);
    pthread_join(d, NULL);
    CHECK(music_track() >= 0 && music_track() < 3, "track after the race");
}

static const char *any_title(void *ctx, int i)
{
    (void)ctx, (void)i;
    return "A song";
}

static void test_without_songs(void)
{
    sound_reset();
    /* loading is given up: the songs are taken back and the tunes are there again */
    static int16_t unused[16];
    sound_set_songs(2, any_title, NULL, unused, 16);
    CHECK(music_count() == 2, "two songs");
    sound_set_songs(0, NULL, NULL, NULL, 0);
    CHECK(music_count() == MUSIC_TRACKS && !music_title(0) && sound_stream_room(sound_song()) < 0, "back to the tunes");
    CHECK(music_count() == MUSIC_TRACKS && !music_title(0) && !music_about(0), "tunes");
    CHECK(sound_stream_room(sound_song()) < 0 && !sound_stream_done(sound_song()), "no stream without songs");
    static int16_t out[RATE];
    music_play(0);
    sound_render(out, RATE, RATE);
    CHECK(peak(out, RATE) > 500, "the tunes are silent");
}

int main(void)
{
    load_tones();
    test_pack();
    test_decode();
    test_controls();
    test_effects_and_level();
    test_bad_songs();
    test_without_songs();
    test_fuzz();
    test_three_tasks();
    printf("music: %d checks, %d failed\n", checks, failures);
    free(player);
    free(loaded.data);
    for (int i = 0; i < TONES; i++) free(tone[i].data);
    return failures ? 1 : 0;
}
