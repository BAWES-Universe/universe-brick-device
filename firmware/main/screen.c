#include <math.h>
#include <string.h>

#include "screen.h"
#include "wake.h"
#include "life.h"

#define MENU_ENTRANCE_S .6      /* the circle and the eight icons have all landed by then */
#define PLUG_WAKES_MS 60000     /* asleep for less than this, a cable wakes it */
#define TAP_MS        500       /* a tap that wakes: up again within this, */
#define TAP_PX        16        /* having moved less than this */
#define SWIPE_MS      1000      /* a swipe: down and up within this, */
#define SWIPE_PX      60        /* this far */
#define HAND_AFTER_MS 30000     /* this long after a finger or button, only a hand's movement keeps it on */
#define IDLE_LIFTS    2         /* lifted this often for nothing, lifting no longer lights it */

static void finger(lv_event_t *e)
{
    screen_t *s = lv_event_get_user_data(e);
    const lv_event_code_t code = lv_event_get_code(e);
    /* the tick starts over after 49.7 days; the world's clock does not */
    const double t = (double)(s->clock_ms + lv_tick_elaps(s->last_tick)) / 1000.0;
    s->lively = true;

    const bool dark = s->power.state == POWER_ASLEEP || s->power.state == POWER_WAKING;
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        const uint32_t down_for = lv_tick_get() - s->press_tick;
        const bool quick = code == LV_EVENT_RELEASED && !s->strayed && down_for < TAP_MS;
        if (quick && s->press_dark) s->tapped = true;
        /* lit by a lift, the first finger to count is a tap or a swipe: cloth rests and creeps */
        const bool swiped = code == LV_EVENT_RELEASED && down_for < SWIPE_MS
                            && LV_ABS(s->finger_x - s->press_x) + LV_ABS(s->finger_y - s->press_y) >= SWIPE_PX;
        if (!s->press_dark && !s->several && (quick || swiped)) s->used = true;
        s->press_dark = false;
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
        s->press_dark = dark;
        s->press_tick = lv_tick_get();
        s->press_x = p.x;
        s->press_y = p.y;
        s->strayed = false;
        if (!dark && !s->put_off && !s->unused_lift) {
            s->followed = true;
            s->touch_ms = 0;
        }
        /* a finger on a sleeping or dimmed Brick only wakes it */
        s->touch_swallowed = !power_is_awake(&s->power);
        if (!s->touch_swallowed) world_touch_down(s->world, (float)p.x, (float)p.y, t);
        return;
    }
    if (LV_ABS(p.x - s->press_x) + LV_ABS(p.y - s->press_y) >= TAP_PX) s->strayed = true;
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

/* "12.3", for a time in microseconds */
static void tenths(char *out, size_t room, uint32_t us)
{
    const uint32_t t = (us + 50) / 100;
    lv_snprintf(out, room, "%u.%u", (unsigned)(t / 10), (unsigned)(t % 10));
}

/* One line about the visit that just ended, and a clean slate for the next. */
static void visit_over(screen_t *s, view_t next)
{
    visit_t *v = &s->visit;
    if (v->frames >= 10 && v->moving_ms && s->board.note) {
        const uint32_t draw = (uint32_t)(v->draw_us / v->frames / 100);
        const uint32_t send = v->sends ? (uint32_t)(v->send_us / v->sends / 100) : 0;
        /* the worst frame's parts; what is left of its time was spent waiting for its turn, or on
           something that is none of the parts */
        const frame_cost_t *c = &v->worst;
        const uint32_t parts = c->list_us + c->paint_us + c->pack_us + c->wait_us;
        char list[12], painting[12], turn[12], waits[12], else_[12], line[400];
        tenths(list, sizeof list, c->list_us);
        tenths(painting, sizeof painting, c->paint_us);
        tenths(turn, sizeof turn, c->pack_us);
        tenths(waits, sizeof waits, c->wait_us);
        tenths(else_, sizeof else_, v->worst_ms * 1000 > parts ? v->worst_ms * 1000 - parts : 0);
        char sync[128] = "; no sync line";
        if (v->timed) {
            char period[12], mean[12], longest[12];
            tenths(period, sizeof period, v->period_us);
            tenths(mean, sizeof mean, (uint32_t)(v->sync_us / v->timed));
            tenths(longest, sizeof longest, v->sync_max_us);
            lv_snprintf(sync, sizeof sync, "; panel %s ms: %u of %u writes would have crossed its read, %u did, "
                        "waited %s ms, longest %s", period, (unsigned)v->would_cross, (unsigned)v->timed,
                        (unsigned)v->crossed, mean, longest);
        }
        lv_snprintf(line, sizeof line,
                    "left %s: %u fps while moving, worst frame %u ms (frame %u), draw %u.%u ms, send %u.%u ms, %u frames; "
                    "worst: list %s, paint %s, turn %s, waits %s, elsewhere %s; %u saves, longest %u ms; first frame %u ms%s",
                    world_view_name(v->view), (unsigned)((v->frames * 1000 + v->moving_ms / 2) / v->moving_ms),
                    (unsigned)v->worst_ms, (unsigned)v->worst_at, (unsigned)(draw / 10), (unsigned)(draw % 10), (unsigned)(send / 10),
                    (unsigned)(send % 10), (unsigned)v->frames, list, painting, turn, waits, else_,
                    (unsigned)v->saves, (unsigned)v->save_ms, (unsigned)v->first_ms, sync);
        s->board.note(line);
    }
    *v = (visit_t){ .view = next };
}

static int area_px(rect_t a) { return (a.x1 - a.x0 + 1) * (a.y1 - a.y0 + 1); }

/* a piece that has been painted and is ready to go */
typedef struct { uint16_t *strip; rect_t a; } ready_t;

static ready_t paint(screen_t *s, rect_t a)
{
    const int w = a.x1 - a.x0 + 1, h = a.y1 - a.y0 + 1;
    const int64_t t0 = micros(s);
    uint16_t *strip = s->board.strip();
    if (!strip) return (ready_t){ NULL, a };    /* the panel still has both */
    const int64_t t1 = micros(s);
    render_strip(s->render, a, strip);
    const int64_t t2 = micros(s);
    strip_pack(strip, a.x0, w, h);
    const int64_t t3 = micros(s);
    s->cost.wait_us += (uint32_t)(t1 - t0);
    s->cost.paint_us += (uint32_t)(t2 - t1);
    s->cost.pack_us += (uint32_t)(t3 - t2);
    s->cost.pieces++;
    s->cost.pixels += (uint32_t)(w * h);
    return (ready_t){ strip, a };
}

static void hand_over(screen_t *s, ready_t r)
{
    const int nx = PLACE[s->nudge][0], ny = PLACE[s->nudge][1];
    const int64_t t0 = micros(s);
    /* a piece with no strip or that did not go out: all of it again, later */
    if (!r.strip || !s->board.send(r.a.x0 + nx, r.a.y0 + ny, r.a.x1 + 1 + nx, r.a.y1 + 1 + ny, r.strip)) s->whole = true;
    s->cost.wait_us += (uint32_t)(micros(s) - t0);
}

/*
 * The pieces collected so far go out, from the top of the glass down. Where the panel's sync line
 * can be believed, the first two are painted and then the write starts when the panel's read cannot
 * cross it, so that no row is shown half old.
 */
static void send_pieces(screen_t *s)
{
    const int n = s->pieces, ny = PLACE[s->nudge][1];
    s->pieces = 0;
    for (int i = 1; i < n; i++) {       /* by first row; a few dozen at most, mostly in order already */
        const rect_t a = s->piece[i];
        int j = i;
        for (; j > 0 && s->piece[j - 1].y0 > a.y0; j--) s->piece[j] = s->piece[j - 1];
        s->piece[j] = a;
    }
    int sent = 0;
    te_t te;
    if (n && s->board.te && s->board.wait_until && s->board.te(&te) && te_ready(&te, micros(s))) {
        for (int i = 0; i < n; i++) {
            const rect_t a = s->piece[i];
            s->timing[i] = (te_piece_t){ (int16_t)(a.y0 + ny), (int16_t)(a.y1 - a.y0 + 1), (int16_t)(a.x1 - a.x0 + 1) };
        }
        ready_t first[2];
        const int ahead = n < 2 ? n : 2;
        for (int i = 0; i < ahead; i++) first[i] = paint(s, s->piece[i]);
        const int64_t now = micros(s);
        /* never so long that the frame is late */
        int64_t spare = SCREEN_SYNC_FRAME_US - (now - s->began) - te_write_us(s->timing, n, s->paint_ns);
        spare = spare < 0 ? 0 : spare > SCREEN_SYNC_WAIT_US ? SCREEN_SYNC_WAIT_US : spare;
        bool clean;
        const int64_t start = te_start(&te, now, s->timing, n, s->paint_ns, (int32_t)spare, &clean);
        s->visit.timed++;
        s->visit.period_us = te.period_us;
        if (!te_clean(&te, now, s->timing, n, s->paint_ns)) s->visit.would_cross++;
        if (!clean) s->visit.crossed++;
        if (start > now) {
            s->board.wait_until(start);
            const uint32_t waited = (uint32_t)(micros(s) - now);
            s->visit.sync_us += waited;
            if (waited > s->visit.sync_max_us) s->visit.sync_max_us = waited;
            s->cost.wait_us += waited;
        }
        for (int i = 0; i < ahead; i++) hand_over(s, first[i]);
        sent = ahead;
    }
    for (int i = sent; i < n; i++) hand_over(s, paint(s, s->piece[i]));
}

/* One area of the picture, cut into strips that wait their turn to go out. */
static void send_area(screen_t *s, rect_t a)
{
    const int nx = PLACE[s->nudge][0], ny = PLACE[s->nudge][1];
    /* what has been moved off the edge is not there to send */
    if (a.x1 > SCREEN_PX - 1 - nx) a.x1 = (int16_t)(SCREEN_PX - 1 - nx);
    if (a.y1 > SCREEN_PX - 1 - ny) a.y1 = (int16_t)(SCREEN_PX - 1 - ny);
    if (a.x0 > a.x1) return;
    for (int y = a.y0; y <= a.y1; y += STRIP_LINES) {
        const int h = a.y1 - y + 1 < STRIP_LINES ? a.y1 - y + 1 : STRIP_LINES;
        if (s->pieces == SCREEN_PIECES) send_pieces(s);
        s->piece[s->pieces++] = (rect_t){ a.x0, (int16_t)y, a.x1, (int16_t)(y + h - 1) };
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
    const int64_t began = s->began = micros(s);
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
        send_pieces(s);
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
        send_pieces(s);
    }
    if (s->cost.pixels > 4000) {    /* enough of them to tell what one costs */
        const uint32_t ns = (uint32_t)((uint64_t)(s->cost.paint_us + s->cost.pack_us) * 1000 / s->cost.pixels);
        s->paint_ns = (3 * s->paint_ns + (ns < 20 ? 20 : ns > 300 ? 300 : ns)) / 4;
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
    s->last_tick += gap;
    s->clock_ms += gap;
    /* the time since the last frame holds what that frame took to draw and send */
    if (s->menu_frames && gap > s->menu_worst_ms) s->menu_worst_ms = gap;
    if (s->visit.drew) {
        s->visit.moving_ms += gap;
        if (s->visit.frames == 1) s->visit.first_ms = gap;
        if (gap > s->visit.worst_ms) {
            s->visit.worst_ms = gap;
            s->visit.worst = s->cost;       /* still that of the frame this time went on */
            s->visit.worst_at = s->visit.frames;
        }
        s->visit.drew = false;
    }

    if (s->board.saves) {
        uint32_t saves = 0, longest = 0;
        s->board.saves(&saves, &longest);
        if (power_draws(&s->power)) {       /* in the dark there is nothing to hold up */
            s->visit.saves += saves;
            if (longest > s->visit.save_ms) s->visit.save_ms = longest;
        }
    }

    /* asleep and left alone, frames are far apart: the finger is read as part of one */
    const uint32_t wait = s->power.state == POWER_ASLEEP && s->board.dark ? s->board.dark() : 0;

    screen_in_t in = { .seconds = (double)s->clock_ms / 1000.0 };
    if (s->board.input) s->board.input(&in);
    world_set_talk(s->world, &in.talk);
    if (in.button && !s->button_was) s->button_at = in.seconds;
    s->button_was = in.button;
    if (!in.button) s->button_dead = false;
    if (s->button_dead) in.button = false;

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
    bool alarm = world_background(s->world, in.seconds, (float)gap / 1000.0f);
    alarm |= world_talk_wants_wake(s->world);       /* the answer to what was said lights it, like a timer */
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
    /* what the press was for is settled as the button goes down: something else may wake it first */
    if (in.power_button && !s->key.down)
        s->key_dark = s->power.state == POWER_FADING || s->power.state == POWER_ASLEEP || s->power.state == POWER_WAKING;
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
        world_talk_off(s->world);           /* off means off: the turn too */
        if (in.button) {                    /* and a side button held through it does not light it again */
            world_button_forget(s->world);
            s->button_dead = true;
            in.button = false;
        }
        s->finger_old = s->finger_down;     /* a thumb already on the glass does not wake it */
        s->put_off = true;
    }

    /* The timer rings only once, so its wake is kept until the screen is really lit. Switching the
       screen off with the button is the person answering it. */
    if (alarm) s->alarm_due = true;
    if (key_off) s->alarm_due = false;

    /*
     * What lights it, or keeps it lit. In the dark only something meant: a button, the timer, the
     * cable, a tap or lifting it to look. Put off with the power button, not the last two.
     */
    const bool dark = was == POWER_ASLEEP || was == POWER_WAKING;
    const bool buttons = in.button || key_off || key_on;
    s->touch_ms = buttons ? 0 : gap > UINT32_MAX - s->touch_ms ? UINT32_MAX : s->touch_ms + gap;
    if (in.button && was == POWER_AWAKE) s->followed = true;
    if (s->used && s->unused_lift && !s->put_off) {
        s->followed = true;
        s->touch_ms = 0;
    }
    const bool used = s->used && !dark && !s->put_off;
    s->used = false;
    if (s->followed) s->unused_lift = false;
    s->several = s->several || in.several;
    const bool tap = s->tapped && !s->several && !s->put_off;
    s->tapped = false;
    if (!s->finger_down) s->several = false;
    /* lifted so that the glass is up, which needs to know which way up is */
    const bool lift = in.lift && in.lift == up_sign && !s->power.face_down && !s->put_off
                      && !(dark && s->idle_lifts >= IDLE_LIFTS);
    /* Lit or dim, being moved keeps it so; long after it was last used, only as a hand moves it: the
       glass up and no steps in it. Lying on its face, a knock on the table does not count. */
    const bool glass_up = up_sign ? in.face_z * (float)up_sign >= LIFT_UP_Z : fabsf(in.face_z) >= LIFT_UP_Z;
    const bool as_a_hand = s->touch_ms < HAND_AFTER_MS || (glass_up && (!in.jolted || in.shaken));
    const bool stirred = !dark && (in.moved || in.shaken) && as_a_hand && !s->power.face_down && !s->put_off;
    const bool touching = !dark && !s->put_off && (used || (!s->unused_lift && (resting || (s->touched && !s->finger_old))));
    /* the cable wakes a Brick put off, in a hand or only just asleep, never one on its face */
    const bool cabled = plugged && !s->power.face_down && (s->put_off || in.in_hand || s->dark_ms < PLUG_WAKES_MS);

    const bool activity = touching || tap || in.button || stirred || lift || s->alarm_due || key_on
                          || (was == POWER_AWAKE && world_busy(s->world)) || cabled;
    /* whoever lights it, or a dimmed one, wakes the Brick too: their tap is not passed on to do it */
    if (was != POWER_AWAKE && (touching || tap || in.button || lift || key_on)) s->by_person = true;
    if (dark && !s->woke_by) {
        s->woke_by = key_on ? "power button" : in.button ? "button" : s->alarm_due ? "timer" : cabled ? "cable"
                     : tap ? "tap" : lift ? "lift" : NULL;
        s->followed = false;
        s->unused_lift = lift && !tap && !in.button && !key_on && !s->alarm_due && !cabled;
    }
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
    if (was != POWER_AWAKE && s->power.state == POWER_AWAKE) {
        world_wake(s->world);
        if (s->by_person) life_wake(s->world);
    }
    if (s->power.state == POWER_AWAKE || cmd == PANEL_SLEEP) s->by_person = false;
    if (s->power.state == POWER_AWAKE) s->alarm_due = s->put_off = false;
    if (cmd == PANEL_SLEEP) {
        if (s->woke_by) {
            const bool lifted = !strcmp(s->woke_by, "lift");
            if (s->followed || !strcmp(s->woke_by, "tap") || !strcmp(s->woke_by, "button")
                || !strcmp(s->woke_by, "power button"))
                s->idle_lifts = 0;
            else if (lifted && s->idle_lifts < IDLE_LIFTS) s->idle_lifts++;
            if (s->board.note) {
                char line[64];
                lv_snprintf(line, sizeof line, "woke by %s: %s", s->woke_by, s->followed ? "then used" : "not touched");
                s->board.note(line);
            }
            s->woke_by = NULL;
        }
        s->unused_lift = false;
        visit_over(s, s->visit.view);
        lv_timer_set_period(s->timer, SCREEN_ASLEEP_FRAME_MS);
    }
    if (cmd == PANEL_SLEEP_OUT) lv_timer_set_period(s->timer, SCREEN_FRAME_MS);

    if (power_draws(&s->power)) {
        world_set_tilt(s->world, in.tilt_x, in.tilt_y);
        world_set_gravity(s->world, in.gravity_x, in.gravity_y, in.face_z, in.in_hand);
        if (in.shaken && was == POWER_AWAKE) world_shake(s->world);
        /* a press that woke it opens nothing when short, and counts from when it went down when held */
        if (s->button_swallowed && in.button && !s->put_off) world_button_woke(s->world, s->button_at);
        world_button(s->world, in.button && !s->put_off, in.seconds);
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

    talkask_t ask;
    world_take_talk(s->world, &ask);
    if (s->board.talk) s->board.talk(&ask);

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

    if (s->finger_down || world_moving_fast(s->world)) s->lively = true;
    s->frames++;
    if (gap > s->worst_ms && was != POWER_ASLEEP) s->worst_ms = gap;

    if (s->power.state == POWER_ASLEEP) {
        /* a finger that may be tapping, a button being timed, a wake on its way: these are followed
           closely; with nothing going on the next frame waits as long as the board says */
        const bool busy = (s->finger_down && s->finger_still_ms < FINGER_STILL_MS) || in.button
                          || (in.power_button && !s->key.deaf) || s->power.wake_wanted;
        lv_timer_set_period(s->timer, wait && !busy ? wait : SCREEN_ASLEEP_FRAME_MS);
    }
}

void screen_start(screen_t *s, lv_obj_t *parent, world_t *w, render_t *r, const screen_board_t *board)
{
    *s = (screen_t){ .world = w, .render = r, .lit = -1, .paint_ns = 80 };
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

    s->clock_ms = s->last_tick = lv_tick_get();
    s->timer = lv_timer_create(frame, SCREEN_FRAME_MS, s);
}

bool screen_take_lively(screen_t *s)
{
    const bool lively = s->lively;
    s->lively = false;
    return lively;
}

void screen_take_stats(screen_t *s, uint32_t *frames, uint32_t *updates, uint32_t *worst_ms)
{
    *frames = s->frames;
    *updates = s->updates;
    *worst_ms = s->worst_ms;
    s->frames = s->updates = s->worst_ms = 0;
}
