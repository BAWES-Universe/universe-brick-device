#include <math.h>

#include "screen.h"

#define MENU_ENTRANCE_S .6      /* the circle and the eight icons have all landed by then */
#define PLUG_WAKES_MS 60000     /* asleep for less than this, a cable wakes it */

static void finger(lv_event_t *e)
{
    screen_t *s = lv_event_get_user_data(e);
    const lv_event_code_t code = lv_event_get_code(e);
    const double t = lv_tick_get() / 1000.0;

    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s->finger_down = false;
        s->finger_old = false;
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

static int64_t micros(const screen_t *s) { return s->board.micros ? s->board.micros() : 0; }

/* where the picture sits: moved a little now and then, so that nothing stays on the same pixels */
static const int8_t PLACE[4][2] = { { 0, 0 }, { NUDGE_PX, 0 }, { NUDGE_PX, NUDGE_PX }, { 0, NUDGE_PX } };

/*
 * A window costs the panel some time to open, whatever its size. Two areas whose common box holds
 * this few pixels more than the two of them go out as one.
 */
#define JOIN_PX 512

/* One line about the visit that just ended, and a clean slate for the next. */
static void visit_over(screen_t *s, view_t next)
{
    visit_t *v = &s->visit;
    if (v->frames >= 10 && v->moving_ms && s->board.note) {
        const uint32_t draw = (uint32_t)(v->draw_us / v->frames / 100);
        const uint32_t send = v->sends ? (uint32_t)(v->send_us / v->sends / 100) : 0;
        char line[128];
        lv_snprintf(line, sizeof line, "left %s: %u fps while moving, worst frame %u ms, draw %u.%u ms, send %u.%u ms, %u frames",
                    world_view_name(v->view), (unsigned)((v->frames * 1000 + v->moving_ms / 2) / v->moving_ms),
                    (unsigned)v->worst_ms, (unsigned)(draw / 10), (unsigned)(draw % 10), (unsigned)(send / 10),
                    (unsigned)(send % 10), (unsigned)v->frames);
        s->board.note(line);
    }
    *v = (visit_t){ .view = next };
}

static int area_px(rect_t a) { return (a.x1 - a.x0 + 1) * (a.y1 - a.y0 + 1); }

/* One area of the picture, in strips: each is painted while the one before is on its way out. */
static void send_area(screen_t *s, rect_t a)
{
    const int nx = PLACE[s->nudge][0], ny = PLACE[s->nudge][1];
    /* what has been moved off the edge is not there to send */
    if (a.x1 > SCREEN_PX - 1 - nx) a.x1 = (int16_t)(SCREEN_PX - 1 - nx);
    if (a.y1 > SCREEN_PX - 1 - ny) a.y1 = (int16_t)(SCREEN_PX - 1 - ny);
    if (a.x0 > a.x1) return;
    const int w = a.x1 - a.x0 + 1;
    for (int y = a.y0; y <= a.y1; y += STRIP_LINES) {
        const int h = a.y1 - y + 1 < STRIP_LINES ? a.y1 - y + 1 : STRIP_LINES;
        const rect_t piece = { a.x0, (int16_t)y, a.x1, (int16_t)(y + h - 1) };
        const int64_t t0 = micros(s);
        uint16_t *strip = s->board.strip();
        if (!strip) {
            s->whole = true;        /* the panel still has both: all of it again, later */
            return;
        }
        const int64_t t1 = micros(s);
        render_strip(s->render, piece, strip);
        const int64_t t2 = micros(s);
        strip_pack(strip, a.x0, w, h);
        const int64_t t3 = micros(s);
        if (!s->board.send(a.x0 + nx, y + ny, a.x1 + 1 + nx, y + h + ny, strip)) s->whole = true;
        const int64_t t4 = micros(s);
        s->cost.wait_us += (uint32_t)(t1 - t0 + t4 - t3);
        s->cost.paint_us += (uint32_t)(t2 - t1);
        s->cost.pack_us += (uint32_t)(t3 - t2);
        s->cost.pieces++;
        s->cost.pixels += (uint32_t)(w * h);
    }
}

/* black, to a window of the panel itself */
static void send_black(screen_t *s, int x0, int y0, int x1, int y1)
{
    for (int y = y0; y < y1; y += STRIP_LINES) {
        const int h = y1 - y < STRIP_LINES ? y1 - y : STRIP_LINES;
        uint16_t *strip = s->board.strip();
        if (!strip) {
            s->whole = true;
            return;
        }
        lv_memzero(strip, (size_t)(x1 - x0) * (size_t)h * sizeof *strip);
        if (!s->board.send(x0, y, x1, y + h, strip)) s->whole = true;
    }
}

/* Draws this frame and sends what changed. */
static void draw(screen_t *s)
{
    if (s->world->view != s->visit.view) visit_over(s, s->world->view);
    const int64_t began = micros(s);
    render_frame(s->render, s->world);
    s->cost = (frame_cost_t){ .list_us = (uint32_t)(micros(s) - began) };
    const bool send = s->board.strip && s->board.send;
    if (send && s->whole) {
        /* the picture has moved: the edge it left goes black, and all of it goes to its new place */
        s->whole = false;           /* set again by a piece that does not go out */
        const int nx = PLACE[s->nudge][0], ny = PLACE[s->nudge][1];
        if (nx) send_black(s, 0, 0, nx, SCREEN_PX);
        if (ny) send_black(s, 0, 0, SCREEN_PX, ny);
        send_area(s, (rect_t){ 0, 0, SCREEN_PX - 1, SCREEN_PX - 1 });
    } else if (send) {
        const rect_t *r = s->render->rects;
        const int n = s->render->nrects;
        for (int i = 0; i < n && !s->whole;) {
            rect_t a = r[i++];
            while (i < n) {
                const rect_t b = r[i];
                const rect_t both = { a.x0 < b.x0 ? a.x0 : b.x0, a.y0 < b.y0 ? a.y0 : b.y0,
                                      a.x1 > b.x1 ? a.x1 : b.x1, a.y1 > b.y1 ? a.y1 : b.y1 };
                if (area_px(both) > area_px(a) + area_px(b) + JOIN_PX) break;
                a = both;
                i++;
            }
            send_area(s, a);
        }
    }
    s->visit.drew = s->cost.pieces > 0 || s->render->nrects > 0;
    if (s->visit.drew) {
        s->visit.frames++;
        s->visit.draw_us += s->cost.list_us + s->cost.paint_us + s->cost.pack_us;
        s->visit.send_us += s->cost.wait_us;
        s->visit.sends++;
    }
    if (s->visit.drew) s->updates++;
    if (s->render->dropped && !s->told_dropped) {
        s->told_dropped = true;
        if (s->board.note) s->board.note("the drawing list filled up: something was not drawn");
    }
}

static void nudge(screen_t *s)
{
    s->nudge = (s->nudge + 1) % 4;
    s->nudge_ms = 0;
    s->whole = true;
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
    /* the time since the last frame holds what that frame took to draw and send */
    if (s->menu_frames && gap > s->menu_worst_ms) s->menu_worst_ms = gap;
    if (s->visit.drew) {
        s->visit.moving_ms += gap;
        if (gap > s->visit.worst_ms) s->visit.worst_ms = gap;
        s->visit.drew = false;
    }

    screen_in_t in = { .seconds = s->last_tick / 1000.0 };
    if (s->board.input) s->board.input(&in);

    const power_state_t was = s->power.state;
    if (s->finger_down && s->finger_still_ms < FINGER_STILL_MS) s->finger_still_ms += gap;
    const bool resting = s->finger_down && !s->finger_old && s->finger_still_ms < FINGER_STILL_MS;
    /* A finger on a screen lying nearly flat says which way is up. Each such touch is one vote,
       so one made lying in bed, looking up at it, does not turn the answer round. */
    int *votes = &s->world->app.ctl.up_votes;
    if (s->pressed && fabsf(in.face_z) > FACE_DOWN_G) {
        *votes += in.face_z > 0 ? 1 : -1;
        *votes = LV_CLAMP(-FACE_VOTES_MAX, *votes, FACE_VOTES_MAX);
    }
    s->pressed = false;
    const int up_sign = *votes >= FACE_VOTES_NEEDED ? 1 : *votes <= -FACE_VOTES_NEEDED ? -1 : 0;
    const bool alarm = world_background(s->world, in.seconds, (float)gap / 1000.0f);
    /* a cable going in, told apart from one that was there at the start */
    bool plugged = false;
    if (in.has_battery) {
        world_set_charge(s->world, in.battery, in.charge);
        plugged = s->charge_seen && !s->cable && (in.charge & CHARGE_CABLE);
        s->cable = in.charge & CHARGE_CABLE;
        s->charge_seen = true;
    }
    s->dark_ms = power_draws(&s->power) ? 0 : s->dark_ms + gap;
    const int turned = power_face(&s->power, gap, in.face_z, up_sign);

    /* a short press of the power button: off if it is on, on if it is off or on its way off */
    bool key_off = false, key_on = false;
    s->quiet_ms = s->quiet_ms > gap ? s->quiet_ms - gap : 0;
    /* what the press was for is settled as the button goes down: something else may wake it first */
    if (in.power_button && !s->key.down) s->key_dark = s->power.state == POWER_FADING || s->power.state == POWER_ASLEEP
                                                      || s->power.state == POWER_WAKING;
    switch (power_key(&s->key, gap, in.power_button)) {
    case KEY_SHORT:
        key_off = !s->key_dark && (s->power.state == POWER_AWAKE || s->power.state == POWER_DIMMED);
        key_on = s->power.state == POWER_FADING || s->power.state == POWER_ASLEEP;
        break;
    case KEY_STUCK:
        if (s->board.note) s->board.note("power button reads pressed for 15 s: not listening to it any more");
        break;
    case KEY_NOTHING:
        break;
    }
    if (key_off) {
        s->quiet_ms = POWER_KEY_QUIET_MS;
        s->finger_old = s->finger_down;     /* a thumb already on the glass does not wake it */
    }

    /* lying on its face, a knock on the table is not a reason to light up */
    const bool stirred = (in.moved || in.shaken) && !s->power.face_down && !s->quiet_ms;
    /* The timer rings only once, so its wake is kept until the screen is really lit. Switching the
       screen off with the button is the person answering it. */
    if (alarm) s->alarm_due = true;
    if (key_off) s->alarm_due = false;

    const bool activity = resting || (s->touched && !s->finger_old) || in.button || stirred || s->alarm_due || turned < 0
                          || key_on || (was == POWER_AWAKE && world_busy(s->world))
                          /* the cable wakes a Brick in a hand or one only just asleep, never one on its face */
                          || (plugged && !s->power.face_down && (in.in_hand || s->dark_ms < PLUG_WAKES_MS));
    s->touched = false;
    s->power.bright = s->world->app.ctl.bright;
    if (world_low_battery(s->world)) s->power.bright = s->power.bright * 7 / 10;
    if (in.button && was != POWER_AWAKE) s->button_swallowed = true;

    /* turning it over does not cancel the timer's wake */
    const bool turn_off = turned > 0 && !s->alarm_due;
    if (turn_off || key_off) power_sleep_now(&s->power);
    const panel_cmd_t cmd = power_step(&s->power, gap, activity && !turn_off && !key_off);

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
    if (cmd == PANEL_SLEEP) {
        visit_over(s, s->visit.view);
        lv_timer_set_period(s->timer, SCREEN_ASLEEP_FRAME_MS);
    }
    if (cmd == PANEL_SLEEP_OUT) lv_timer_set_period(s->timer, SCREEN_FRAME_MS);

    if (power_draws(&s->power)) {
        world_set_tilt(s->world, in.tilt_x, in.tilt_y);
        world_set_gravity(s->world, in.gravity_x, in.gravity_y, in.face_z, in.in_hand);
        if (in.shaken && was == POWER_AWAKE) world_shake(s->world);
        world_button(s->world, in.button && !s->button_swallowed, in.seconds);
        if (cmd == PANEL_ON && !refused) {
            /* the whole picture, in a new place, before any light */
            nudge(s);
            render_reset(s->render);
            world_step(s->world, (float)SCREEN_FRAME_MS / 1000.0f);
            draw(s);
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

    /* for the log: how smoothly the ring came in */
    if (power_draws(&s->power) && s->world->view == VIEW_APPS && s->world->now - s->world->ring_at < MENU_ENTRANCE_S) {
        s->menu_frames++;
    } else if (s->menu_frames) {
        char line[64];
        lv_snprintf(line, sizeof line, "menu opened in %u frames, worst %u ms", (unsigned)s->menu_frames,
                    (unsigned)s->menu_worst_ms);
        if (s->board.note) s->board.note(line);
        s->menu_frames = s->menu_worst_ms = 0;
    }

    s->frames++;
    if (gap > s->worst_ms && was != POWER_ASLEEP) s->worst_ms = gap;
}

void screen_start(screen_t *s, lv_obj_t *parent, world_t *w, render_t *r, const screen_board_t *board)
{
    *s = (screen_t){ .world = w, .render = r, .lit = -1 };
    if (board) s->board = *board;
    power_init(&s->power);

    /* LVGL's own picture, black, goes out first; after this it draws nothing more */
    lv_display_t *disp = lv_obj_get_display(parent);
    lv_refr_now(disp);
    lv_display_enable_invalidation(disp, false);

    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    s->touch = lv_obj_create(parent);
    lv_obj_remove_style_all(s->touch);
    lv_obj_set_size(s->touch, SCREEN_PX, SCREEN_PX);
    lv_obj_set_pos(s->touch, 0, 0);
    lv_obj_add_flag(s->touch, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s->touch, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_update_layout(s->touch);
    lv_obj_add_event_cb(s->touch, finger, LV_EVENT_PRESSED, s);
    lv_obj_add_event_cb(s->touch, finger, LV_EVENT_PRESSING, s);
    lv_obj_add_event_cb(s->touch, finger, LV_EVENT_RELEASED, s);
    lv_obj_add_event_cb(s->touch, finger, LV_EVENT_PRESS_LOST, s);

    s->whole = true;
    draw(s);        /* the first picture, all of it */
    s->visit = (visit_t){ .view = w->view };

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
