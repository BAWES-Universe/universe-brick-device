/*
 * The Brick's sounds: a small mixer and the three songs from the mock. Plain C, the same on the board
 * and on a PC. Everything except sound_render() and the voice (below) is called from the drawing task (one caller at a time)
 * and never blocks. sound_render() is called from one other task. Without a speaker every call is
 * harmless: notes are dropped once the queue is full.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define MUSIC_TRACKS 3      /* the built-in tunes */
#define SOUND_VOLUME_DEFAULT 0.6f   /* the mock's starting level */

typedef enum { WAVE_TRIANGLE, WAVE_SQUARE, WAVE_SAW, WAVE_SINE } wave_t;

/* The mock's note(f, d, type, v, at, to): to 0 means no slide. Never blocks. Safe from the drawing task. */
void  sound_note(float hz, float seconds, wave_t wave, float level, float delay, float to_hz);
/* A bubble's pop. At most three sound at once: a new one takes the place of the oldest. */
void  sound_pop(float hz, float delay);
/* A soft hum at this pitch, for as long as it keeps being asked for: a quarter of a second after
   the last call it has gone. */
void  sound_whirr(float hz, float level);
void  sound_set_volume(float v);          /* 0..1, 0 is silent */
void  sound_set_quiet(bool quiet);        /* effects off, music still plays */
void  music_play(int track);              /* 0..music_count()-1, from where it was paused */
void  music_pause(void);
bool  music_playing(void);
int   music_track(void);
float music_level(void);                  /* 0..1, for the dancing Brick and the rim bars */
void  sound_render(int16_t *out, int frames, int rate);  /* mono; called by the audio task, and by the PC tests */

/* Choose a song without starting it (the mock's arrows while paused). Another song starts at its beginning. */
void  music_select(int track);
/* True while there is anything to play: the audio task uses this to wake the amplifier. */
bool  sound_busy(void);
float sound_volume(void);
/* ---- the list behind the Music screen: the loaded songs, or the three tunes when there are none ---- */
int         music_count(void);
const char *music_title(int i);     /* a loaded song's title; NULL for a tune (the screen has their names) */
const char *music_about(int i);     /* the line under it, "3 of 12"; NULL for a tune; valid until the next call */

/*
 * Loaded songs take the tunes' place. Call once at start-up, before any other task uses the sound.
 * title() must keep answering; ring is where decoded samples wait (ring_len is a power of two).
 */
void sound_set_songs(int count, const char *(*title)(void *ctx, int i), void *ctx, int16_t *ring, uint32_t ring_len);

/* ---- for the one task that decodes songs (core/player.c) ---- */
uint32_t sound_song(void);                  /* the selection: low 8 bits the track, the rest counts changes */
int      sound_stream_room(uint32_t song);  /* samples that fit; -1 while another song's are still leaving */
void     sound_stream_write(uint32_t song, const int16_t *s, int n);
void     sound_stream_end(uint32_t song);   /* that was all of it */
bool     sound_stream_done(uint32_t song);  /* ...and all of it has been played */
void     sound_stream_skip(uint32_t song, int step);    /* to the next (or previous) unless chosen meanwhile */
unsigned sound_stream_dry(void);            /* times the speaker found nothing waiting */

/* ---- what the Brick says (the answer to a spoken turn) ----
 * One task writes it, the audio task plays it at the volume set, and music and tunes drop to a murmur
 * under it. Quiet mode silences effects, not this. */
void  sound_say_set(int16_t *ring, uint32_t ring_len);  /* once, before the first begin; a power of two */
bool  sound_say_begin(void);                /* false while the one before is still going */
int   sound_say_room(void);                 /* samples that fit; 0 once stopped */
void  sound_say_write(const int16_t *s, int n);
void  sound_say_end(void);                  /* that was all of it */
void  sound_say_stop(void);                 /* cut it short, without a click */
bool  sound_say_active(void);               /* from begin until the last of it has been played or cut */
void  sound_say_drop(void);                 /* forget it: only when nothing renders any more */
unsigned sound_say_left(void);              /* samples written and not yet played */
float sound_say_level(void);                /* 0..1, how loud it is now: for the Brick's face */

/* Everything fades to nothing and stays so: before the speaker is given up to the microphones. */
void  sound_hush(bool on);

/* Back to how it is at start-up (without songs). For tests; nothing else may be running. */
void  sound_reset(void);
