/*
 * The touch chip, read in a small task of its own on core 0: a read sleeps between asking and
 * reading, longer when the chip is slow to answer, and no frame has to wait for that.
 */
#pragma once

#include "esp_lcd_touch.h"
#include "lvgl.h"

/* Gives the screen its finger. False: it could not, and there is no touch. */
/* More than one finger was on the glass since the last asking: a palm or cloth, not a tap. */
bool touch_several(void);
bool touch_start(lv_display_t *disp, esp_lcd_touch_handle_t chip);

/* Called from the touch task while the chip may sleep, when a finger has come or gone. */
void touch_on_news(void (*call)(void));

/* For the sleeping chip. On: a finger on the glass wakes it, and the chip is then asked directly,
   since its call is not heard by a sleeping chip. Off: as before. */
void touch_nap(bool on);
/* The sleep path, after every sleep or try at one. by_pin: a pin ended it. */
void touch_woke(bool by_pin);
lv_indev_t *touch_indev(void);  /* NULL when there is no touch */
