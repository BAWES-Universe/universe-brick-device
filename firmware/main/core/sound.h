/*
 * The Brick's sounds: a small mixer and the three songs from the mock. Plain C, the same on the board
 * and on a PC. Everything except sound_render() is called from the drawing task (one caller at a time)
 * and never blocks. sound_render() is called from one other task. Without a speaker every call is
 * harmless: notes are dropped once the queue is full.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define MUSIC_TRACKS 3
#define SOUND_VOLUME_DEFAULT 0.6f   /* the mock's starting level */

typedef enum { WAVE_TRIANGLE, WAVE_SQUARE, WAVE_SAW, WAVE_SINE } wave_t;

/* The mock's note(f, d, type, v, at, to): to 0 means no slide. Never blocks. Safe from the drawing task. */
void  sound_note(float hz, float seconds, wave_t wave, float level, float delay, float to_hz);
void  sound_set_volume(float v);          /* 0..1, 0 is silent */
void  sound_set_quiet(bool quiet);        /* effects off, music still plays */
void  music_play(int track);              /* 0..MUSIC_TRACKS-1, from where it was paused */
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
/* Back to how it is at start-up. For tests; nothing else may be running. */
void  sound_reset(void);
