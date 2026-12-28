/*
 * The panel's sync line (TE) says when it reads its memory. It reads from the top row down, once a
 * refresh; a write that crosses that read shows a row half old and half new, seen as a cut line.
 * This works out when to start a frame's write so that the two never cross. No hardware in here.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define TE_LEAD_US 250          /* the read starts about this long before the line falls */
#define TE_MARGIN_US 200        /* kept between the write and the read in every row */
#define TE_WIRE_NS_PX 100       /* 16 bits a pixel over 4 lines at 40 MHz */
#define TE_PIECE_US 40          /* opening a window on the panel, at the most */
#define TE_ROWS 466

typedef struct {
    int64_t rose_us, fell_us;
    uint32_t period_us, blank_us;
    bool trusted;               /* two periods in a row agreed and were believable */
} te_t;

/* a piece of the picture on its way out: its first panel row, how many, and how wide */
typedef struct { int16_t y, rows, w; } te_piece_t;

/* An edge of the line: level is what it is now. */
void te_edge(te_t *t, bool level, int64_t now_us);
/* Whether the line can be believed now. Silent, as with the panel asleep, it cannot. */
bool te_ready(const te_t *t, int64_t now_us);
/*
 * When a write of these pieces, top to bottom, may start so that no row is read half written:
 * now_us, or later by no more than max_wait_us. *clean says whether that start is clear of the
 * read; without such a start the answer is now_us. The first two pieces are taken as painted
 * already, and paint_ns_px is what painting a pixel of the others costs.
 */
int64_t te_start(const te_t *t, int64_t now_us, const te_piece_t *piece, int count, uint32_t paint_ns_px,
                 int32_t max_wait_us, bool *clean);
/* Whether a write that starts at start_us stays clear of the read. */
bool te_clean(const te_t *t, int64_t start_us, const te_piece_t *piece, int count, uint32_t paint_ns_px);
/* How long such a write takes at the most, in us. */
uint32_t te_write_us(const te_piece_t *piece, int count, uint32_t paint_ns_px);
