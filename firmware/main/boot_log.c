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
#define KEY_BATTERY "history"
#define KEY_BATTERY_OLD "battery"   /* where 0.9.20 and before keep it: read here, never written */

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
static bool s_drain_read;           /* the kept history is in s_drain, or there is none */
static drain_t *s_older;            /* in PSRAM: the list an earlier version keeps, if there is one */
static bool s_older_read;           /* it is in s_older, or there is none */

static uint32_t checked(uint16_t value) { return value | (uint32_t)(uint16_t)~value << 16; }
static bool reads(uint32_t word) { return (uint16_t)word == (uint16_t)~(word >> 16); }

/* The list is there, or there is none, or one too long to be ours. Any other error: asked again. */
static bool settled(esp_err_t err)
{
    return err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND || err == ESP_ERR_NVS_INVALID_LENGTH;
}

/* The list an earlier version keeps is only read and shown. A read that fails is asked again. */
static void older_load(nvs_handle_t h)
{
    if (s_older_read) return;
    drain_t *theirs = heap_caps_calloc(1, sizeof *theirs, MALLOC_CAP_SPIRAM);
    if (!theirs) return;
    size_t len = sizeof *theirs;
    const esp_err_t err = nvs_get_blob(h, KEY_BATTERY_OLD, theirs, &len);
    if (settled(err)) {
        drain_open(theirs, err == ESP_OK ? len : 0);
        s_older_read = true;
        if (theirs->n) {                    /* said as well: it may have run again */
            s_older = theirs;
            return;
        }
    }
    heap_caps_free(theirs);
}

/* The kept history goes in front of what has been noted since the start. Until it has been read nothing
   is written over it. */
static void drain_load(nvs_handle_t h)
{
    older_load(h);
    if (!s_drain || s_drain_read) return;
    drain_t *kept = heap_caps_calloc(1, sizeof *kept, MALLOC_CAP_SPIRAM);
    if (!kept) return;
    size_t len = sizeof *kept;
    const esp_err_t err = nvs_get_blob(h, KEY_BATTERY, kept, &len);
    const bool first = err == ESP_ERR_NVS_NOT_FOUND;        /* no list of this version yet */
    if (settled(err) && (!first || s_older_read)) {
        drain_open(kept, err == ESP_OK ? len : 0);
        if (first && s_older) drain_append(kept, s_older);  /* this one begins from that one */
        drain_append(kept, s_drain);
        memcpy(s_drain, kept, sizeof *kept);
        s_drain_read = true;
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

    nvs_handle_t h;
    if (nvs_open(NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
        drain_load(h);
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
    /* On the cable there may be no new line for hours: what was not kept is tried again without one */
    if (!drain_due(&s_run, drain_step(s_drain, &s_run, in), in->gap_ms)) return;
    nvs_handle_t h;
    esp_err_t err = nvs_open(NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        drain_load(h);
        err = s_drain_read ? nvs_set_blob(h, KEY_BATTERY, s_drain, drain_len(s_drain)) : ESP_FAIL;
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err == ESP_OK) s_run.unsaved = false;
    else ESP_LOGW("battery", "not kept, error %d", err);
}

static void battery_say(const drain_t *d)
{
    char line[160];
    for (int i = 0; i < d->n; i++) {
        drain_words(&d->line[i], line, sizeof line);
        ESP_LOGI("battery", "%s", line);
    }
    if (drain_summary(d, line, sizeof line)) ESP_LOGI("battery", "%s", line);
}

void boot_log_say(void)
{
    char line[160];
    nvs_handle_t h;
    if (!s_older_read && nvs_open(NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        older_load(h);
        nvs_close(h);
    }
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
    battery_say(s_drain);
    if (s_older) {
        ESP_LOGI("battery", "and the list 0.9.20 or before keeps:");
        battery_say(s_older);
    }
}
