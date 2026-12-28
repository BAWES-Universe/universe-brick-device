#include "drain.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

_Static_assert(sizeof(drain_line_t) == 8, "a line is kept as it lies in memory");

bool drain_open(drain_t *d, size_t len)
{
    if (len >= offsetof(drain_t, line) && len <= sizeof *d && d->mark == DRAIN_MARK && d->n <= DRAIN_MOST
        && len == drain_len(d))
        return true;
    memset(d, 0, sizeof *d);
    d->mark = DRAIN_MARK;
    return false;
}

bool drain_rates_open(drain_rates_t *r, size_t len)
{
    if (len >= offsetof(drain_rates_t, line) && len <= sizeof *r && r->mark == DRAIN_RATES_MARK && r->n <= DRAIN_MOST
        && len == drain_rates_len(r))
        return true;
    memset(r, 0, sizeof *r);
    r->mark = DRAIN_RATES_MARK;
    return false;
}

/* what a line says besides its time, in 16 bits; never 0 */
static uint16_t line_check(const drain_line_t *l)
{
    const uint32_t all = (uint32_t)l->percent | (uint32_t)l->lit << 8 | (uint32_t)l->slept << 16
                         | (uint32_t)l->flags << 24;
    const uint16_t check = (uint16_t)((all * 2654435761u) >> 16);
    return check ? check : 1;
}

static void put_rate(drain_rates_t *r, const drain_rate_t *one)
{
    if (r->n == DRAIN_MOST) memmove(r->line, r->line + 1, (DRAIN_MOST - 1) * sizeof r->line[0]);
    else r->n++;
    r->line[r->n - 1] = *one;
}

void drain_rate_add(drain_rates_t *r, const drain_line_t *l, uint16_t tenths)
{
    put_rate(r, &(drain_rate_t){ .at = l->at, .tenths = tenths, .check = line_check(l) });
}

void drain_rates_append(drain_rates_t *kept, const drain_rates_t *since)
{
    for (int i = 0; i < since->n; i++) put_rate(kept, &since->line[i]);
}

uint16_t drain_rate_of(const drain_rates_t *r, const drain_t *d, int i)
{
    const uint32_t at = d->line[i].at;
    const uint16_t check = line_check(&d->line[i]);
    int later = 0;
    for (int j = i + 1; j < d->n; j++) later += d->line[j].at == at && line_check(&d->line[j]) == check;
    for (int k = r ? (int)r->n - 1 : -1; k >= 0; k--) {
        const drain_rate_t *one = &r->line[k];
        if (one->at == at && (!one->check || one->check == check) && !later--) return one->tenths;
    }
    return DRAIN_NO_RATE;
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

bool drain_step(drain_t *d, drain_run_t *run, const drain_in_t *in)
{
    run->ms = add_ms(run->ms, in->gap_ms);
    run->lit_ms = add_ms(run->lit_ms, in->lit ? in->gap_ms : 0);
    run->slept_ms = add_ms(run->slept_ms, in->slept_ms);
    run->sleepy_ms = add_ms(run->sleepy_ms, in->sleepy ? in->gap_ms : 0);
    run->wakes = add_ms(run->wakes, in->wakes);
    if (in->percent < 0 || in->percent > 100) return false;

    unsigned why = 0;
    if (!run->started) why |= DRAIN_START;
    else if (in->cable != run->cable) why |= in->cable ? DRAIN_PLUGGED : DRAIN_PULLED;
    const uint32_t every = in->percent <= DRAIN_LOW_PERCENT ? DRAIN_LOW_MS : DRAIN_EVERY_MS;
    if (!why && (in->cable || run->ms < every)) return false;

    add(d, &(drain_line_t){
        .at = in->at,
        .percent = (uint8_t)in->percent,
        .lit = share(run->lit_ms, run->ms),
        .slept = share(run->slept_ms, run->ms),
        .flags = (uint8_t)(why | (in->cable ? DRAIN_CABLE : 0) | (in->time_known ? DRAIN_TIME : 0)),
    });
    run->started = true;
    run->cable = in->cable;
    const uint64_t tenths = run->sleepy_ms >= DRAIN_RATE_AFTER_MS
                            ? (10000ull * run->wakes + run->sleepy_ms / 2) / run->sleepy_ms : DRAIN_NO_RATE;
    run->rate = tenths >= DRAIN_NO_RATE ? DRAIN_NO_RATE : (uint16_t)tenths;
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

void drain_words(const drain_line_t *l, uint16_t tenths, char *out, size_t cap)
{
    char at[32];
    when(l->at, l->flags & DRAIN_TIME, at, sizeof at);
    char rate[32] = "";
    if (tenths != DRAIN_NO_RATE) snprintf(rate, sizeof rate, ", %u.%u wakes a second", tenths / 10u, tenths % 10u);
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
