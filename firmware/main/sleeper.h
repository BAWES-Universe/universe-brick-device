/*
 * The chip's sleep. With the screen off and no cable it sleeps between the things it still does
 * (the button, movement, a tap, the timers), and the processor's clock drops whenever there is
 * nothing to run, screen lit or not. Otherwise it stays awake: the rule is in core/nap.h.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "nap.h"

/* Once, before the screen task runs. Until the rule says otherwise the chip stays awake. */
void sleeper_start(void);
/* The screen task, as it lights the screen (awake from this moment) and after it has put it out. */
void sleeper_lit(void);
void sleeper_dark(void);
/* Every reading of the power chip. */
void sleeper_power(bool ok, bool cable);
/* The main task, every pass: in.dark, in.up_ms and in.usb_host are filled in here. off: put off
   with the power button, so a tap on the glass is of no interest. */
void sleeper_look(nap_in_t in, bool off);
bool sleeper_sleepy(void);          /* any task: sleep is allowed, so look at things less often */
/* How long the chip has slept since the last call, in ms. */
uint32_t sleeper_take_slept(void);
