/*
 * Readings the motion sensor kept by itself while the chip slept, read several at once. Plain C,
 * tested on a computer.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define BATCH_SAMPLE_US 32000   /* the sensor's own rate while it keeps them: 31.25 a second */
#define BATCH_MOST      32      /* what it can hold, about a second */
#define BATCH_BYTES     6       /* one reading: x, y, z, two bytes each */
#define BATCH_NEAR      800     /* raw units, 4096 to the g: how close two readings of one moment are */

typedef struct {
    int16_t x, y, z;
} batch_raw_t;

/* The readings in the bytes, oldest first; swapped: the second byte of each pair is the low one. */
int batch_parse(const uint8_t *bytes, size_t len, int swapped, batch_raw_t *out, int most);
/*
 * Which way round the sensor sends the bytes, told by holding the newest reading against one read
 * from its ordinary registers: 0 or 1 as batch_parse takes it, or -1 unless exactly one of them is close.
 */
int batch_order(const uint8_t *newest, batch_raw_t now);
/* The time between two readings of a batch of n that took elapsed_us to gather. */
float batch_spacing(uint32_t elapsed_us, int n);
