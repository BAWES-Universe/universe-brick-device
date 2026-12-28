/*
 * Where LVGL's memory comes from. LVGL draws one black screen at start-up and after that only keeps
 * the finger and the frame timer (screen.c), so its 32 KB pool is in slow memory: the internal memory
 * it had is what Wi-Fi and the secure connections are short of. Included by LVGL itself (see the
 * project's CMakeLists.txt).
 */
#pragma once

#include <stddef.h>

#include "esp_heap_caps.h"

static inline void *brick_lvgl_pool(size_t size) { return heap_caps_malloc(size, MALLOC_CAP_SPIRAM); }
