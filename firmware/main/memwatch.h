/*
 * Free internal memory at its lowest, for the log. The system keeps a low point for each of its
 * pieces of memory and adds them up, though they were not reached at the same moment: counted from
 * power-on that read 32 KB too low. So it is counted from memwatch_init(), and again from the start
 * of each watched stretch of work. There is one watch in the whole system, so those who want it
 * share it: while two stretches overlap, the low point is that of both together.
 */
#pragma once

#include <stdbool.h>

#include <stddef.h>

void memwatch_init(void);       /* first thing in app_main */
bool memwatch_start(void);      /* false: memwatch_window() is then not one stretch's own */
void memwatch_stop(void);       /* only after a start that returned true */
size_t memwatch_window(void);   /* the low point of the stretch being watched */
size_t memwatch_lowest(void);   /* the low point since memwatch_init() */
