#include "te.h"

#define PERIOD_MIN_US 4000
#define PERIOD_MAX_US 50000

void te_edge(te_t *t, bool level, int64_t now_us)
{
    if (level) {
        t->rose_us = now_us;
        return;
    }
    const int64_t period = t->fell_us ? now_us - t->fell_us : 0;
    const bool sound = period >= PERIOD_MIN_US && period <= PERIOD_MAX_US;
    const int64_t change = period - (int64_t)t->period_us;
    t->trusted = sound && t->period_us && (change < 0 ? -change : change) * 8 <= period;
    t->period_us = sound ? (uint32_t)period : 0;
    /* high is the blanking: the panel is not reading */
    const int64_t high = now_us - t->rose_us;
    t->blank_us = t->rose_us && high > 0 && high < period / 2 ? (uint32_t)high : 0;
    t->fell_us = now_us;
}

bool te_ready(const te_t *t, int64_t now_us)
{
    return t->trusted && now_us - t->fell_us < 3 * (int64_t)t->period_us;
}

/*
 * The write, as two buffers make it: a piece goes onto the wire when the one before has left and it
 * is painted, and painting it starts when a buffer is free. Returns when the last piece has left,
 * counted from the start; *lo and *hi, if asked, the earliest and latest start at which every row
 * is written between one reading of it and the next.
 */
static int64_t walk(const te_t *t, const te_piece_t *p, int count, uint32_t paint_ns_px, int64_t *lo, int64_t *hi)
{
    const int64_t read = (int64_t)(t->period_us - t->blank_us) * 1000 / TE_ROWS;     /* ns a row */
    /* as fast as the wire allows, and as slow as painting may hold it */
    int64_t fast = 0, slow = 0, painted = 0, before = 0;
    paint_ns_px += paint_ns_px / 4;         /* some pieces take longer to paint than most */
    for (int i = 0; i < count; i++) {
        const int64_t wire = (int64_t)p[i].rows * p[i].w * TE_WIRE_NS_PX;
        if (i >= 2) {
            const int64_t free_at = before;     /* when the piece two back had left */
            painted = (painted > free_at ? painted : free_at) + (int64_t)p[i].rows * p[i].w * paint_ns_px;
        }
        before = slow;
        if (painted > slow) slow = painted;
        if (lo) {
            const int64_t line = (int64_t)p[i].w * TE_WIRE_NS_PX;
            /* the ends of the piece are enough: in between, everything runs evenly */
            for (int k = 0; k < 2; k++) {
                const int row = k ? p[i].rows - 1 : 0;
                const int64_t at = t->fell_us - TE_LEAD_US + (p[i].y + row) * read / 1000;
                const int64_t first = at + TE_MARGIN_US - (fast + row * line) / 1000;
                const int64_t last = at + t->period_us - TE_MARGIN_US - (slow + (row + 1) * line) / 1000 - TE_PIECE_US;
                if (first > *lo) *lo = first;
                if (last < *hi) *hi = last;
            }
        }
        fast += wire;
        slow += wire + TE_PIECE_US * 1000;
    }
    return slow;
}

uint32_t te_write_us(const te_piece_t *piece, int count, uint32_t paint_ns_px)
{
    const te_t none = { 0 };
    return (uint32_t)(walk(&none, piece, count, paint_ns_px, 0, 0) / 1000);
}

int64_t te_start(const te_t *t, int64_t now_us, const te_piece_t *piece, int count, uint32_t paint_ns_px,
                 int32_t max_wait_us, bool *clean)
{
    int64_t lo = INT64_MIN, hi = INT64_MAX;
    walk(t, piece, count, paint_ns_px, &lo, &hi);
    *clean = false;
    if (!count || !t->period_us || lo > hi) return now_us;
    /* the same window comes round every refresh: the first one that has not passed */
    const int64_t T = t->period_us, over = now_us - hi;
    const int64_t k = over > 0 ? (over + T - 1) / T : -((-over) / T);
    const int64_t start = lo + k * T > now_us ? lo + k * T : now_us;
    if (start - now_us > max_wait_us) return now_us;
    *clean = true;
    return start;
}

bool te_clean(const te_t *t, int64_t start_us, const te_piece_t *piece, int count, uint32_t paint_ns_px)
{
    bool clean;
    te_start(t, start_us, piece, count, paint_ns_px, 0, &clean);
    return clean;
}
