/*
 * The songs in the `storage` partition: reads the pack, hands the list to the mixer and runs the
 * decoding task. Without a pack nothing is started and the three tunes play as before.
 */
#pragma once

#include <stdint.h>

/* Call once at start-up, before the saved settings are restored and before the speaker starts. */
void songfiles_start(void);

/* Since the last call: frames decoded and the average time each took, in microseconds. */
void songfiles_stats(uint32_t *frames, uint32_t *us_per_frame);

/* Least free stack the decoding task has had, in bytes; 0 when there is none. */
unsigned songfiles_stack_spare(void);
