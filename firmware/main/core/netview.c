/* What the Wi-Fi pill and the setup screens do. Plain C; drawing is in draw_net.c. */
#include <math.h>

#include "sound.h"
#include "world.h"
#include "world_int.h"

#define PILL_Y CONTROLS_WIFI_Y
#define FORGET_HOLD_S 2.0f
#define NO_ANSWER_S 10.0f

static bool on_pill(float x, float y) { return fabsf(y - PILL_Y) < 30 && fabsf(x - SCREEN_C) < 100; }

void world_set_net(world_t *w, const netview_t *v) { w->net.v = *v; }

unsigned world_take_net_request(world_t *w)
{
    const unsigned asked = w->net.request;
    w->net.request = 0;
    return asked;
}

static void open_page(world_t *w, int page)
{
    w->net.page = (uint8_t)page;
    w->net.started = false;
    w->net.waited = 0;
    w->net.worked_at = -1;
    if (page == NETPAGE_SETUP) w->net.request |= NETREQ_SETUP;
    world_go(w, VIEW_SETUP, SCREEN_C, PILL_Y);
}

const char *netview_pill(const netview_t *v, bool *lit)
{
    *lit = false;
    if (!v->saved || v->link == LINK_OFF) return "Wi-Fi off";
    if (v->link == LINK_CONNECTING) return "Connecting";
    if (v->link == LINK_NO_INTERNET) return "No internet";
    *lit = true;
    return "Wi-Fi on";
}

bool netview_controls_up(world_t *w, bool tap)
{
    w->net.held = 0;
    if (!tap || !on_pill(w->p.x, w->p.y)) return false;
    sound_note(600, .08f, WAVE_TRIANGLE, .3f, 0, 0);
    open_page(w, NETPAGE_SETUP);
    return true;
}

void netview_up(world_t *w, bool tap)
{
    if (w->net.page == NETPAGE_FORGET) {
        if (!tap || fabsf(w->p.y - 374) >= 40 || fabsf(w->p.x - SCREEN_C) >= 160) return;
        if (w->p.x >= SCREEN_C) {
            w->net.request |= NETREQ_FORGET;
            sound_note(380, .16f, WAVE_TRIANGLE, .3f, 0, 0);
        }
        world_go(w, VIEW_CONTROLS, SCREEN_C, 374);
        return;
    }
    if (!tap && w->p.y < w->p.sy - 50) world_go(w, VIEW_HOME, SCREEN_C, 440);
}

void netview_leave(world_t *w)
{
    if (w->net.page != NETPAGE_SETUP) return;
    w->net.request = (uint8_t)((w->net.request & ~NETREQ_SETUP) | NETREQ_CLOSE);
}

void netview_step(world_t *w, float dt)
{
    netui_t *n = &w->net;
    if (w->view == VIEW_CONTROLS) {
        const brick_pointer_t *p = &w->p;
        if (p->on && n->v.saved && p->moved < 16 && on_pill(p->sx, p->sy)) {
            n->held += dt;
            if (n->held >= FORGET_HOLD_S) {
                n->held = 0;
                sound_note(300, .12f, WAVE_TRIANGLE, .3f, 0, 0);
                open_page(w, NETPAGE_FORGET);
            }
        } else {
            n->held = 0;
        }
        return;
    }
    n->held = 0;
    if (w->view != VIEW_SETUP || n->page != NETPAGE_SETUP) return;
    if (n->v.stage != SETUP_OFF) {
        n->started = true;
        if (n->v.stage == SETUP_DONE && n->worked_at < 0) {
            n->worked_at = w->now;
            world_burst(w, SCREEN_C, 180, 34, 300, BIT_RAINBOW);
            static const float tune[4] = { 523, 659, 784, 1046 };
            for (int i = 0; i < 4; i++) sound_note(tune[i], .16f, WAVE_TRIANGLE, .3f, i * .09f, 0);
        }
    } else if (n->started || (n->waited += dt) > NO_ANSWER_S) {
        world_go(w, VIEW_HOME, SCREEN_C, SCREEN_C);      /* closed by itself: done, or left alone */
    }
}

bool netview_busy(const world_t *w) { return w->view == VIEW_SETUP && w->net.page == NETPAGE_SETUP; }
