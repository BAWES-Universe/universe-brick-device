#include "restarts.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "setup.h"

void restarts_add(restarts_t *list, const restart_t *one)
{
    if (list->version != RESTARTS_VERSION || list->n > RESTARTS_KEPT) {
        memset(list, 0, sizeof *list);
        list->version = RESTARTS_VERSION;
    }
    memmove(&list->at[1], &list->at[0], (RESTARTS_KEPT - 1) * sizeof list->at[0]);
    list->at[0] = *one;
    if (list->n < RESTARTS_KEPT) list->n++;
}

/* by the framework's numbers for them */
static const char *why_words(int why)
{
    static const char *const words[] = {
        "unknown reason", "power came on", "reset pin", "the program asked", "crash", "stuck with interrupts off",
        "stuck task", "watchdog", "woke from sleep", "supply voltage dropped", "SDIO", "USB", "debugger", "chip fuse error",
        "power glitch", "processor locked up",
    };
    return why >= 0 && why < (int)(sizeof words / sizeof *words) ? words[why] : "unknown reason";
}

/* adds to the end of what is in out */
static void add(char *out, size_t room, const char *a, const char *b)
{
    const size_t at = strlen(out);
    if (at < room) snprintf(out + at, room - at, "%s%s", a, b);
}

void restart_line(const restart_t *one, char *out, size_t room)
{
    if (!room) return;
    out[0] = 0;
    add(out, room, why_words(one->why), "");
    if (one->setup != RESTART_UNKNOWN && one->setup != SETUP_OFF) add(out, room, "; setup ", setup_stage_name(one->setup));
    if (one->battery != RESTART_UNKNOWN) {
        char number[8];
        snprintf(number, sizeof number, "%u%%", one->battery);
        add(out, room, "; battery ", number);
        add(out, room, one->flags & RESTART_CABLE ? ", cable in" : ", no cable", "");
        if (one->flags & RESTART_SONG) add(out, room, ", a song playing", "");
        if (one->flags & RESTART_DARK) add(out, room, ", screen dim or off", "");
    }
}

/* AXP2101 registers 0x20 and 0x21, a bit for each cause */
static void causes(char *out, size_t room, uint8_t bits, const char *const *names, int n)
{
    bool any = false;
    for (int i = 0; i < n; i++) {
        if (!(bits & (1u << i)) || !names[i]) continue;
        add(out, room, any ? " and " : "", names[i]);
        any = true;
    }
    if (!any) add(out, room, "nothing it noted", "");
}

void restart_power_line(uint8_t on, uint8_t off, char *out, size_t room)
{
    static const char *const up[] = { "the button", "the interrupt pin", "the cable", "the battery charging",
                                      "the battery being put in", "the enable pin" };
    static const char *const down[] = { "the button held", "the program", "the enable pin", "a low battery voltage",
                                        "too high a cable voltage", "a low supply voltage", "too high a supply voltage",
                                        "heat" };
    if (!room) return;
    out[0] = 0;
    add(out, room, "turned on by ", "");
    causes(out, room, on, up, (int)(sizeof up / sizeof *up));
    add(out, room, ", last turned off by ", "");
    causes(out, room, off, down, (int)(sizeof down / sizeof *down));
}
