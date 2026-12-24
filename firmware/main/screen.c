#include <math.h>

#include "screen.h"

static void finger(lv_event_t *e)
{
    screen_t *s = lv_event_get_user_data(e);
    const lv_event_code_t code = lv_event_get_code(e);
    const double t = lv_tick_get() / 1000.0;

    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s->finger_down = false;
        if (s->touch_swallowed) s->touch_swallowed = false;
        else world_touch_up(s->world, t);
        return;
    }
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    if (code == LV_EVENT_PRESSED) {
        s->finger_down = s->touched = true;
        s->finger_x = p.x;
        s->finger_y = p.y;
        s->finger_still_ms = 0;
        s->pressed = true;
        /* a finger on a sleeping or dimmed Brick only wakes it */
        s->touch_swallowed = !power_is_awake(&s->power);
        if (!s->touch_swallowed) world_touch_down(s->world, (float)p.x, (float)p.y, t);
        return;
    }
    if (LV_ABS(p.x - s->finger_x) + LV_ABS(p.y - s->finger_y) >= FINGER_MOVED_PX) {
        s->finger_x = p.x;
        s->finger_y = p.y;
        s->finger_still_ms = 0;
        s->touched = true;
    }
    if (!s->touch_swallowed) world_touch_move(s->world, (float)p.x, (float)p.y, t);
}

/* Draws this frame and tells LVGL what changed. */
static void draw(screen_t *s)
{
    render_frame(s->render, s->world);
    for (int i = 0; i < s->render->nrects; i++) {
        const rect_t *r = &s->render->rects[i];
        /* areas are told in the canvas's place on the screen, which the nudge moves */
        lv_area_t at;
        lv_obj_get_coords(s->canvas, &at);
        const lv_area_t area = { r->x0 + at.x1, r->y0 + at.y1, r->x1 + at.x1, r->y1 + at.y1 };
        lv_obj_invalidate_area(s->canvas, &area);
    }
    if (s->render->nrects) s->updates++;
}

static void nudge(screen_t *s)
{
    static const int8_t place[4][2] = { { 0, 0 }, { NUDGE_PX, 0 }, { NUDGE_PX, NUDGE_PX }, { 0, NUDGE_PX } };
    s->nudge = (s->nudge + 1) % 4;
    s->nudge_ms = 0;
    lv_obj_set_pos(s->canvas, place[s->nudge][0], place[s->nudge][1]);
    lv_obj_update_layout(s->canvas);
}

static void light(screen_t *s, int percent)
{
    if (percent == s->lit) return;
    s->lit = percent;
    if (s->board.brightness) s->board.brightness(percent);
}

static void frame(lv_timer_t *timer)
{
    screen_t *s = lv_timer_get_user_data(timer);
    const uint32_t gap = lv_tick_elaps(s->last_tick);
    s->last_tick = lv_tick_get();

    screen_in_t in = { .seconds = s->last_tick / 1000.0 };
    if (s->board.input) s->board.input(&in);

    const power_state_t was = s->power.state;
    if (s->finger_down && s->finger_still_ms < FINGER_STILL_MS) s->finger_still_ms += gap;
    const bool resting = s->finger_down && s->finger_still_ms < FINGER_STILL_MS;
    /* A finger on a screen lying nearly flat says which way is up. Each such touch is one vote,
       so one made lying in bed, looking up at it, does not turn the answer round. */
    int *votes = &s->world->app.ctl.up_votes;
    if (s->pressed && fabsf(in.face_z) > FACE_DOWN_G) {
        *votes += in.face_z > 0 ? 1 : -1;
        *votes = LV_CLAMP(-FACE_VOTES_MAX, *votes, FACE_VOTES_MAX);
    }
    s->pressed = false;
    const int up_sign = *votes >= FACE_VOTES_NEEDED ? 1 : *votes <= -FACE_VOTES_NEEDED ? -1 : 0;
    if (in.has_battery) s->world->app.ctl.battery = in.battery;
    const bool alarm = world_background(s->world, in.seconds, (float)gap / 1000.0f);
    /* The timer rings only once, so its wake is kept until the screen is really lit. */
    if (alarm) s->alarm_due = true;
    const int turned = power_face(&s->power, gap, in.face_z, up_sign);
    /* lying on its face, a knock on the table is not a reason to light up */
    const bool stirred = (in.moved || in.shaken) && !s->power.face_down;
    const bool activity = resting || s->touched || in.button || stirred || s->alarm_due || turned < 0
                          || (was == POWER_AWAKE && world_busy(s->world));
    s->touched = false;
    s->power.bright = s->world->app.ctl.bright;
    if (in.button && was != POWER_AWAKE) s->button_swallowed = true;

    /* turning it over does not cancel the timer's wake */
    const bool turn_off = turned > 0 && !s->alarm_due;
    if (turn_off) power_sleep_now(&s->power);
    const panel_cmd_t cmd = power_step(&s->power, gap, activity && !turn_off);

    /* the light is zero before the screen goes off, and again before it comes back on */
    if (cmd == PANEL_SLEEP) light(s, 0);
    if (cmd == PANEL_ON) {
        s->lit = -1;
        light(s, 0);
    }
    const bool refused = cmd != PANEL_NONE && s->board.panel && !s->board.panel(cmd);
    if (refused) power_panel_failed(&s->power, cmd);
    if (was == POWER_AWAKE && s->power.state != POWER_AWAKE) world_doze(s->world);
    if (was != POWER_AWAKE && s->power.state == POWER_AWAKE) world_wake(s->world);
    if (s->power.state == POWER_AWAKE) s->alarm_due = false;
    if (cmd == PANEL_SLEEP) lv_timer_set_period(s->timer, SCREEN_ASLEEP_FRAME_MS);
    if (cmd == PANEL_SLEEP_OUT) lv_timer_set_period(s->timer, SCREEN_FRAME_MS);

    if (power_draws(&s->power)) {
        world_set_tilt(s->world, in.tilt_x, in.tilt_y);
        world_set_level(s->world, in.level_x, in.level_y);
        if (in.shaken && was == POWER_AWAKE) world_shake(s->world);
        world_button(s->world, in.button && !s->button_swallowed, in.seconds);
        if (cmd == PANEL_ON && !refused) {
            /* the whole picture, in a new place, before any light */
            nudge(s);
            render_reset(s->render);
            world_step(s->world, (float)SCREEN_FRAME_MS / 1000.0f);
            draw(s);
            lv_obj_invalidate(lv_obj_get_parent(s->canvas));
            lv_refr_now(NULL);
        } else {
            s->nudge_ms += gap;
            if (s->nudge_ms >= NUDGE_EVERY_MS && power_is_awake(&s->power) && !s->finger_down) nudge(s);
            world_step(s->world, (float)gap / 1000.0f);
            draw(s);
        }
        light(s, s->power.brightness);
    } else {
        light(s, 0);
    }
    if (!in.button) s->button_swallowed = false;

    s->frames++;
    if (gap > s->worst_ms && was != POWER_ASLEEP) s->worst_ms = gap;
}

void screen_start(screen_t *s, lv_obj_t *parent, world_t *w, render_t *r, const screen_board_t *board)
{
    *s = (screen_t){ .world = w, .render = r, .lit = -1 };
    if (board) s->board = *board;
    power_init(&s->power);

    render_frame(r, w);     /* the first picture is ready before the canvas shows */

    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(parent, lv_color_black(), 0);     /* shows at the edge after a nudge */
    lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);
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
    s->timer = lv_timer_create(frame, SCREEN_FRAME_MS, s);
}

void screen_take_stats(screen_t *s, uint32_t *frames, uint32_t *updates, uint32_t *worst_ms)
{
    *frames = s->frames;
    *updates = s->updates;
    *worst_ms = s->worst_ms;
    s->frames = s->updates = s->worst_ms = 0;
}
