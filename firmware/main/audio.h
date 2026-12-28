/*
 * The speaker: the ES8311 codec and its amplifier, fed from core/sound.c by a task of its own.
 * The microphones share its sound wires: talk_board.c parks it while it listens.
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

/* Silences the speaker and waits for the audio task to let go of it, for the microphones to have the
   sound wires; then gives it back. False if it did not let go. */
bool audio_park(void);
void audio_unpark(void);

/* With the screen off and no cable: the sound hardware is closed whenever nothing sounds, so that
   the chip can sleep. It opens again for the next sound, or when told to stop resting. */
void audio_rest(bool rest);

/* Least free stack the audio task has had, in bytes; 0 before it runs. For the status line. */
unsigned audio_stack_spare(void);
