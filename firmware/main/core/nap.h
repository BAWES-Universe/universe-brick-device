/*
 * When the chip may sleep. Plain C, tested on a computer.
 *
 * Only with the screen off and no cable. Asleep, the USB port is off, and flashing needs it: so
 * anything unsure (no answer from the power chip, a computer heard on the port) keeps it awake.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define NAP_SURE_READS      3       /* power chip readings in a row that show no cable */
#define NAP_AFTER_START_MS  30000   /* never in the first half minute after a start */

/*
 * While the chip may sleep, everything that looks at something now and then wakes on the same
 * beat, so that one wake of the chip serves them all. A period must be a multiple of the beat.
 */
#define NAP_BEAT_MS         200
#define NAP_BEAT_LEAST_MS   50      /* a beat closer than this is left out, not waited for */

typedef struct {
    uint8_t sure;           /* readings in a row without a cable, up to NAP_SURE_READS */
} nap_t;

typedef struct {
    bool dark;              /* the screen is off */
    bool usb_host;          /* a computer is heard on the USB port */
    bool song;              /* a song is playing */
    bool sound;             /* a tone is sounding */
    bool talk;              /* a turn is waiting for its answer */
    uint32_t up_ms;         /* since the start */
} nap_in_t;

/* Every reading of the power chip, as it comes: ok false when it did not answer. */
void nap_power(nap_t *n, bool ok, bool cable);
bool nap_may(const nap_t *n, const nap_in_t *in);
/* How long to wait, from now, for the next beat of this period; phase: when any one beat fell. */
uint32_t nap_beat_wait(uint32_t now_ms, uint32_t phase_ms, uint32_t period_ms);
