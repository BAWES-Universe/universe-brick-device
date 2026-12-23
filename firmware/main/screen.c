#include "screen.h"

static void finger(lv_event_t *e)
{
    screen_t *s = lv_event_get_user_data(e);
    const lv_event_code_t code = lv_event_get_code(e);
    const double t = lv_tick_get() / 1000.0;

    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        world_touch_up(s->world, t);
        return;
    }
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    if (code == LV_EVENT_PRESSED) world_touch_down(s->world, (float)p.x, (float)p.y, t);
    else world_touch_move(s->world, (float)p.x, (float)p.y, t);
}

static void frame(lv_timer_t *timer)
{
    screen_t *s = lv_timer_get_user_data(timer);
    const uint32_t gap = lv_tick_elaps(s->last_tick);
    s->last_tick = lv_tick_get();

    if (s->before_frame) s->before_frame(s->world);
    world_step(s->world, (float)gap / 1000.0f);
    render_frame(s->render, s->world);

    for (int i = 0; i < s->render->nrects; i++) {
        const rect_t *r = &s->render->rects[i];
        const lv_area_t area = { r->x0, r->y0, r->x1, r->y1 };
        lv_obj_invalidate_area(s->canvas, &area);
    }
    s->frames++;
    if (s->render->nrects) s->updates++;
    if (gap > s->worst_ms) s->worst_ms = gap;
}

void screen_start(screen_t *s, lv_obj_t *parent, world_t *w, render_t *r,
                  void (*before_frame)(world_t *))
{
    *s = (screen_t){ .world = w, .render = r, .before_frame = before_frame };

    render_frame(r, w);     /* the first picture is ready before the canvas shows */

    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    s->canvas = lv_canvas_create(parent);
    lv_canvas_set_buffer(s->canvas, r->fb, SCREEN_PX, SCREEN_PX, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(s->canvas, 0, 0);
    lv_obj_add_flag(s->canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s->canvas, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s->canvas, finger, LV_EVENT_PRESSED, s);
    lv_obj_add_event_cb(s->canvas, finger, LV_EVENT_PRESSING, s);
    lv_obj_add_event_cb(s->canvas, finger, LV_EVENT_RELEASED, s);
    lv_obj_add_event_cb(s->canvas, finger, LV_EVENT_PRESS_LOST, s);

    s->last_tick = lv_tick_get();
    lv_timer_create(frame, SCREEN_FRAME_MS, s);
}

void screen_take_stats(screen_t *s, uint32_t *frames, uint32_t *updates, uint32_t *worst_ms)
{
    *frames = s->frames;
    *updates = s->updates;
    *worst_ms = s->worst_ms;
    s->frames = s->updates = s->worst_ms = 0;
}
