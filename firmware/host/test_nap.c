/* core/nap.c (when the chip may sleep) and core/drain.c (the battery history). */
#include <stdio.h>
#include <string.h>

#include "drain.h"
#include "nap.h"

static int checks, failed;
#define CHECK(x)                                                        \
    do {                                                                \
        checks++;                                                       \
        if (!(x)) {                                                     \
            failed++;                                                   \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);         \
        }                                                               \
    } while (0)

static const nap_in_t may = { .dark = true, .up_ms = NAP_AFTER_START_MS };

static void sleeping(void)
{
    nap_t n = {0};
    CHECK(!nap_may(&n, &may));                  /* nothing read yet */
    for (int i = 0; i < NAP_SURE_READS - 1; i++) nap_power(&n, true, false);
    CHECK(!nap_may(&n, &may));
    nap_power(&n, true, false);
    CHECK(nap_may(&n, &may));
    for (int i = 0; i < 1000; i++) nap_power(&n, true, false);
    CHECK(nap_may(&n, &may));                   /* the count does not run over */

    nap_power(&n, true, true);                  /* one reading with the cable ends it at once */
    CHECK(!nap_may(&n, &may));
    for (int i = 0; i < NAP_SURE_READS; i++) nap_power(&n, true, false);
    nap_power(&n, false, false);                /* and so does one that did not answer */
    CHECK(!nap_may(&n, &may));
    for (int i = 0; i < NAP_SURE_READS; i++) nap_power(&n, true, false);

    nap_in_t in = may;
    in.dark = false;
    CHECK(!nap_may(&n, &in));
    in = may, in.usb_host = true;
    CHECK(!nap_may(&n, &in));
    in = may, in.song = true;
    CHECK(!nap_may(&n, &in));
    in = may, in.sound = true;
    CHECK(!nap_may(&n, &in));
    in = may, in.talk = true;
    CHECK(!nap_may(&n, &in));
    in = may, in.up_ms = NAP_AFTER_START_MS - 1;
    CHECK(!nap_may(&n, &in));
}

/* one look a second for `seconds`; returns how many lines were added */
static int run(drain_t *d, drain_run_t *r, int seconds, bool lit, bool cable, int percent, uint32_t *at, uint32_t slept_ms)
{
    int added = 0;
    for (int i = 0; i < seconds; i++) {
        const drain_in_t in = { .gap_ms = 1000, .slept_ms = slept_ms, .lit = lit, .cable = cable,
                                .percent = percent, .at = ++*at, .time_known = true };
        added += drain_step(d, r, &in);
    }
    return added;
}

static void history(void)
{
    static drain_t d;
    drain_run_t r = {0};
    char line[160];
    uint32_t at = 1798000000;

    CHECK(!drain_open(&d, 0));
    CHECK(d.n == 0 && d.mark == DRAIN_MARK);
    CHECK(!drain_summary(&d, line, sizeof line));
    CHECK(run(&d, &r, 1, true, true, -1, &at, 0) == 0);     /* no level, no line */
    CHECK(run(&d, &r, 1, true, true, 100, &at, 0) == 1);    /* the start */
    CHECK(d.line[0].flags == (DRAIN_START | DRAIN_CABLE | DRAIN_TIME));
    CHECK(run(&d, &r, 3600, false, true, 100, &at, 0) == 0);    /* nothing while the cable is in */

    CHECK(run(&d, &r, 1, true, false, 100, &at, 0) == 1);   /* pulled */
    CHECK(d.line[1].flags == (DRAIN_PULLED | DRAIN_TIME));
    CHECK(!drain_summary(&d, line, sizeof line));      /* nothing measured off the cable yet */
    CHECK(run(&d, &r, 899, false, false, 98, &at, 900) == 0);
    CHECK(run(&d, &r, 1, false, false, 98, &at, 900) == 1);     /* a quarter of an hour */
    CHECK(d.line[2].percent == 98 && d.line[2].lit == 0 && d.line[2].slept == 90);
    CHECK(run(&d, &r, 450, true, false, 97, &at, 0) == 0);
    CHECK(run(&d, &r, 450, false, false, 97, &at, 1000) == 1);
    CHECK(d.line[3].lit == 50 && d.line[3].slept == 50);
    CHECK(run(&d, &r, 299, false, false, 10, &at, 0) == 0);
    CHECK(run(&d, &r, 1, false, false, 10, &at, 0) == 1);       /* closer near the end */
    CHECK(run(&d, &r, 100, false, false, 60, &at, 0) == 0);
    CHECK(run(&d, &r, 1, false, true, 60, &at, 0) == 1);        /* plugged: at once */
    CHECK(d.line[5].flags == (DRAIN_PLUGGED | DRAIN_CABLE | DRAIN_TIME));
    CHECK(run(&d, &r, 7200, false, true, 90, &at, 0) == 0);

    CHECK(drain_summary(&d, line, sizeof line));
    CHECK(!strncmp(line, "off the cable: 100% to 60% in 0 h 36 min", 40));
    drain_words(&d.line[5], line, sizeof line);
    CHECK(strstr(line, "60%") && strstr(line, "cable in") && strstr(line, "UTC"));
    {   /* charged, and just pulled again: the charging is not told as time off the cable */
        static drain_t more;
        more = d;
        drain_run_t then = r;
        uint32_t when = at;
        CHECK(run(&more, &then, 1, false, false, 90, &when, 0) == 1);
        CHECK(!drain_summary(&more, line, sizeof line));
    }

    /* kept and read back; anything else is refused */
    static drain_t back;
    memcpy(&back, &d, drain_len(&d));
    CHECK(drain_open(&back, drain_len(&d)) && back.n == d.n);
    CHECK(!drain_open(&back, drain_len(&d) - 1) && back.n == 0);
    memcpy(&back, &d, drain_len(&d));
    back.mark = 1;
    CHECK(!drain_open(&back, drain_len(&d)));
    back.mark = DRAIN_MARK, back.n = DRAIN_MOST + 1;
    CHECK(!drain_open(&back, sizeof back));

    {   /* the kept list could not be read at the start: what was noted since goes after it */
        static drain_t kept, since;
        kept = d;
        drain_open(&since, 0);
        drain_run_t fresh = {0};
        uint32_t when = at;
        CHECK(run(&since, &fresh, 1, false, false, 55, &when, 0) == 1);
        drain_append(&kept, &since);
        CHECK(kept.n == d.n + 1 && !memcmp(kept.line, d.line, d.n * sizeof d.line[0]));
        CHECK(kept.line[d.n].percent == 55 && (kept.line[d.n].flags & DRAIN_START));
        kept.n = DRAIN_MOST;            /* full: the oldest goes */
        const uint32_t second = kept.line[1].at;
        drain_append(&kept, &since);
        CHECK(kept.n == DRAIN_MOST && kept.line[0].at == second && kept.line[DRAIN_MOST - 1].percent == 55);
    }

    {   /* a line that could not be kept is tried again without waiting for the next one */
        drain_run_t w = {0};
        CHECK(!drain_due(&w, false, 3600000));                  /* nothing is waiting */
        CHECK(drain_due(&w, true, 100));                        /* a new line: at once */
        CHECK(!drain_due(&w, false, DRAIN_RETRY_MS - 1));
        CHECK(drain_due(&w, false, 1));                         /* not kept: a minute later */
        CHECK(!drain_due(&w, false, 100));                      /* and then a minute after that */
        CHECK(drain_due(&w, false, DRAIN_RETRY_MS));
        w.unsaved = false;                                      /* kept */
        CHECK(!drain_due(&w, false, 2 * DRAIN_RETRY_MS));
    }

    /* a restart while away, and the battery running flat: the story still ends where it did */
    drain_run_t again = {0};
    const uint16_t had = d.n;
    CHECK(run(&d, &again, 1, false, false, 3, &at, 0) == 1);
    CHECK(d.line[had].flags & DRAIN_START);

    /* full: the oldest go */
    for (int i = 0; i < 3 * DRAIN_MOST; i++) run(&d, &again, 900, false, false, 50, &at, 0);
    CHECK(d.n == DRAIN_MOST && drain_len(&d) == sizeof d);
    CHECK(d.line[0].at < d.line[1].at && d.line[DRAIN_MOST - 2].at < d.line[DRAIN_MOST - 1].at);
    CHECK(drain_summary(&d, line, sizeof line));

    /* without the time, the seconds since the start, and no summary */
    drain_line_t l = { .at = 42, .percent = 7 };
    drain_words(&l, line, sizeof line);
    CHECK(strstr(line, "42 s after a start"));
}

int main(void)
{
    sleeping();
    history();
    printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
