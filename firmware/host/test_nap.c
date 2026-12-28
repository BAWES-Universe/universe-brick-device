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
    drain_line_t l = { .at = 42, .percent = 7, .rate = DRAIN_NO_RATE };
    drain_words(&l, line, sizeof line);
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

/* A full list of eight-byte lines in d, as 0.9.20 kept one: its length */
static size_t old_list(drain_t *d)
{
    const uint16_t head[2] = { DRAIN_OLD_MARK, DRAIN_MOST };
    uint8_t *to = (uint8_t *)d;
    memcpy(to, head, sizeof head);
    for (int i = 0; i < DRAIN_MOST; i++) {
        const struct { uint32_t at; uint8_t percent, lit, slept, flags; } one = {
            1000u + (uint32_t)i, (uint8_t)(i % 101), (uint8_t)(i % 7), (uint8_t)(i % 11), DRAIN_TIME };
        memcpy(to + sizeof head + i * 8, &one, 8);
    }
    return sizeof head + DRAIN_MOST * 8;
}

static void rates(void)
{
    static drain_t d;
    drain_run_t run_ = {0};
    char line[160];
    uint32_t at = 100;
    CHECK(!drain_open(&d, 0));
    /* 15 minutes allowed to sleep, waking five times a second */
    for (int i = 0; i < 901; i++) {
        const drain_in_t in = { .gap_ms = 1000, .slept_ms = 950, .wakes = 5, .sleepy_ms = 1000, .percent = 80,
                                .at = ++at, .time_known = true };
        drain_step(&d, &run_, &in);
    }
    CHECK(d.n == 2);                    /* the first line has nothing behind it */
    CHECK(d.line[0].rate == DRAIN_NO_RATE && d.line[1].rate == 50);
    drain_words(&d.line[1], line, sizeof line);
    CHECK(strstr(line, "chip asleep 95%, 5.0 wakes a second") != NULL);
    drain_words(&d.line[0], line, sizeof line);
    CHECK(strstr(line, "wakes") == NULL);
    /* never allowed to sleep: no figure */
    for (int i = 0; i < 901; i++) {
        const drain_in_t in = { .gap_ms = 1000, .lit = true, .percent = 79, .at = ++at, .time_known = true };
        drain_step(&d, &run_, &in);
    }
    CHECK(d.n == 3 && d.line[2].rate == DRAIN_NO_RATE);
    /* sleep allowed for half of each look: the wakes are counted against that half */
    for (int i = 0; i < 901; i++) {
        const drain_in_t in = { .gap_ms = 1000, .sleepy_ms = 500, .wakes = 5, .percent = 78, .at = ++at,
                                .time_known = true };
        drain_step(&d, &run_, &in);
    }
    CHECK(d.n == 4 && d.line[3].rate == 100);

    static drain_t back;                /* a line is kept and read with its figure */
    memcpy(&back, &d, drain_len(&d));
    CHECK(drain_open(&back, drain_len(&d)) && back.line[1].rate == 50);

    /* the list as 0.9.20 and before kept it, full: every line says what it did, without a figure */
    static drain_t was;
    size_t len = old_list(&was);
    CHECK(drain_open(&was, len) && was.mark == DRAIN_MARK && was.n == DRAIN_MOST);
    for (int i = 0; i < DRAIN_MOST; i++) {
        const drain_line_t *l = &was.line[i];
        CHECK(l->at == 1000u + (uint32_t)i && l->percent == i % 101 && l->lit == i % 7 && l->slept == i % 11
              && l->flags == DRAIN_TIME && l->rate == DRAIN_NO_RATE);
    }
    len = old_list(&was);
    CHECK(!drain_open(&was, len - 1) && was.n == 0);

    /* an earlier version's list is taken in */
    static drain_t mine, theirs;
    drain_open(&mine, 0);
    drain_open(&theirs, 0);
    mine.n = 1, mine.line[0] = (drain_line_t){ .at = 5, .percent = 90, .rate = 50 };
    theirs.n = 2;
    theirs.line[0] = (drain_line_t){ .at = 7, .percent = 80, .rate = DRAIN_NO_RATE };
    theirs.line[1] = (drain_line_t){ .at = 8, .percent = 79, .rate = DRAIN_NO_RATE };
    drain_take(&mine, &theirs);
    CHECK(mine.n == 3 && mine.line[0].rate == 50 && mine.line[1].at == 7 && mine.line[2].at == 8);
    drain_take(&mine, &theirs);             /* a save cut short before the erasing: not twice */
    CHECK(mine.n == 3);
    theirs.line[theirs.n++] = (drain_line_t){ .at = 9 };
    drain_take(&mine, &theirs);             /* written to again before it was erased: what is new */
    CHECK(mine.n == 4 && mine.line[3].at == 9);
    CHECK(drain_erased(&mine) && !drain_erased(&mine));
    theirs.n = 1;                           /* after a return to it: a line just like one already here */
    drain_take(&mine, &theirs);
    CHECK(mine.n == 5 && mine.line[4].at == 7);
    theirs.n = 0;
    drain_take(&mine, &theirs);
    CHECK(mine.n == 5 && !mine.taken);

    /* the same cut short with a full list, which has since dropped a line for a new one */
    len = old_list(&was);
    drain_open(&was, len);
    drain_open(&mine, 0);
    drain_take(&mine, &was);
    const drain_line_t newer = { .at = 5000, .percent = 33, .rate = 70 };
    static drain_t since;
    drain_open(&since, 0);
    since.n = 1, since.line[0] = newer;
    drain_append(&mine, &since);
    memcpy(&back, &mine, drain_len(&mine));
    CHECK(drain_open(&back, drain_len(&mine)));
    drain_take(&back, &was);
    CHECK(back.n == DRAIN_MOST && back.line[DRAIN_MOST - 1].at == 5000 && back.line[0].at == 1001);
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
