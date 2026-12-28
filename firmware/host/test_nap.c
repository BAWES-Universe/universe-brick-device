/* core/nap.c (when the chip may sleep) and core/drain.c (the battery history). */
#include <stdio.h>
#include <string.h>

#include "batch.h"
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
    drain_words(&d.line[5], DRAIN_NO_RATE, line, sizeof line);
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
    drain_words(&l, DRAIN_NO_RATE, line, sizeof line);
    CHECK(strstr(line, "42 s after a start"));
}

static void beat(void)
{
    CHECK(nap_beat_wait(1000, 0, 200) == 200);      /* on a beat: the next */
    CHECK(nap_beat_wait(1001, 0, 200) == 199);
    CHECK(nap_beat_wait(1150, 0, 200) == 50);
    CHECK(nap_beat_wait(1151, 0, 200) == 249);      /* too close: the one after */
    CHECK(nap_beat_wait(1000, 37, 200) == 237);     /* 1037 is too close */
    CHECK(nap_beat_wait(1000, 87, 200) == 87);
    CHECK(nap_beat_wait(1087, 87, 200) == 200);
    /* periods that are multiples of the beat fall on it, whatever the phase */
    for (uint32_t now = 0; now < 5000; now += 7)
        for (uint32_t phase = 0; phase < 2000; phase += 333) {
            const uint32_t periods[] = { 200, 400, 600 };
            for (int i = 0; i < 3; i++) {
                const uint32_t wait = nap_beat_wait(now, phase, periods[i]);
                CHECK(wait >= NAP_BEAT_LEAST_MS && wait < periods[i] + NAP_BEAT_LEAST_MS);
                CHECK((now + wait + periods[i] - phase % periods[i]) % periods[i] == 0);
            }
        }
    CHECK(nap_beat_wait(3, 4294967295u, 200) >= NAP_BEAT_LEAST_MS);
}

static void batches(void)
{
    /* x 1, y -2, z 4100, low byte first; then a second reading */
    const uint8_t bytes[] = { 1, 0, 0xfe, 0xff, 4, 0x10, 5, 0, 6, 0, 7, 0, 9 };
    batch_raw_t got[4];
    CHECK(batch_parse(bytes, sizeof bytes, 0, got, 4) == 2);      /* the half reading is left */
    CHECK(got[0].x == 1 && got[0].y == -2 && got[0].z == 4100 && got[1].x == 5 && got[1].z == 7);
    CHECK(batch_parse(bytes, sizeof bytes, 0, got, 1) == 1);
    CHECK(batch_parse(bytes, 5, 0, got, 4) == 0);
    CHECK(batch_parse(bytes, sizeof bytes, 1, got, 4) == 2 && got[0].x == 256 && got[0].z == 0x0410);

    const uint8_t high_first[] = { 0, 1, 0xff, 0xfe, 0x10, 4 };
    CHECK(batch_order(bytes, (batch_raw_t){ 3, -20, 4080 }) == 0);
    CHECK(batch_order(high_first, (batch_raw_t){ 3, -20, 4080 }) == 1);
    CHECK(batch_order(bytes, (batch_raw_t){ 3000, 3000, 0 }) == -1);       /* neither is it */
    const uint8_t same[] = { 5, 5, 5, 5, 5, 5 };                            /* both ways alike */
    CHECK(batch_order(same, (batch_raw_t){ 1285, 1285, 1285 }) == -1);
    const uint8_t either[] = { 0, 0, 0, 0, 15, 16 };    /* z is 4111 one way, 3856 the other */
    CHECK(batch_order(either, (batch_raw_t){ 0, 0, 3900 }) == -1);         /* both close: not told */
    CHECK(batch_order(either, (batch_raw_t){ 0, 0, 4700 }) == 0);

    CHECK(batch_spacing(192000, 6) == 0.032f);
    CHECK(batch_spacing(204000, 6) == 0.034f);          /* the sensor's clock runs a little slow */
    CHECK(batch_spacing(1000000, 32) > 0.0312f && batch_spacing(1000000, 32) < 0.0313f);
    CHECK(batch_spacing(3000000, 32) == 0.032f);        /* some were lost: the rate */
    CHECK(batch_spacing(50000, 32) == 0.032f);
    CHECK(batch_spacing(100, 0) == 0.032f);
}

static void rates(void)
{
    static drain_t d;
    static drain_rates_t r;
    drain_run_t run_ = {0};
    char line[160];
    uint32_t at = 100;
    CHECK(!drain_open(&d, 0));
    CHECK(!drain_rates_open(&r, 0));
    CHECK(r.n == 0 && r.mark == DRAIN_RATES_MARK);
    /* 15 minutes allowed to sleep, waking five times a second */
    for (int i = 0; i < 901; i++) {
        const drain_in_t in = { .gap_ms = 1000, .slept_ms = 950, .wakes = 5, .sleepy = true, .percent = 80,
                                .at = ++at, .time_known = true };
        if (!drain_step(&d, &run_, &in)) continue;
        drain_rate_add(&r, &d.line[d.n - 1], run_.rate);        /* "none" is noted too */
    }
    CHECK(d.n == 2 && r.n == 2);        /* the first line has nothing behind it */
    CHECK(drain_rate_of(&r, &d, 1) == 50);
    CHECK(drain_rate_of(&r, &d, 0) == DRAIN_NO_RATE);
    CHECK(drain_rate_of(NULL, &d, 1) == DRAIN_NO_RATE);
    drain_words(&d.line[1], drain_rate_of(&r, &d, 1), line, sizeof line);
    CHECK(strstr(line, "chip asleep 95%, 5.0 wakes a second") != NULL);
    drain_words(&d.line[0], DRAIN_NO_RATE, line, sizeof line);
    CHECK(strstr(line, "wakes") == NULL);
    /* never allowed to sleep: no figure */
    for (int i = 0; i < 901; i++) {
        const drain_in_t in = { .gap_ms = 1000, .lit = true, .percent = 79, .at = ++at, .time_known = true };
        drain_step(&d, &run_, &in);
    }
    CHECK(run_.rate == DRAIN_NO_RATE);

    {   /* the kept rates could not be read at the start: those noted since go after them */
        static drain_rates_t kept, since;
        kept = r;
        drain_rates_open(&since, 0);
        const drain_line_t later = { .at = at + 7, .percent = 70 };
        drain_rate_add(&since, &later, 62);
        drain_rates_append(&kept, &since);
        static drain_t both;
        both = d;
        both.line[both.n++] = later;
        CHECK(kept.n == r.n + 1 && drain_rate_of(&kept, &both, both.n - 1) == 62 && drain_rate_of(&kept, &both, 1) == 50);
    }

    {   /* lines can share a time: each keeps its own figure, or its lack of one */
        static drain_t two;
        static drain_rates_t their;
        drain_open(&two, 0);
        drain_rates_open(&their, 0);
        two.n = 3;
        two.line[0] = two.line[1] = two.line[2] = (drain_line_t){ .at = 9 };
        drain_rate_add(&their, &two.line[0], 30);
        drain_rate_add(&their, &two.line[1], DRAIN_NO_RATE);
        drain_rate_add(&their, &two.line[2], 70);
        CHECK(drain_rate_of(&their, &two, 0) == 30 && drain_rate_of(&their, &two, 1) == DRAIN_NO_RATE);
        CHECK(drain_rate_of(&their, &two, 2) == 70);
        their.n = 1;        /* an older line from before rates were noted gets none, not a newer one's */
        two.n = 2;
        CHECK(drain_rate_of(&their, &two, 1) == 30 && drain_rate_of(&their, &two, 0) == DRAIN_NO_RATE);
        two.line[1].percent = 40;   /* kept while its rate could not be: not given the other line's */
        CHECK(drain_rate_of(&their, &two, 1) == DRAIN_NO_RATE && drain_rate_of(&their, &two, 0) == 30);
        their.line[0].check = 0;    /* noted before rates said what was in their line: by time alone */
        CHECK(drain_rate_of(&their, &two, 1) == 30);
    }

    CHECK(drain_rates_open(&r, drain_rates_len(&r)) && r.n == 2);
    CHECK(!drain_rates_open(&r, drain_rates_len(&r) - 1) && r.n == 0);
    for (int i = 0; i < DRAIN_MOST + 3; i++) drain_rate_add(&r, &(drain_line_t){ .at = (uint32_t)i }, (uint16_t)i);
    CHECK(r.n == DRAIN_MOST && drain_rates_len(&r) == sizeof r);
    static drain_t old;
    old.n = 3;
    old.line[0] = (drain_line_t){ .at = 2 };
    old.line[1] = (drain_line_t){ .at = 3 };
    old.line[2] = (drain_line_t){ .at = DRAIN_MOST + 2 };
    CHECK(drain_rate_of(&r, &old, 0) == DRAIN_NO_RATE && drain_rate_of(&r, &old, 1) == 3);
    CHECK(drain_rate_of(&r, &old, 2) == DRAIN_MOST + 2);
}

int main(void)
{
    beat();
    batches();
    rates();
    sleeping();
    history();
    printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
