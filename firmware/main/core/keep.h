/*
 * When a setting waiting to be written to flash is written. Writing flash stops both cores, so it
 * waits for a moment when that does not show: no finger, nothing moving fast. It never waits long:
 * by KEEP_LATEST_US, or as the screen goes dark, it is written whatever is going on. A power cut
 * costs that much at most. Plain C.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define KEEP_STILL_US 1500000       /* a choice stays put this long first */
#define KEEP_CALM_US 1000000        /* and nothing has been going on for this long */
#define KEEP_LATEST_US 30000000     /* written by now whatever is going on */
#define KEEP_RETRY_US 10000000      /* a failed write is tried again after this */

typedef struct {
    int64_t since_us;       /* when it first differed from what is kept; 0: nothing waits */
    int64_t changed_us;     /* when it last changed */
    int64_t retry_us;
} keep_t;

/*
 * Call on every look. changed: it is not what it was at the last look. waits: it is not what is
 * kept. calm_since: when something was last going on. dark: the screen is dimmed or off.
 * True: write it now, and tell keep_wrote how that went.
 */
bool keep_due(keep_t *k, bool changed, bool waits, int64_t now, int64_t calm_since, bool dark);
void keep_wrote(keep_t *k, bool ok, int64_t now);
