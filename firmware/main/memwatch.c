#include "memwatch.h"

#include <stdatomic.h>
#include <stdint.h>

#include "esp_heap_caps.h"

static atomic_int s_held;
static atomic_size_t s_low = SIZE_MAX;  /* the lowest of the stretches that are over */

size_t memwatch_window(void)
{
    return heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
}

size_t memwatch_lowest(void)
{
    const size_t now = memwatch_window(), before = atomic_load(&s_low);
    return now < before ? now : before;
}

/* Counts the low point afresh from here. What it was is kept first: it is never stopped, since that
   would bring back the figure counted from power-on. */
static bool from_here(void)
{
    const size_t now = memwatch_window();
    size_t low = atomic_load(&s_low);
    while (now < low && !atomic_compare_exchange_weak(&s_low, &low, now)) { }
    return heap_caps_monitor_local_minimum_free_size_start() == ESP_OK;
}

void memwatch_init(void)
{
    /* what the low point was before this is not kept: that is the figure that misled */
    heap_caps_monitor_local_minimum_free_size_start();
}

bool memwatch_start(void)
{
    if (atomic_fetch_add(&s_held, 1)) return true;
    if (from_here()) return true;
    atomic_fetch_sub(&s_held, 1);
    return false;
}

void memwatch_stop(void)
{
    atomic_fetch_sub(&s_held, 1);
}
