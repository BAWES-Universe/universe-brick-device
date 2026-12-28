/*
 * The board's voice for hold to talk (core/talkui.h says what the screens ask for): the microphones into
 * a recording, the recording to the link, and the answer's sound to the speaker. Everything is done by
 * a task of its own; these three are for the drawing task and never wait.
 */
#pragma once

#include <stdbool.h>

#include "talkui.h"

void talk_board_start(void);                    /* after audio_start and link_net_start */
void talk_board_ask(const talkask_t *ask);      /* every frame */
void talk_board_in(talkin_t *in);               /* every frame */
bool talk_board_open(void);                     /* a turn is under way: Wi-Fi and the link stay up */
