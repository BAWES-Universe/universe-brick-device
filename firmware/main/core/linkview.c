/* What the link pill, the link screens and the Brick on home do. Plain C; drawing is in draw_link.c. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "sound.h"
#include "world.h"
#include "world_int.h"

#define LOST_SAID_S 8.0f        /* "Not linked any more" stays this long */
#define SLIP_S .8               /* a button that has just appeared is not pressed by a finger on its way elsewhere */
#define BUSY_S 90.0             /* waiting on the gateway keeps the screen on this long at most */

enum { BUTTON_Y = 374 };

/* the Brick in front dresses the home Brick; with no link it is the one the device had */
static void dress(world_t *w)
{
    const linkview_t *v = &w->link.v;
    int color = w->own_color;
    if (v->linked && v->front < v->n && v->brick[v->front].color < BRICK_COLORS) color = v->brick[v->front].color;
    w->color = color;
}

static void page(world_t *w, int which)
{
    w->link.page = (uint8_t)which;
    w->link.since = w->now;
}

static void home(world_t *w)
{
    world_go(w, VIEW_HOME, SCREEN_C, SCREEN_C);
}

static void celebrate(world_t *w)
{
    home(w);
    w->hop_at = w->now + .2;
    world_burst(w, SCREEN_C, 190, 40, 320, BIT_RAINBOW);
    static const float tune[4] = { 523, 659, 784, 1046 };
    for (int i = 0; i < 4; i++) sound_note(tune[i], .16f, WAVE_TRIANGLE, .3f, i * .09f, 0);
}

void world_set_link(world_t *w, const linkview_t *v)
{
    linkui_t *l = &w->link;
    const uint8_t stage = l->v.stage, front = l->v.front;
    const uint16_t question = l->v.confirm_rev, list = l->v.bricks_rev;
    /* a swipe over a list that has changed since says nothing about the new one */
    if (v->bricks_rev != list && (l->request & LINKREQ_FRONT)) l->request &= 0xffu & ~(uint32_t)LINKREQ_FRONT;
    const bool swiped = l->request & LINKREQ_FRONT;
    l->v = *v;
    if (swiped && front < v->n) l->v.front = front;     /* the board has not heard yet */
    if (v->stage != stage || v->confirm_rev != question) l->since = w->now;
    dress(w);
    if (!l->known) {
        l->known = true;
    } else if (v->linked_rev != l->linked_rev && !w->dozing) {
        celebrate(w);
    } else if (v->lost_rev != l->lost_rev) {
        l->lost_at = w->now;
        if (w->view == VIEW_LINK) home(w);
        sound_note(330, .22f, WAVE_TRIANGLE, .2f, 0, 247);
    }
    l->linked_rev = v->linked_rev;
    l->lost_rev = v->lost_rev;
}

unsigned world_take_link_request(world_t *w, unsigned *front)
{
    const unsigned asked = w->link.request;
    w->link.request = 0;
    *front = w->link.v.front;
    return asked;
}

const char *linkview_pill(const world_t *w, bool *lit)
{
    const linkview_t *v = &w->link.v;
    *lit = v->linked;
    if (v->linked) return "Linked";
    return w->net.v.link == LINK_ON ? "Link to Universe" : NULL;
}

static void begin(world_t *w)
{
    w->link.request |= LINKREQ_BEGIN;
    w->link.under_way = false;
    page(w, LINKPAGE_LINK);
}

void linkview_pill_up(world_t *w)
{
    sound_note(600, .08f, WAVE_TRIANGLE, .3f, 0, 0);
    if (w->link.v.linked) page(w, LINKPAGE_ABOUT);
    else begin(w);
    world_go(w, VIEW_LINK, SCREEN_C, 356);
}

const char *linkview_label(const world_t *w, char *room, int size)
{
    const linkview_t *v = &w->link.v;
    if (w->link.lost_at > 0 && w->now - w->link.lost_at < LOST_SAID_S) return "Not linked any more";
    if (!v->linked) return NULL;
    if (v->update) return "Update needed";
    if (!v->n || v->front >= v->n) return "Pick a Brick on your phone";
    if (v->brick[v->front].name[0]) return v->brick[v->front].name;
    snprintf(room, (size_t)size, "Brick %d", v->front + 1);
    return room;
}

bool linkview_swipe(world_t *w, int way)
{
    linkview_t *v = &w->link.v;
    if (!v->linked || v->n < 2) return false;
    v->front = (uint8_t)((v->front + (way > 0 ? 1 : v->n - 1)) % v->n);
    w->link.request = (w->link.request & 0xffu) | LINKREQ_FRONT | LINKREQ_SEEN(v->bricks_rev);
    dress(w);
    /* it comes in from the side it was fetched from, and the spring brings it to its place */
    w->b.x = HOME_X + (way > 0 ? 130.0f : -130.0f);
    w->b.vx = 0;
    w->b.vy = -180;
    w->b.qv += 2;
    sound_note(way > 0 ? 660.0f : 550.0f, .05f, WAVE_TRIANGLE, .3f, 0, 0);
    return true;
}

static bool in_box(float x, float y, float cx, float cy, float half_w, float half_h)
{
    return fabsf(x - cx) <= half_w && fabsf(y - cy) <= half_h;
}

/* the whole tap, start and end, on the one button */
static bool on(const world_t *w, float cx, float cy, float half_w)
{
    return in_box(w->p.x, w->p.y, cx, cy, half_w, 36) && in_box(w->p.sx, w->p.sy, cx, cy, half_w, 36);
}

static void click(void)
{
    sound_note(600, .08f, WAVE_TRIANGLE, .3f, 0, 0);
}

void linkview_up(world_t *w, bool tap)
{
    linkui_t *l = &w->link;
    if (!tap) {
        if (w->p.y < w->p.sy - 50) home(w);
        return;
    }
    const bool settled = w->now - l->since > SLIP_S;
    switch (l->page) {
    case LINKPAGE_LINK:
        if (l->v.stage == LINKV_CONFIRM) {
            if (!settled || l->pressed_rev != l->v.confirm_rev) return;
            if (on(w, SCREEN_C + 78, BUTTON_Y, 72)) {
                l->request = (l->request & 0xffu) | LINKREQ_YES | LINKREQ_SEEN(l->v.confirm_rev);
                sound_note(880, .1f, WAVE_TRIANGLE, .3f, 0, 0);
            } else if (on(w, SCREEN_C - 78, BUTTON_Y, 72)) {
                l->request = (l->request & 0xffu) | LINKREQ_NO | LINKREQ_SEEN(l->v.confirm_rev);
                click();
                home(w);
            }
        } else if (l->v.stage == LINKV_FAILED && on(w, SCREEN_C, BUTTON_Y, 100)) {
            click();
            begin(w);
        }
        return;
    case LINKPAGE_ABOUT:
        if (on(w, SCREEN_C, BUTTON_Y, 140)) {
            click();
            page(w, LINKPAGE_SURE);
        }
        return;
    case LINKPAGE_SURE:
        if (!settled) return;
        if (on(w, SCREEN_C + 78, BUTTON_Y, 72)) {
            l->request |= LINKREQ_UNLINK;
            l->gone_rev = l->v.gone_rev;
            sound_note(380, .16f, WAVE_TRIANGLE, .3f, 0, 0);
            page(w, LINKPAGE_GONE);
        } else if (on(w, SCREEN_C - 78, BUTTON_Y, 72)) {
            click();
            page(w, LINKPAGE_ABOUT);
        }
        return;
    default:
        if (settled) home(w);
        return;
    }
}

/* Leaving before Link is pressed gives the link up. Once pressed, it goes on by itself. */
void linkview_leave(world_t *w)
{
    linkui_t *l = &w->link;
    if (l->page != LINKPAGE_LINK || l->resting || l->v.linked || l->v.stage == LINKV_SENDING
        || (l->request & LINKREQ_YES))
        return;
    l->request = (l->request & ~(uint32_t)LINKREQ_BEGIN) | LINKREQ_CANCEL;
}

void linkview_step(world_t *w)
{
    linkui_t *l = &w->link;
    if (w->view != VIEW_LINK || l->page != LINKPAGE_LINK) return;
    if (l->v.stage != LINKV_NONE) {
        l->under_way = true;
    } else if ((l->under_way && !(l->request & LINKREQ_BEGIN)) || w->now - l->since > 10) {
        home(w);        /* over without a word from here: linked, or given up */
    }
}

bool linkview_busy(const world_t *w)
{
    const linkui_t *l = &w->link;
    if (w->view != VIEW_LINK || l->page != LINKPAGE_LINK) return false;
    if (l->v.stage == LINKV_CODE || l->v.stage == LINKV_CONFIRM) return true;   /* ten minutes at most */
    return (l->v.stage == LINKV_STARTING || l->v.stage == LINKV_SENDING) && w->now - l->since < BUSY_S;
}
