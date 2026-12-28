#include "touch_latch.h"

void touch_latch_put(touch_latch_t *l, bool down, int x, int y)
{
    l->fails = 0;
    if (!down) {
        if (!l->now.down) return;
        x = l->now.x;
        y = l->now.y;
    }
    const bool move = down && l->now.down;
    if (move && x == l->now.x && y == l->now.y) return;
    l->now = (touch_state_t){ (int16_t)x, (int16_t)y, down };

    int at = (l->first + l->count - 1 + TOUCH_LATCH_ROOM) % TOUCH_LATCH_ROOM;     /* the newest waiting */
    const bool replaces = l->count > 0 && move && l->wait[at].move;
    /* Full, which takes four taps between two looks: the newest gives way, so that the last thing
       handed over is still the truth. */
    if (!replaces && l->count < TOUCH_LATCH_ROOM) {
        at = (l->first + l->count) % TOUCH_LATCH_ROOM;
        l->count++;
    }
    l->wait[at].state = l->now;
    l->wait[at].move = move;
}

void touch_latch_fail(touch_latch_t *l)
{
    if (l->fails < TOUCH_FAILS_UP) l->fails++;
    if (l->fails == TOUCH_FAILS_UP && l->now.down) {
        touch_latch_put(l, false, 0, 0);
        l->fails = TOUCH_FAILS_UP;
    }
}

bool touch_latch_retry(const touch_latch_t *l) { return l->fails > 0 && l->fails < TOUCH_FAILS_UP; }

bool touch_latch_waiting(const touch_latch_t *l) { return l->count > 0; }

touch_state_t touch_latch_take(touch_latch_t *l)
{
    if (l->count > 0) {
        l->given = l->wait[l->first].state;
        l->first = (l->first + 1) % TOUCH_LATCH_ROOM;
        l->count--;
    }
    return l->given;
}
