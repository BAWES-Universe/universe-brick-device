/*
 * The speaker: the ES8311 codec and its amplifier, fed from core/sound.c by a task of its own.
 * The microphones are not set up.
 */
#pragma once

#include <stdbool.h>

#define SOUND_RATE 44100    /* samples per second to the speaker */

/*
 * Call once, after the screen has started (the I2C bus must already be up). Returns at once. If the
 * speaker does not start, the program carries on in silence and every sound call stays harmless.
 */
void audio_start(void);

/* True once the speaker has started. */
bool audio_ready(void);

/* Least free stack the audio task has had, in bytes; 0 before it runs. For the status line. */
unsigned audio_stack_spare(void);
