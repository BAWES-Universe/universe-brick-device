/*
 * What the power chip says about the cable and the battery. Plain C: the board reads the three
 * registers, this turns them into something steady.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* CHARGE_ bits */
enum {
    CHARGE_CABLE = 1,       /* power comes in by the cable */
    CHARGE_CHARGING = 2,    /* the battery is filling */
    CHARGE_FULL = 4,        /* the charger says it is done */
    CHARGE_BATTERY = 8,     /* a battery is connected */
};

typedef struct {
    uint8_t flags, pending;     /* what counts, and what the last look said */
    bool known;
    int8_t percent;             /* -1: none to show */
} charge_t;

/*
 * One look: registers 0x00, 0x01 and 0xA4 as read, or ok false when the chip did not answer. A
 * change of the bits counts only when two looks in a row agree; the first look counts at once.
 * Returns true when the bits that count changed.
 */
bool charge_look(charge_t *c, bool ok, uint8_t reg00, uint8_t reg01, uint8_t percent);
