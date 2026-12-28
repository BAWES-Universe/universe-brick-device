/*
 * The answer's voice: the MP3 the gateway sent, decoded a little at a time into the mixer's voice
 * (core/sound.h). Plain C, run by one task.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct answer answer_t;

/* Bytes of memory the caller gives answer_begin; about 33 KB, and it may be slow memory. */
size_t answer_size(void);

/*
 * A new answer of len bytes at mp3, which stays put until it is over, for a mixer at rate. NULL if the
 * mixer's voice is still busy with the one before, or there is nothing to play.
 */
answer_t *answer_begin(void *mem, const uint8_t *mp3, size_t len, int rate);

/* Decodes while the voice has room. False once it has all been handed over, or nothing could be read. */
bool answer_step(answer_t *a);

/* How far the voice has got, 0 to 1000, going by the file's own bit rate. */
unsigned answer_progress(const answer_t *a);
