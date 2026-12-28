#include "boot_log.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_cpu_utils.h"
#include "esp_debug_helpers.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_private/panic_internal.h"
#include "esp_system.h"
#include "nvs.h"
#include "xtensa_context.h"

#include "restarts.h"

#define NAMESPACE "boot"
#define KEY "restarts"
#define KEY_BATTERY "battery"
#define KEY_RATES   "wakes"

/*
 * What is going on, each in one word that carries its own check (the word and its opposite), since
 * at power-on the memory is noise. One write each, so the two tasks need no lock.
 */
static RTC_NOINIT_ATTR uint32_t s_setup_word, s_state_word;

/* where a crash was: written by the crash handler and by nothing else */
#define CRASH_MARK 0x63726831u
static RTC_NOINIT_ATTR struct {
    uint32_t mark, n, pc[RESTART_PCS];
} s_crash;

static restarts_t s_list;
static drain_t *s_drain;            /* in PSRAM; NULL when there was no room */
static drain_run_t s_run;
static drain_rates_t *s_rates;      /* in PSRAM too */
static bool s_drain_read;           /* the kept history is in s_drain, or there is none */
static bool s_rates_read;           /* and the kept rates in s_rates likewise */
static int s_unrated;               /* the newest lines of s_drain whose rates are not kept yet */

static uint32_t checked(uint16_t value) { return value | (uint32_t)(uint16_t)~value << 16; }
static bool reads(uint32_t word) { return (uint16_t)word == (uint16_t)~(word >> 16); }

/* The kept history goes in front of what has been noted since the start. Until it has been read nothing
   is written over it. */
static void drain_load(nvs_handle_t h)
{
    if (!s_drain || s_drain_read) return;
    drain_t *kept = heap_caps_calloc(1, sizeof *kept, MALLOC_CAP_SPIRAM);
    if (!kept) return;
    size_t len = sizeof *kept;
    const esp_err_t err = nvs_get_blob(h, KEY_BATTERY, kept, &len);
    /* none there, or one too long to be ours: nothing to keep. Any other error: asked again */
    if (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND || err == ESP_ERR_NVS_INVALID_LENGTH) {
        drain_open(kept, err == ESP_OK ? len : 0);
        drain_append(kept, s_drain);
        memcpy(s_drain, kept, sizeof *kept);
        s_drain_read = true;
    }
    heap_caps_free(kept);
}

/* The same for the rates that go with the lines */
static void rates_load(nvs_handle_t h)
{
    if (!s_rates || s_rates_read) return;
    drain_rates_t *kept = heap_caps_calloc(1, sizeof *kept, MALLOC_CAP_SPIRAM);
    if (!kept) return;
    size_t len = sizeof *kept;
    const esp_err_t err = nvs_get_blob(h, KEY_RATES, kept, &len);
    if (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND || err == ESP_ERR_NVS_INVALID_LENGTH) {
        drain_rates_open(kept, err == ESP_OK ? len : 0);
        drain_rates_append(kept, s_rates);
        memcpy(s_rates, kept, sizeof *kept);
        s_rates_read = true;
    }
    heap_caps_free(kept);
}

void boot_log_setup(int stage) { s_setup_word = checked((uint16_t)stage); }

void boot_log_now(int battery, bool cable, bool song, bool dark)
{
    const unsigned flags = (cable ? RESTART_CABLE : 0) | (song ? RESTART_SONG : 0) | (dark ? RESTART_DARK : 0);
    s_state_word = checked((uint16_t)((battery >= 0 && battery <= 100 ? battery : RESTART_UNKNOWN) | flags << 8));
}

/*
 * The framework's crash handler, with the way the program got there noted first. It runs with the
 * system broken: it reads the stack with the framework's own checks and writes a few words.
 */
void __real_esp_panic_handler(panic_info_t *info);

void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t *info)
{
    const XtExcFrame *at = info->frame;
    s_crash.mark = 0;
    s_crash.n = 0;
    if (at) {
        esp_backtrace_frame_t f = { .pc = (uint32_t)at->pc, .sp = (uint32_t)at->a1, .next_pc = (uint32_t)at->a0,
                                    .exc_frame = at };
        s_crash.pc[s_crash.n++] = esp_cpu_process_stack_pc(f.pc);
        s_crash.mark = CRASH_MARK;      /* what there is so far counts, should the walk fail */
        while (s_crash.n < RESTART_PCS && f.next_pc && esp_stack_ptr_is_sane(f.sp)
               && esp_backtrace_get_next_frame(&f))
            s_crash.pc[s_crash.n++] = esp_cpu_process_stack_pc(f.pc);
    }
    __real_esp_panic_handler(info);
}

void boot_log_start(uint8_t power_on, uint8_t power_off)
{
    const esp_reset_reason_t why = esp_reset_reason();
    restart_t one = { .why = (uint8_t)why, .setup = RESTART_UNKNOWN, .battery = RESTART_UNKNOWN,
                      .power_on = power_on, .power_off = power_off };
    if (why != ESP_RST_POWERON) {
        if (reads(s_setup_word)) one.setup = (uint8_t)s_setup_word;
        if (reads(s_state_word)) {
            one.battery = (uint8_t)s_state_word;
            one.flags = (uint8_t)(s_state_word >> 8);
        }
        if (s_crash.mark == CRASH_MARK && s_crash.n <= RESTART_PCS) {
            one.n_pc = (uint8_t)s_crash.n;
            memcpy(one.pc, s_crash.pc, one.n_pc * sizeof one.pc[0]);
        }
    }
    /* nothing of this is carried into the next start */
    s_crash.mark = 0;
    s_setup_word = s_state_word = 0;

    s_drain = heap_caps_calloc(1, sizeof *s_drain, MALLOC_CAP_SPIRAM);
    if (s_drain) drain_open(s_drain, 0);    /* marked as ours even if nothing can be read now */
    s_rates = heap_caps_calloc(1, sizeof *s_rates, MALLOC_CAP_SPIRAM);
    if (s_rates) drain_rates_open(s_rates, 0);

    nvs_handle_t h;
    if (nvs_open(NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
        drain_load(h);
        rates_load(h);
        size_t len = sizeof s_list;
        if (nvs_get_blob(h, KEY, &s_list, &len) != ESP_OK || len != sizeof s_list) memset(&s_list, 0, sizeof s_list);
        restarts_add(&s_list, &one);
        esp_err_t err = nvs_set_blob(h, KEY, &s_list, sizeof s_list);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
        if (err != ESP_OK) ESP_LOGW("restarts", "not kept, error %d", err);
    } else {
        restarts_add(&s_list, &one);        /* this start can still be told */
    }
}

void boot_log_battery(const drain_in_t *in)
{
    if (!s_drain) return;
    const bool added = drain_step(s_drain, &s_run, in);
    if (added) {
        /* marked until its rate is kept: a line kept without one is never given another line's */
        s_drain->line[s_drain->n - 1].flags |= DRAIN_UNRATED;
        if (s_unrated < DRAIN_MOST) s_unrated++;
        if (s_rates) drain_rate_add(s_rates, s_drain->line[s_drain->n - 1].at, s_run.rate);
    }
    /* On the cable there may be no new line for hours: what was not kept is tried again without one */
    if (!drain_due(&s_run, added, in->gap_ms)) return;
    nvs_handle_t h;
    esp_err_t err = nvs_open(NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        drain_load(h);
        rates_load(h);
        /* The rates first, so that a power cut leaves an unused rate, not a line without its own. Rates
           that cannot be read or written do not hold back the lines. */
        esp_err_t rates = s_rates_read || !s_rates ? ESP_OK : ESP_FAIL;
        if (s_drain_read && s_rates_read && s_rates->n)
            rates = nvs_set_blob(h, KEY_RATES, s_rates, drain_rates_len(s_rates));
        if (s_drain_read && s_rates_read && rates == ESP_OK) {
            drain_rated(s_drain, s_unrated);
            s_unrated = 0;
        }
        err = s_drain_read ? nvs_set_blob(h, KEY_BATTERY, s_drain, drain_len(s_drain)) : ESP_FAIL;
        if (err == ESP_OK) err = nvs_commit(h);
        if (err == ESP_OK) err = rates;     /* tried again until they are kept too */
        nvs_close(h);
    }
    if (err == ESP_OK) s_run.unsaved = false;
    else ESP_LOGW("battery", "not kept, error %d", err);
}

void boot_log_say(void)
{
    char line[160];
    for (int i = 0; i < s_list.n; i++) {
        const restart_t *r = &s_list.at[i];
        restart_line(r, line, sizeof line);
        ESP_LOGI("restarts", "%s: %s", i ? "before" : "this start", line);
        if (r->n_pc) {
            line[0] = 0;
            for (int j = 0; j < r->n_pc && j < RESTART_PCS; j++) {
                const size_t at = strlen(line);
                snprintf(line + at, sizeof line - at, " 0x%08" PRIx32, r->pc[j]);
            }
            ESP_LOGI("restarts", "  it crashed at%s", line);
        }
    }
    if (s_list.n) {
        restart_power_line(s_list.at[0].power_on, s_list.at[0].power_off, line, sizeof line);
        ESP_LOGI("restarts", "power chip: %s", line);
    }
    if (!s_drain) return;
    for (int i = 0; i < s_drain->n; i++) {
        drain_words(&s_drain->line[i], drain_rate_of(s_rates, s_drain, i), line, sizeof line);
        ESP_LOGI("battery", "%s", line);
    }
    if (drain_summary(s_drain, line, sizeof line)) ESP_LOGI("battery", "%s", line);
}
