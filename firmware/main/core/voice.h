/*
 * What is said to the Brick, made small: 16 kHz mono into Opus in an Ogg file (RFC 7845), which
 * ffmpeg and any hearing service read. Plain C on libopus: the caller owns the memory and the file.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VOICE_RATE 16000            /* samples a second, one channel */
#define VOICE_FRAME 320             /* 20 ms */
#define VOICE_BITRATE 24000         /* bits a second, variable */
#define VOICE_PAGE_MOST 4096        /* bytes of packets in one page of the file */

typedef struct voice voice_t;

/* Bytes the caller gives voice_begin; about 30 KB, and it may be slow memory. 0 if libopus is unusable. */
size_t voice_size(void);

/*
 * A new recording into out, of cap bytes, at the given effort (0 to 10). Returns the recorder, which
 * lives in mem, or NULL if the encoder or the two header pages could not be made.
 */
voice_t *voice_begin(void *mem, uint8_t *out, size_t cap, int effort);

/* n more samples. False once the file is full or the encoder failed: what is in it still ends well. */
bool voice_feed(voice_t *v, const int16_t *pcm, int n);

/* Ends the file and returns its length, or 0 if nothing usable was made. */
size_t voice_end(voice_t *v);

/* Samples taken so far. */
uint32_t voice_samples(const voice_t *v);
