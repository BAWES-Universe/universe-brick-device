/*
 * Why the Brick started, and what it was doing just before: see core/restarts.h. What was going on
 * is noted in memory that a restart leaves alone; the last few starts are kept in the settings, one
 * small write a start.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "drain.h"

/* Once, after the settings are ready and before anything notes what it is doing. */
void boot_log_start(uint8_t power_on, uint8_t power_off);
void boot_log_setup(int stage);             /* the net task: setup's stage */
void boot_log_now(int battery, bool cable, bool song, bool dark);      /* the main task */
void boot_log_battery(const drain_in_t *in);    /* the main task, every pass: see core/drain.h */
void boot_log_say(void);                    /* the starts, newest first, and what the battery did */
