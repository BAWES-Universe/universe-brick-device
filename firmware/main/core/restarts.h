/*
 * The last few times the Brick started, and what is known of why: for the log, after the fact. Plain
 * C; boot_log.c gathers it on the board and keeps it. Nothing here is about a person: numbers for
 * what the chip and the setup screen were doing, and places in the program where it failed.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define RESTARTS_KEPT 8
#define RESTART_PCS 8
#define RESTART_UNKNOWN 0xFF        /* setup's stage or the battery, when nothing was noted */

enum { RESTART_CABLE = 1, RESTART_SONG = 2, RESTART_DARK = 4 };

typedef struct {
    uint8_t why;                    /* the framework's reset reason */
    uint8_t setup;                  /* setup's stage just before */
    uint8_t battery;                /* percent just before */
    uint8_t flags;                  /* RESTART_*, just before */
    uint8_t power_on, power_off;    /* the power chip's own words for why it went on and off */
    uint8_t n_pc, spare;
    uint32_t pc[RESTART_PCS];       /* where a crash was, innermost first */
} restart_t;

typedef struct {
    uint8_t version, n, spare[2];
    restart_t at[RESTARTS_KEPT];    /* newest first */
} restarts_t;

#define RESTARTS_VERSION 1

/* Puts one at the front; a list that does not read is started again. */
void restarts_add(restarts_t *list, const restart_t *one);
/* "supply voltage dropped; setup waiting; battery 34%, no cable" */
void restart_line(const restart_t *one, char *out, size_t room);
/* The power chip's two registers in words: "turned on by the button, last turned off by low voltage" */
void restart_power_line(uint8_t on, uint8_t off, char *out, size_t room);
