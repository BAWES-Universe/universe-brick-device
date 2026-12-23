#include "sound.h"

#include <math.h>
#include <stdatomic.h>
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
#define MUSIC_VOICES 6
#define QUEUE 32                /* must be a power of two */

typedef struct {
    float hz, seconds, level, delay, to_hz;
    wave_t wave;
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

/* ---- written by the drawing task ---- */
static note_t s_queue[QUEUE];
static atomic_uint s_head, s_tail;          /* head: drawing task; tail: audio task */
static _Atomic int s_volume = 600;          /* thousandths */
static atomic_bool s_quiet, s_playing;
static atomic_uint s_song;                  /* bits 0-7 the track, the rest counts changes of track */

/* ---- written by the audio task ---- */
static atomic_int s_level;                  /* thousandths */
static atomic_bool s_sounding;

static voice_t s_fx[FX_VOICES], s_music[MUSIC_VOICES];
static float s_master, s_fx_gain = 1, s_declick;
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

void sound_note(float hz, float seconds, wave_t wave, float level, float delay, float to_hz)
{
    if (atomic_load(&s_quiet) || atomic_load(&s_volume) == 0) return;
    if (!isfinite(hz) || !isfinite(seconds) || !isfinite(level) || !isfinite(delay) || !isfinite(to_hz)) return;
    if (hz <= 0 || level <= SILENT_LEVEL || seconds <= 0) return;

    const unsigned head = atomic_load_explicit(&s_head, memory_order_relaxed);
    const unsigned tail = atomic_load_explicit(&s_tail, memory_order_acquire);
    if (head - tail >= QUEUE) return;       /* full: drop it rather than wait */
    s_queue[head % QUEUE] = (note_t){
        .hz = hz, .seconds = clampf(seconds, 0.02f, 10), .level = clampf(level, 0, 1),
        .delay = clampf(delay, 0, 10), .to_hz = to_hz, .wave = wave,
    };
    atomic_store_explicit(&s_head, head + 1, memory_order_release);
}

void sound_set_volume(float v)
{
    if (!isfinite(v)) return;
    atomic_store(&s_volume, (int)lroundf(clampf(v, 0, 1) * 1000));
}

float sound_volume(void) { return (float)atomic_load(&s_volume) / 1000; }

void sound_set_quiet(bool quiet) { atomic_store(&s_quiet, quiet); }

void music_select(int track)
{
    if (track < 0 || track >= MUSIC_TRACKS) return;
    const unsigned song = atomic_load(&s_song);
    if ((int)(song & 0xff) != track) atomic_store(&s_song, ((song | 0xff) + 1) | (unsigned)track);
}

void music_play(int track)
{
    if (track < 0 || track >= MUSIC_TRACKS) return;
    music_select(track);
    atomic_store(&s_playing, true);
}

void music_pause(void) { atomic_store(&s_playing, false); }
bool music_playing(void) { return atomic_load(&s_playing); }
int music_track(void) { return (int)(atomic_load(&s_song) & 0xff); }
float music_level(void) { return (float)atomic_load(&s_level) / 1000; }

bool sound_busy(void)
{
    return atomic_load(&s_playing) || atomic_load(&s_sounding) || atomic_load(&s_level) > 0
           || atomic_load(&s_head) != atomic_load(&s_tail);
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
    memset(s_music, 0, sizeof s_music);
    s_master = 0;
    s_fx_gain = 1;
    s_declick = 0;
    s_heard_song = 0;
    s_step = 0;
    s_to_beat = 0;
    s_beat_level = 0;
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
    for (; tail != head; tail++) voice_start(s_fx, FX_VOICES, &s_queue[tail % QUEUE], rate);

    const unsigned song = atomic_load(&s_song);
    if (song != s_heard_song) {
        s_heard_song = song;
        s_step = 0;
        s_to_beat = 0;
    }
    const song_t *k = &SONGS[(song & 0xff) % MUSIC_TRACKS];
    const bool playing = atomic_load(&s_playing);
    if (!playing) s_to_beat = 0;            /* so it goes on at once when started again */

    const float master = sound_volume() * MASTER_AT_FULL;
    const float fx_gain = atomic_load(&s_quiet) ? 0 : 1;
    const float ramp = 1 / (GAIN_RAMP_S * (float)rate);
    const float level_fall = expf(-LEVEL_DECAY / (float)rate);
    const float declick_fall = expf(-1 / (0.004f * (float)rate));

    for (int i = 0; i < frames; i++) {
        if (playing && s_to_beat-- <= 0) {
            beat(k, s_step, rate);
            s_step = (s_step + 1) % 8;
            s_to_beat = (int)lroundf(k->beat * (float)rate) - 1;
            s_beat_level = 1;
        }
        s_master = glide(s_master, master, ramp * MASTER_AT_FULL);
        s_fx_gain = glide(s_fx_gain, fx_gain, ramp);

        float fx = 0, music = 0;
        for (int v = 0; v < FX_VOICES; v++)
            if (s_fx[v].on) fx += voice_next(&s_fx[v]);
        for (int v = 0; v < MUSIC_VOICES; v++)
            if (s_music[v].on) music += voice_next(&s_music[v]);

        const float x = soft_limit((music + fx * s_fx_gain + s_declick) * s_master);
        out[i] = (int16_t)lrintf(x * 32767);
        s_declick *= declick_fall;
        if (fabsf(s_declick) < 1e-5f) s_declick = 0;
        s_beat_level *= level_fall;
    }

    bool sounding = s_declick != 0;
    for (int v = 0; v < FX_VOICES; v++) sounding |= s_fx[v].on;
    for (int v = 0; v < MUSIC_VOICES; v++) sounding |= s_music[v].on;
    atomic_store(&s_sounding, sounding);
    atomic_store(&s_level, s_beat_level < 0.001f ? 0 : (int)lroundf(s_beat_level * 1000));
    atomic_store_explicit(&s_tail, tail, memory_order_release);
}
