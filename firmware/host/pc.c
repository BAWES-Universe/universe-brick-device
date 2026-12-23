#include "pc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint16_t pc_panel[SCREEN_PX * SCREEN_PX];
static uint32_t s_ms;
static int s_x, s_y;
static bool s_down;
int pc_odd_windows, pc_flushes;

void pc_jump(uint32_t ms) { s_ms += ms; }
uint32_t pc_clock(void) { return s_ms; }

void pc_load_scene(scene_t scene, uint16_t *dst)
{
    static const char *const name[] = { "sunset", "night", "rain" };
    const size_t size = SCREEN_PX * SCREEN_PX * sizeof(uint16_t);
    if (scene == SCENE_BLACK) {
        memset(dst, 0, size);
        return;
    }
    char path[600];
    snprintf(path, sizeof path, "%s/scene_%s.bin", ASSET_DIR, name[scene]);
    FILE *f = fopen(path, "rb");
    if (!f || fread(dst, 1, size, f) != size) {
        fprintf(stderr, "cannot read %s\n", path);
        exit(1);
    }
    fclose(f);
}

static uint32_t tick(void) { return s_ms; }

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    const int w = a->x2 - a->x1 + 1;
    pc_flushes++;
    /* the panel only takes windows from an even pixel to an odd one */
    if ((a->x1 & 1) || (a->y1 & 1) || !(a->x2 & 1) || !(a->y2 & 1)) pc_odd_windows++;
    for (int y = a->y1; y <= a->y2; y++)
        memcpy(&pc_panel[y * SCREEN_PX + a->x1], px + (size_t)(y - a->y1) * w * 2, (size_t)w * 2);
    lv_display_flush_ready(d);
}

static void read_finger(lv_indev_t *i, lv_indev_data_t *data)
{
    data->point.x = s_x;
    data->point.y = s_y;
    data->state = s_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void even_windows(lv_event_t *e)
{
    lv_area_t *a = lv_event_get_param(e);
    a->x1 &= ~1;
    a->y1 &= ~1;
    a->x2 |= 1;
    a->y2 |= 1;
}

lv_display_t *pc_display_start(void)
{
    static uint8_t buf1[SCREEN_PX * 30 * 2], buf2[SCREEN_PX * 30 * 2];   /* as on the board */
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *d = lv_display_create(SCREEN_PX, SCREEN_PX);
    lv_display_set_buffers(d, buf1, buf2, sizeof buf1, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d, flush);
    lv_display_add_event_cb(d, even_windows, LV_EVENT_INVALIDATE_AREA, NULL);
    lv_indev_t *i = lv_indev_create();
    lv_indev_set_type(i, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(i, read_finger);
    return d;
}

void pc_run(uint32_t ms)
{
    for (uint32_t i = 0; i < ms; i++) {
        s_ms++;
        lv_timer_handler();
    }
}

void pc_finger(int x, int y, bool down)
{
    s_x = x;
    s_y = y;
    s_down = down;
}
