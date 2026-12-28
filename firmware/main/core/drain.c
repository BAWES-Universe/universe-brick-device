#include "drain.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

_Static_assert(sizeof(drain_line_t) == 12, "a line is kept as it lies in memory");

typedef struct {        /* a line as DRAIN_OLD_MARK has them */
    uint32_t at;
    uint8_t percent, lit, slept, flags;
} old_line_t;

bool drain_open(drain_t *d, size_t len)
{
    const size_t old_head = offsetof(drain_t, taken);       /* the mark and the count, and then lines */
    if (len >= old_head && len <= sizeof *d && d->n <= DRAIN_MOST) {
        if (d->mark == DRAIN_MARK && len == drain_len(d)) return true;
        if (d->mark == DRAIN_OLD_MARK && len == old_head + d->n * sizeof(old_line_t)) {
            const uint8_t *from = (const uint8_t *)d + old_head;
            for (int i = (int)d->n - 1; i >= 0; i--) {      /* from the last: each moves further on */
                old_line_t o;
                memcpy(&o, from + i * sizeof o, sizeof o);
                d->line[i] = (drain_line_t){ .at = o.at, .percent = o.percent, .lit = o.lit, .slept = o.slept,
                                             .flags = o.flags, .rate = DRAIN_NO_RATE };
            }
            d->mark = DRAIN_MARK;
            d->taken = d->spare = 0;        /* where the first lines were */
            d->sum = 0;
            return true;
        }
    }
    memset(d, 0, sizeof *d);
    d->mark = DRAIN_MARK;
    return false;
}

static uint8_t share(uint32_t part, uint32_t whole)
{
    if (!whole) return 0;
    const uint64_t p = (100ull * part + whole / 2) / whole;
    return p > 100 ? 100 : (uint8_t)p;
}

static uint32_t add_ms(uint32_t a, uint32_t b) { return b > UINT32_MAX - a ? UINT32_MAX : a + b; }

static void add(drain_t *d, const drain_line_t *l)
{
    if (d->n == DRAIN_MOST) memmove(d->line, d->line + 1, (DRAIN_MOST - 1) * sizeof d->line[0]);
    else d->n++;
    d->line[d->n - 1] = *l;
}

void drain_append(drain_t *kept, const drain_t *since)
{
    for (int i = 0; i < since->n; i++) add(kept, &since->line[i]);
}

/* What the first n lines of d say, their rates left out: an earlier version's have none */
static uint32_t sum_of(const drain_t *d, int n)
{
    uint32_t sum = 2166136261u;
    for (int i = 0; i < n; i++) {
        const drain_line_t *l = &d->line[i];
        sum = (sum ^ l->at) * 16777619u;
        sum = (sum ^ (l->percent | (uint32_t)l->lit << 8 | (uint32_t)l->slept << 16 | (uint32_t)l->flags << 24))
              * 16777619u;
    }
    return sum;
}

void drain_take(drain_t *kept, const drain_t *theirs)
{
    const bool in = kept->taken <= theirs->n && kept->sum == sum_of(theirs, kept->taken);
    for (int i = in ? kept->taken : 0; i < theirs->n; i++) add(kept, &theirs->line[i]);
    kept->taken = theirs->n;
    kept->sum = theirs->n ? sum_of(theirs, theirs->n) : 0;
}

bool drain_erased(drain_t *kept)
{
    if (!kept->taken) return false;
    kept->taken = 0;
    kept->sum = 0;
    return true;
}

bool drain_step(drain_t *d, drain_run_t *run, const drain_in_t *in)
{
    run->ms = add_ms(run->ms, in->gap_ms);
    run->lit_ms = add_ms(run->lit_ms, in->lit ? in->gap_ms : 0);
    run->slept_ms = add_ms(run->slept_ms, in->slept_ms);
    run->sleepy_ms = add_ms(run->sleepy_ms, in->sleepy_ms);
    run->wakes = add_ms(run->wakes, in->wakes);
    if (in->percent < 0 || in->percent > 100) return false;

    unsigned why = 0;
    if (!run->started) why |= DRAIN_START;
    else if (in->cable != run->cable) why |= in->cable ? DRAIN_PLUGGED : DRAIN_PULLED;
    const uint32_t every = in->percent <= DRAIN_LOW_PERCENT ? DRAIN_LOW_MS : DRAIN_EVERY_MS;
    if (!why && (in->cable || run->ms < every)) return false;

    const uint64_t tenths = run->sleepy_ms >= DRAIN_RATE_AFTER_MS
                            ? (10000ull * run->wakes + run->sleepy_ms / 2) / run->sleepy_ms : DRAIN_NO_RATE;
    add(d, &(drain_line_t){
        .at = in->at,
        .percent = (uint8_t)in->percent,
        .lit = share(run->lit_ms, run->ms),
        .slept = share(run->slept_ms, run->ms),
        .flags = (uint8_t)(why | (in->cable ? DRAIN_CABLE : 0) | (in->time_known ? DRAIN_TIME : 0)),
        .rate = tenths >= DRAIN_NO_RATE ? DRAIN_NO_RATE : (uint16_t)tenths,
    });
    run->started = true;
    run->cable = in->cable;
    run->ms = run->lit_ms = run->slept_ms = run->sleepy_ms = run->wakes = 0;
    return true;
}

bool drain_due(drain_run_t *run, bool added, uint32_t gap_ms)
{
    if (added) run->unsaved = true;
    if (!run->unsaved) return false;
    run->waited_ms = add_ms(run->waited_ms, gap_ms);
    if (!added && run->waited_ms < DRAIN_RETRY_MS) return false;
    run->waited_ms = 0;
    return true;
}

static void when(uint32_t at, bool utc, char *out, size_t cap)
{
    if (!utc) {
        snprintf(out, cap, "%u s after a start", (unsigned)at);
        return;
    }
    const time_t t = (time_t)at;
    struct tm tm = {0};
    gmtime_r(&t, &tm);
    snprintf(out, cap, "%02d-%02d %02d:%02d UTC", tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
}

void drain_words(const drain_line_t *l, char *out, size_t cap)
{
    char at[32];
    when(l->at, l->flags & DRAIN_TIME, at, sizeof at);
    char rate[32] = "";
    if (l->rate != DRAIN_NO_RATE) snprintf(rate, sizeof rate, ", %u.%u wakes a second", l->rate / 10u, l->rate % 10u);
    snprintf(out, cap, "%s: %u%%, screen lit %u%%, chip asleep %u%%%s%s%s", at, l->percent, l->lit, l->slept, rate,
             l->flags & DRAIN_START ? ", started" : "",
             l->flags & DRAIN_PLUGGED ? ", cable in" : l->flags & DRAIN_PULLED ? ", cable out"
             : l->flags & DRAIN_CABLE ? ", on the cable" : "");
}

bool drain_summary(const drain_t *d, char *out, size_t cap)
{
    /* the last stretch off the cable: from where it came out to the last line before or at the plug */
    int end = -1;
    for (int i = (int)d->n - 1; i >= 0 && end < 0; i--)
        if (!(d->line[i].flags & DRAIN_CABLE) || (d->line[i].flags & DRAIN_PLUGGED)) end = i;
    /* the first line off the cable: nothing has been measured since it came out */
    if (end < 1 || (d->line[end - 1].flags & DRAIN_CABLE)) return false;
    int from = end - 1;
    while (from > 0 && !(d->line[from].flags & DRAIN_PULLED) && !(d->line[from - 1].flags & DRAIN_CABLE)) from--;
    const drain_line_t *a = &d->line[from], *b = &d->line[end];
    if (!(a->flags & DRAIN_TIME) || !(b->flags & DRAIN_TIME) || b->at <= a->at) return false;
    const unsigned minutes = (b->at - a->at) / 60;
    snprintf(out, cap, "off the cable: %u%% to %u%% in %u h %02u min", a->percent, b->percent, minutes / 60,
             minutes % 60);
    return true;
}
