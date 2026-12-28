#include "sound.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

/* As in the mock: the output is volume x 0.5, a note rises for 10 ms and dies away to 0.0001. */
#define MASTER_AT_FULL 0.5f
#define ATTACK_S 0.010f
#define SILENT_LEVEL 0.0001f
#define TAIL_S 0.003f           /* the last bit goes to exactly zero, so nothing clicks */
#define GAIN_RAMP_S 0.010f      /* volume and quiet glide over this long */
#define LIMIT_KNEE 0.7f         /* below this nothing is changed */
#define LEVEL_DECAY 3.71f       /* per second; the mock takes 6% off every 1/60 s */
#define EDGED_WAVE_SCALE 0.855f /* the browser plays square and saw this much softer than full scale */

#define FX_VOICES 12
#define POP_VOICES 3            /* after the others in s_fx */
#define MUSIC_VOICES 6
#define QUEUE 32                /* must be a power of two */

/* Loaded songs */
#define SONG_AT_FULL 0.8f       /* a song at full volume; make_songs.py leaves peaks near full scale */
#define DUCK 0.45f              /* the song under an effect, about 7 dB down */
#define DUCK_DOWN_S 0.02f
#define DUCK_UP_S 0.25f
#define PRIME_S 0.1f            /* this much waiting before a song starts, so it does not stutter */
#define LEVEL_WINDOW 1024       /* samples looked at together for the Brick's dancing */
#define LEVEL_QUIET 200.0f      /* softer than this is silence */

/* What the Brick says */
#define SAY_AT_FULL 1.0f        /* at full volume, as loud as it was made */
#define UNDER_SAY .12f          /* music under it, about 18 dB down */
#define UNDER_DOWN_S 0.15f
#define UNDER_UP_S 0.4f
#define SAY_CUT_S 0.008f
#define SAY_WINDOW 512
#define HUSH_S 0.12f

enum { SAY_IDLE, SAY_ON, SAY_CUT };

typedef struct {
    float hz, seconds, level, delay, to_hz;
    wave_t wave;
    bool pop;
} note_t;

typedef struct {
    bool on;
    wave_t wave;
    int wait;                   /* samples before it starts */
    int age, attack, length, tail;
    float phase, step, slide;   /* phase 0..1, step per sample, slide multiplies the step */
    float amp, rise, fall;
    float last;                 /* what it last added, to hide the jump if its place is taken */
} voice_t;

/* The mock's TRK: eight steps in a loop, one every `beat` seconds. */
typedef struct {
    float notes[8];
    float beat;
} song_t;

static const song_t SONGS[MUSIC_TRACKS] = {
    /* Low tide:       A3 C4 E4 G4 E4 C4 D4 F4 */
    { { 220, 262, 330, 392, 330, 262, 294, 349 }, 0.42f },
    /* Brick by brick: C4 E4 G4 C5 A4 G4 E4 D4 */
    { { 262, 330, 392, 523, 440, 392, 330, 294 }, 0.24f },
    /* Desert drive:   G3 A#3 D4 F4 D4 G4 F4 A#3 */
    { { 196, 233, 294, 349, 294, 392, 349, 233 }, 0.32f },
};

/* ---- set at start-up ---- */
static int s_songs;                         /* 0: the tunes */
static const char *(*s_title)(void *ctx, int i);
static void *s_title_ctx;
static int16_t *s_ring;
static uint32_t s_ring_len;

/* ---- the songs' samples on their way: written by the decoding task, read by the audio task ---- */
static atomic_uint s_ring_w, s_ring_r;      /* r is the audio task's */
static atomic_uint s_ring_for;              /* the selection the waiting samples belong to */
static atomic_bool s_ring_ended;
static atomic_uint s_dry;
static unsigned s_ring_heard = UINT32_MAX;  /* audio task only, from here on */
static bool s_primed;
static float s_song_gain, s_duck = 1, s_square_sum, s_loudest;
static int s_square_count;

/* ---- what the Brick says: written by one task, read by the audio task ---- */
static int16_t *s_say;
static uint32_t s_say_size;
static atomic_uint s_say_w, s_say_r;
static atomic_int s_say_state;
static atomic_bool s_say_ended, s_hush;
static atomic_int s_say_level;              /* thousandths */
static float s_say_gain, s_under = 1, s_hushed = 1, s_say_squares;
static int s_say_count;
static bool s_say_primed;

/* ---- written by the drawing task ---- */
static note_t s_queue[QUEUE];
static atomic_uint s_head, s_tail;          /* head: drawing task; tail: audio task */
static _Atomic int s_volume = 600;          /* thousandths */
static _Atomic int s_whirr_hz, s_whirr_level;       /* level in ten-thousandths */
static atomic_uint s_whirr_seq;             /* goes up with every call */
static atomic_bool s_quiet, s_playing;
static atomic_uint s_song;                  /* bits 0-7 the track, the rest counts changes of track */

/* ---- written by the audio task ---- */
static atomic_uint s_whirr_heard;
static atomic_int s_level;                  /* thousandths */
static atomic_bool s_sounding;

static voice_t s_fx[FX_VOICES + POP_VOICES], s_music[MUSIC_VOICES];
static float s_master, s_fx_gain = 1, s_declick;
static float s_whirr_amp, s_whirr_phase, s_whirr_pitch;
static int s_whirr_left;                    /* samples it still has to run */
static unsigned s_heard_song;
static int s_step, s_to_beat;
static float s_beat_level;
static float s_sine[257];
static bool s_sine_ready;

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* ------------------------------------------------------------ the drawing task's side */

static void queue_note(float hz, float seconds, wave_t wave, float level, float delay, float to_hz, bool pop)
{
    if (atomic_load(&s_quiet) || atomic_load(&s_volume) == 0) return;
    if (!isfinite(hz) || !isfinite(seconds) || !isfinite(level) || !isfinite(delay) || !isfinite(to_hz)) return;
    if (hz <= 0 || level <= SILENT_LEVEL || seconds <= 0) return;

    const unsigned head = atomic_load_explicit(&s_head, memory_order_relaxed);
    const unsigned tail = atomic_load_explicit(&s_tail, memory_order_acquire);
    if (head - tail >= QUEUE) return;       /* full: drop it rather than wait */
    s_queue[head % QUEUE] = (note_t){
        .hz = hz, .seconds = clampf(seconds, 0.02f, 10), .level = clampf(level, 0, 1),
        .delay = clampf(delay, 0, 10), .to_hz = to_hz, .wave = wave, .pop = pop,
    };
    atomic_store_explicit(&s_head, head + 1, memory_order_release);
}

void sound_note(float hz, float seconds, wave_t wave, float level, float delay, float to_hz)
{
    queue_note(hz, seconds, wave, level, delay, to_hz, false);
}

void sound_pop(float hz, float delay) { queue_note(hz, .05f, WAVE_SQUARE, .14f, delay, 80, true); }

void sound_whirr(float hz, float level)
{
    if (atomic_load(&s_quiet) || atomic_load(&s_volume) == 0 || !isfinite(hz) || !isfinite(level)) return;
    atomic_store(&s_whirr_hz, (int)clampf(hz, 30, 2000));
    atomic_store(&s_whirr_level, (int)(clampf(level, 0, .2f) * 10000));
    atomic_fetch_add(&s_whirr_seq, 1);
}

void sound_set_volume(float v)
{
    if (!isfinite(v)) return;
    atomic_store(&s_volume, (int)lroundf(clampf(v, 0, 1) * 1000));
}

float sound_volume(void) { return (float)atomic_load(&s_volume) / 1000; }

void sound_set_quiet(bool quiet) { atomic_store(&s_quiet, quiet); }

int music_count(void) { return s_songs ? s_songs : MUSIC_TRACKS; }

const char *music_title(int i)
{
    return s_songs && i >= 0 && i < s_songs ? s_title(s_title_ctx, i) : NULL;
}

const char *music_about(int i)
{
    static char line[32];
    if (!s_songs || i < 0 || i >= s_songs) return NULL;
    snprintf(line, sizeof line, "%d of %d", i + 1, s_songs);
    return line;
}

void sound_set_songs(int count, const char *(*title)(void *ctx, int i), void *ctx, int16_t *ring, uint32_t ring_len)
{
    if (!count) {                   /* back to the built-in tunes: nothing may be reading the ring */
        s_songs = 0;
        s_ring = NULL;
        s_ring_len = 0;
        return;
    }
    if (count < 0 || !title || !ring || ring_len < 2 || (ring_len & (ring_len - 1))) return;
    s_songs = count > 255 ? 255 : count;
    s_title = title;
    s_title_ctx = ctx;
    s_ring = ring;
    s_ring_len = ring_len;
    atomic_store(&s_ring_for, UINT32_MAX);
}

void music_select(int track)
{
    if (track < 0 || track >= music_count()) return;
    unsigned song = atomic_load(&s_song);
    while ((int)(song & 0xff) != track)
        if (atomic_compare_exchange_weak(&s_song, &song, ((song | 0xff) + 1) | (unsigned)track)) break;
}

/* ------------------------------------------------------------ the decoding task's side */

uint32_t sound_song(void) { return atomic_load(&s_song); }

int sound_stream_room(uint32_t song)
{
    if (!s_songs) return -1;
    const unsigned w = atomic_load(&s_ring_w), r = atomic_load_explicit(&s_ring_r, memory_order_acquire);
    if (atomic_load(&s_ring_for) != song) {
        /* wait until the audio task has let go of the other song's samples */
        if (r != w || atomic_load(&s_song) != song) return -1;
        atomic_store(&s_ring_ended, false);
        atomic_store_explicit(&s_ring_for, song, memory_order_release);
    }
    return (int)(s_ring_len - (w - r));
}

void sound_stream_write(uint32_t song, const int16_t *s, int n)
{
    if (!s_songs || atomic_load(&s_ring_for) != song || n <= 0) return;
    unsigned w = atomic_load_explicit(&s_ring_w, memory_order_relaxed);
    const unsigned room = s_ring_len - (w - atomic_load_explicit(&s_ring_r, memory_order_acquire));
    if ((unsigned)n > room) n = (int)room;
    for (int i = 0; i < n; i++) s_ring[w++ & (s_ring_len - 1)] = s[i];
    atomic_store_explicit(&s_ring_w, w, memory_order_release);
}

void sound_stream_end(uint32_t song)
{
    if (atomic_load(&s_ring_for) == song) atomic_store_explicit(&s_ring_ended, true, memory_order_release);
}

bool sound_stream_done(uint32_t song)
{
    return atomic_load(&s_ring_for) == song && atomic_load(&s_ring_ended)
           && atomic_load(&s_ring_r) == atomic_load(&s_ring_w);
}

void sound_stream_skip(uint32_t song, int step)
{
    const int count = music_count();
    const int next = (((int)(song & 0xff) + (step < 0 ? -1 : 1)) % count + count) % count;
    unsigned expected = song;
    /* the change count moves even with one song, so that it starts over */
    atomic_compare_exchange_strong(&s_song, &expected, ((song | 0xff) + 1) | (unsigned)next);
}

unsigned sound_stream_dry(void) { return atomic_load(&s_dry); }

void music_play(int track)
{
    if (track < 0 || track >= music_count()) return;
    music_select(track);
    atomic_store(&s_playing, true);
}

void music_pause(void) { atomic_store(&s_playing, false); }
bool music_playing(void) { return atomic_load(&s_playing); }
int music_track(void) { return (int)(atomic_load(&s_song) & 0xff); }
float music_level(void) { return (float)atomic_load(&s_level) / 1000; }

void sound_say_set(int16_t *ring, uint32_t ring_len)
{
    if (!ring || ring_len < 2 || (ring_len & (ring_len - 1))) return;
    s_say = ring;
    s_say_size = ring_len;
}

bool sound_say_begin(void)
{
    if (!s_say || atomic_load(&s_say_state) != SAY_IDLE) return false;
    atomic_store(&s_say_ended, false);
    atomic_store_explicit(&s_say_w, atomic_load(&s_say_r), memory_order_release);
    atomic_store_explicit(&s_say_state, SAY_ON, memory_order_release);
    return true;
}

int sound_say_room(void)
{
    if (atomic_load(&s_say_state) != SAY_ON) return 0;
    return (int)(s_say_size - (atomic_load(&s_say_w) - atomic_load_explicit(&s_say_r, memory_order_acquire)));
}

void sound_say_write(const int16_t *s, int n)
{
    const int room = sound_say_room();
    if (n > room) n = room;
    if (n <= 0) return;
    unsigned w = atomic_load_explicit(&s_say_w, memory_order_relaxed);
    for (int i = 0; i < n; i++) s_say[w++ & (s_say_size - 1)] = s[i];
    atomic_store_explicit(&s_say_w, w, memory_order_release);
}

void sound_say_end(void) { atomic_store_explicit(&s_say_ended, true, memory_order_release); }

void sound_say_stop(void)
{
    int on = SAY_ON;
    atomic_compare_exchange_strong(&s_say_state, &on, SAY_CUT);
}

bool sound_say_active(void) { return atomic_load(&s_say_state) != SAY_IDLE; }

void sound_say_drop(void)
{
    atomic_store(&s_say_r, atomic_load(&s_say_w));
    atomic_store(&s_say_level, 0);
    s_say_gain = s_say_squares = 0;
    s_say_count = 0;
    atomic_store(&s_say_state, SAY_IDLE);
}
unsigned sound_say_left(void) { return atomic_load(&s_say_w) - atomic_load(&s_say_r); }
float sound_say_level(void) { return (float)atomic_load(&s_say_level) / 1000; }
void sound_hush(bool on) { atomic_store(&s_hush, on); }

bool sound_busy(void)
{
    return atomic_load(&s_say_state) != SAY_IDLE
           || atomic_load(&s_playing) || atomic_load(&s_sounding) || atomic_load(&s_level) > 0
           || atomic_load(&s_whirr_seq) != atomic_load(&s_whirr_heard)
           || atomic_load(&s_head) != atomic_load(&s_tail)
           /* another song was chosen while paused: its predecessor's samples have to be dropped */
           || (s_songs && atomic_load(&s_ring_for) != atomic_load(&s_song)
               && atomic_load(&s_ring_r) != atomic_load(&s_ring_w));
}

void sound_reset(void)
{
    atomic_store(&s_head, 0);
    atomic_store(&s_tail, 0);
    atomic_store(&s_volume, (int)lroundf(SOUND_VOLUME_DEFAULT * 1000));
    atomic_store(&s_quiet, false);
    atomic_store(&s_playing, false);
    atomic_store(&s_song, 0);
    atomic_store(&s_level, 0);
    atomic_store(&s_sounding, false);
    memset(s_fx, 0, sizeof s_fx);
    atomic_store(&s_whirr_seq, 0);
    atomic_store(&s_whirr_heard, 0);
    s_whirr_amp = s_whirr_phase = s_whirr_pitch = 0;
    s_whirr_left = 0;
    memset(s_music, 0, sizeof s_music);
    s_master = 0;
    s_fx_gain = 1;
    s_declick = 0;
    s_heard_song = 0;
    s_step = 0;
    s_to_beat = 0;
    s_beat_level = 0;
    s_songs = 0;
    s_title = NULL;
    s_ring = NULL;
    s_ring_len = 0;
    atomic_store(&s_ring_w, 0);
    atomic_store(&s_ring_r, 0);
    atomic_store(&s_ring_for, UINT32_MAX);
    atomic_store(&s_ring_ended, false);
    atomic_store(&s_dry, 0);
    s_say = NULL;
    s_say_size = 0;
    atomic_store(&s_say_w, 0);
    atomic_store(&s_say_r, 0);
    atomic_store(&s_say_state, SAY_IDLE);
    atomic_store(&s_say_ended, false);
    atomic_store(&s_say_level, 0);
    atomic_store(&s_hush, false);
    s_say_gain = s_say_squares = 0;
    s_under = s_hushed = 1;
    s_say_count = 0;
    s_say_primed = false;
    s_ring_heard = UINT32_MAX;
    s_primed = false;
    s_song_gain = 0;
    s_duck = 1;
    s_square_sum = s_loudest = 0;
    s_square_count = 0;
}

/* ------------------------------------------------------------ the audio task's side */

/* A free voice, or else the one nearest its end. */
static voice_t *take_voice(voice_t *v, int count)
{
    voice_t *best = &v[0];
    int least = 0x7fffffff;
    for (int i = 0; i < count; i++) {
        if (!v[i].on) return &v[i];
        const int left = v[i].wait + v[i].length - v[i].age;
        if (left < least) least = left, best = &v[i];
    }
    s_declick += best->last;    /* carry its value over and let it fade, so there is no jump */
    return best;
}

static void voice_start(voice_t *v, int count, const note_t *n, int rate)
{
    voice_t *s = take_voice(v, count);
    const float top = 0.45f * (float)rate;
    const float hz = clampf(n->hz, 20, top);
    *s = (voice_t){ .on = true, .wave = n->wave };
    s->wait = (int)(n->delay * (float)rate);
    s->length = (int)(n->seconds * (float)rate);
    s->attack = (int)(ATTACK_S * (float)rate);
    if (s->attack > s->length / 2) s->attack = s->length / 2;
    if (s->attack < 1) s->attack = 1;
    s->tail = (int)(TAIL_S * (float)rate);
    if (s->tail < 1) s->tail = 1;
    s->step = hz / (float)rate;
    s->slide = n->to_hz > 0 ? powf(clampf(n->to_hz, 20, top) / hz, 1.0f / (float)s->length) : 1;
    s->amp = SILENT_LEVEL;
    s->rise = powf(n->level / SILENT_LEVEL, 1.0f / (float)s->attack);
    const int rest = s->length - s->attack > 0 ? s->length - s->attack : 1;
    s->fall = powf(SILENT_LEVEL / n->level, 1.0f / (float)rest);
}

/* Smooths the one hard jump of a square or saw wave, so high notes do not turn harsh. */
static float blep(float t, float dt)
{
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1;
    }
    if (t > 1 - dt) {
        t = (t - 1) / dt;
        return t * t + t + t + 1;
    }
    return 0;
}

static float wave_at(wave_t wave, float p, float step)
{
    switch (wave) {
    case WAVE_SINE: {
        const float x = p * 256;
        const int i = (int)x;
        return s_sine[i] + (s_sine[i + 1] - s_sine[i]) * (x - (float)i);
    }
    case WAVE_SQUARE:
        return EDGED_WAVE_SCALE * ((p < 0.5f ? 1.0f : -1.0f) + blep(p, step) - blep(p < 0.5f ? p + 0.5f : p - 0.5f, step));
    case WAVE_SAW: {
        const float q = p < 0.5f ? p + 0.5f : p - 0.5f;     /* starts at 0, like the browser's */
        return EDGED_WAVE_SCALE * (2 * q - 1 - blep(q, step));
    }
    default:    /* triangle: 0, up to 1, down to -1 */
        return p < 0.25f ? 4 * p : p < 0.75f ? 2 - 4 * p : 4 * p - 4;
    }
}

static float voice_next(voice_t *v)
{
    if (v->wait > 0) {
        v->wait--;
        return 0;
    }
    float amp = v->amp;
    const int left = v->length - v->age;
    if (left < v->tail) amp *= (float)(left - 1) / (float)v->tail;
    const float out = wave_at(v->wave, v->phase, v->step) * amp;

    v->amp *= v->age < v->attack ? v->rise : v->fall;
    v->phase += v->step;
    if (v->phase >= 1) v->phase -= 1;
    v->step *= v->slide;
    if (++v->age >= v->length) v->on = false;
    v->last = v->on ? out : 0;
    return out;
}

static float soft_limit(float x)
{
    const float a = fabsf(x);
    if (a <= LIMIT_KNEE) return x;
    const float room = 1 - LIMIT_KNEE, over = (a - LIMIT_KNEE) / room;
    const float y = LIMIT_KNEE + room * over / (1 + over);      /* never reaches 1 */
    return x < 0 ? -y : y;
}

static float glide(float now, float want, float step)
{
    if (now < want) return now + step < want ? now + step : want;
    return now - step > want ? now - step : want;
}

/* One step of the song, as the mock's tick() plays it. */
static void beat(const song_t *k, int step, int rate)
{
    const float f = k->notes[step];
    note_t n = { .hz = f, .seconds = k->beat * 1.8f, .level = 0.22f, .wave = WAVE_TRIANGLE };
    voice_start(s_music, MUSIC_VOICES, &n, rate);
    if (step % 2 == 0) {
        n = (note_t){ .hz = f / 2, .seconds = k->beat * 2, .level = 0.25f, .wave = WAVE_SINE };
        voice_start(s_music, MUSIC_VOICES, &n, rate);
    }
    if (step % 4 == 2) {
        n = (note_t){ .hz = f * 2, .seconds = 0.08f, .level = 0.04f, .wave = WAVE_SQUARE };
        voice_start(s_music, MUSIC_VOICES, &n, rate);
    }
}

void sound_render(int16_t *out, int frames, int rate)
{
    if (!out || frames <= 0) return;
    if (rate < 8000) {
        memset(out, 0, (size_t)frames * sizeof *out);
        return;
    }
    if (!s_sine_ready) {
        for (int i = 0; i <= 256; i++) s_sine[i] = sinf((float)i * 6.28318531f / 256);
        s_sine_ready = true;
    }

    unsigned tail = atomic_load_explicit(&s_tail, memory_order_relaxed);
    const unsigned head = atomic_load_explicit(&s_head, memory_order_acquire);
    for (; tail != head; tail++) {
        const note_t *n = &s_queue[tail % QUEUE];
        if (n->pop) voice_start(s_fx + FX_VOICES, POP_VOICES, n, rate);
        else voice_start(s_fx, FX_VOICES, n, rate);
    }

    const unsigned whirr = atomic_load(&s_whirr_seq);
    if (whirr != atomic_load_explicit(&s_whirr_heard, memory_order_relaxed)) {
        atomic_store(&s_whirr_heard, whirr);
        s_whirr_left = rate / 4;
    }
    const float whirr_hz = (float)atomic_load(&s_whirr_hz), whirr_full = (float)atomic_load(&s_whirr_level) / 10000;
    const float whirr_step = .05f / (.15f * (float)rate);

    /* read the ring's owner before the selection, so a newer song is never taken for an old one */
    const unsigned ring_for = atomic_load_explicit(&s_ring_for, memory_order_acquire);
    const unsigned song = atomic_load(&s_song);
    if (song != s_heard_song) {
        s_heard_song = song;
        s_step = 0;
        s_to_beat = 0;
    }
    const song_t *k = &SONGS[(song & 0xff) % MUSIC_TRACKS];
    const bool playing = atomic_load(&s_playing);
    const bool tunes = playing && !s_songs;

    const bool ended = atomic_load_explicit(&s_ring_ended, memory_order_acquire);
    unsigned ring_w = atomic_load_explicit(&s_ring_w, memory_order_acquire);
    unsigned ring_r = atomic_load_explicit(&s_ring_r, memory_order_relaxed);
    /* The decoder may have taken the empty ring for a new song since its owner was read, so what is
       in it by now is not the old one's to play or drop: leave it for the next block. */
    if (atomic_load_explicit(&s_ring_for, memory_order_acquire) != ring_for) ring_w = ring_r;
    const bool current = s_songs && ring_for == song;
    if (current) {
        if (ring_for != s_ring_heard) {
            s_ring_heard = ring_for;
            s_primed = false;
            s_loudest = s_square_sum = 0;
            s_square_count = 0;
        }
        if (ended || ring_w - ring_r >= (unsigned)(PRIME_S * (float)rate)) s_primed = true;
    }
    if (!tunes) s_to_beat = 0;            /* so it goes on at once when started again */

    const float master = sound_volume() * MASTER_AT_FULL;
    const float fx_gain = atomic_load(&s_quiet) ? 0 : 1;
    const float ramp = 1 / (GAIN_RAMP_S * (float)rate);
    const float level_fall = expf(-LEVEL_DECAY / (float)rate);
    const float declick_fall = expf(-1 / (0.004f * (float)rate));
    const float song_full = sound_volume() * SONG_AT_FULL;
    const float duck_down = (1 - DUCK) / (DUCK_DOWN_S * (float)rate), duck_up = (1 - DUCK) / (DUCK_UP_S * (float)rate);

    const int say_state = atomic_load_explicit(&s_say_state, memory_order_acquire);
    const bool say_ended = atomic_load_explicit(&s_say_ended, memory_order_acquire);
    const unsigned say_w = atomic_load_explicit(&s_say_w, memory_order_acquire);
    unsigned say_r = atomic_load_explicit(&s_say_r, memory_order_relaxed);
    if (say_state == SAY_IDLE) s_say_primed = false;
    else if (say_ended || say_w - say_r >= (unsigned)(PRIME_S * (float)rate)) s_say_primed = true;
    const float say_full = say_state == SAY_ON ? sound_volume() * SAY_AT_FULL : 0;
    const float say_step = 1 / (SAY_CUT_S * (float)rate);
    const float under_want = say_state == SAY_ON ? UNDER_SAY : 1;
    const float under_step = (1 - UNDER_SAY) / ((say_state == SAY_ON ? UNDER_DOWN_S : UNDER_UP_S) * (float)rate);
    const float hush_want = atomic_load(&s_hush) ? 0 : 1, hush_step = 1 / (HUSH_S * (float)rate);

    for (int i = 0; i < frames; i++) {
        if (tunes && s_to_beat-- <= 0) {
            beat(k, s_step, rate);
            s_step = (s_step + 1) % 8;
            s_to_beat = (int)lroundf(k->beat * (float)rate) - 1;
            s_beat_level = 1;
        }
        s_master = glide(s_master, master, ramp * MASTER_AT_FULL);
        s_fx_gain = glide(s_fx_gain, fx_gain, ramp);

        float fx = 0, music = 0;
        bool effect = false;
        for (int v = 0; v < FX_VOICES + POP_VOICES; v++)
            if (s_fx[v].on) {
                effect |= s_fx[v].wait == 0;
                fx += voice_next(&s_fx[v]);
            }
        for (int v = 0; v < MUSIC_VOICES; v++)
            if (s_music[v].on) music += voice_next(&s_music[v]);

        if (s_whirr_left > 0) s_whirr_left--;
        s_whirr_amp = glide(s_whirr_amp, s_whirr_left > 0 ? whirr_full : 0, whirr_step);
        if (s_whirr_amp > 0) {
            s_whirr_pitch += (whirr_hz - s_whirr_pitch) * .0008f;
            s_whirr_phase += s_whirr_pitch / (float)rate;
            s_whirr_phase -= (float)(int)s_whirr_phase;
            fx += (4 * fabsf(s_whirr_phase - .5f) - 1) * s_whirr_amp;
        }

        float from_song = 0;
        if (s_songs) {
            /* A paused or replaced song fades out; only then does it stop being read. */
            const bool want = playing && current && s_primed;
            s_song_gain = glide(s_song_gain, want ? song_full : 0, ramp);
            s_duck = glide(s_duck, effect && fx_gain > 0 ? DUCK : 1, effect ? duck_down : duck_up);
            if (s_song_gain > 0 || want) {
                if (ring_r != ring_w) {
                    const float v = s_ring[ring_r++ & (s_ring_len - 1)];
                    from_song = v / 32768 * s_song_gain * s_duck;
                    s_square_sum += v * v;
                    if (++s_square_count == LEVEL_WINDOW) {
                        /* how loud this moment is against the loudest of the last seconds */
                        const float rms = sqrtf(s_square_sum / LEVEL_WINDOW);
                        s_loudest = rms > s_loudest * 0.995f ? rms : s_loudest * 0.995f;
                        const float part = rms > LEVEL_QUIET ? rms / s_loudest : 0;
                        if (part * part * part > s_beat_level) s_beat_level = part * part * part;
                        s_square_sum = 0;
                        s_square_count = 0;
                    }
                } else if (want && !ended) {
                    atomic_fetch_add(&s_dry, 1);
                    s_primed = false;       /* gather a little again before going on */
                }
            }
        }

        float said = 0;
        if (say_state != SAY_IDLE) {
            s_say_gain = glide(s_say_gain, say_full, say_step);
            if (s_say_primed && say_r != say_w) {
                /* the last few samples die away: a voice cut off part way through a wave would click */
                const float last = say_ended ? clampf((float)(say_w - say_r) * say_step, 0, 1) : 1;
                const float v = s_say[say_r++ & (s_say_size - 1)];
                said = v / 32768 * s_say_gain * last;
                s_say_squares += v * v;
                if (++s_say_count == SAY_WINDOW) {
                    /* speech has its peaks far over its loudness: a quarter of full scale is loud */
                    atomic_store(&s_say_level, (int)(clampf(sqrtf(s_say_squares / SAY_WINDOW) / 8000, 0, 1) * 1000));
                    s_say_squares = 0;
                    s_say_count = 0;
                }
            }
        }
        s_under = glide(s_under, under_want, under_step);
        s_hushed = glide(s_hushed, hush_want, hush_step);

        const float x = soft_limit(((music * s_under + fx * s_fx_gain + s_declick) * s_master + from_song * s_under
                                    + said) * s_hushed);
        out[i] = (int16_t)lrintf(x * 32767);
        s_declick *= declick_fall;
        if (fabsf(s_declick) < 1e-5f) s_declick = 0;
        s_beat_level *= level_fall;
    }

    if (say_state != SAY_IDLE) {
        /* played out, or cut and faded: the rest is dropped, and the writer may begin again */
        const bool cut = say_state == SAY_CUT && (s_say_gain == 0 || say_r == say_w);
        if (cut || (say_state == SAY_ON && say_ended && say_r == say_w)) {
            if (cut) say_r = atomic_load(&s_say_w);
            atomic_store_explicit(&s_say_r, say_r, memory_order_release);
            atomic_store(&s_say_level, 0);
            s_say_gain = s_say_squares = 0;
            s_say_count = 0;
            int was = say_state;
            atomic_compare_exchange_strong(&s_say_state, &was, SAY_IDLE);
        } else {
            atomic_store_explicit(&s_say_r, say_r, memory_order_release);
        }
    }

    /* what belongs to a song no longer chosen is dropped once it has faded */
    if (s_songs && !current && s_song_gain == 0) ring_r = ring_w;
    atomic_store_explicit(&s_ring_r, ring_r, memory_order_release);

    bool sounding = s_declick != 0 || (s_song_gain > 0 && ring_r != ring_w) || s_whirr_amp > 0 || s_whirr_left > 0;
    for (int v = 0; v < FX_VOICES + POP_VOICES; v++) sounding |= s_fx[v].on;
    for (int v = 0; v < MUSIC_VOICES; v++) sounding |= s_music[v].on;
    atomic_store(&s_sounding, sounding);
    atomic_store(&s_level, s_beat_level < 0.001f ? 0 : (int)lroundf(s_beat_level * 1000));
    atomic_store_explicit(&s_tail, tail, memory_order_release);
}
