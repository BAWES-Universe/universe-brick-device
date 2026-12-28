/*
 * The chip's sleep. With the screen off and no cable it sleeps between the things it still does
 * (the button, movement, a tap, the timers), and the processor's clock drops whenever there is
 * nothing to run, screen lit or not. Otherwise it stays awake: the rule is in core/nap.h.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"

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
/* Writes to the log whether sleep was ever turned down: the lines of the time are lost off the cable. */
void sleeper_say(void);
/* How long the chip has slept since the last call, in ms. */
uint32_t sleeper_take_slept(void);
/* How long sleep was allowed since the last call, in ms, and how often the chip woke in that time. */
uint32_t sleeper_take_allowed(uint32_t *wakes);

/* For a task that waits between looks while the chip may sleep: up to the next shared beat
   (core/nap.h), in ms or in ticks. The period is a multiple of the beat. */
uint32_t sleeper_beat_ms(uint32_t period_ms);
TickType_t sleeper_beat(uint32_t period_ms);
/* Puts the beat where the network's own timers fall, so that they share it. */
void sleeper_phase(uint32_t at_ms);

/* The two buttons. While the chip may sleep, a press wakes it by its level and is kept until it
   is asked for, however short it was. */
typedef enum { SLEEPER_BOOT, SLEEPER_PWR, SLEEPER_BUTTONS } sleeper_button_t;
/* Whether it is down now, or was since the last asking. level_down: what the pin says now. */
bool sleeper_button(sleeper_button_t which, bool level_down);
/* Called, outside the interrupt, when a press has just been caught. */
void sleeper_on_press(void (*call)(void));
