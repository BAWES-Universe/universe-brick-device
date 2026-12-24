#include "power.h"

static uint32_t add_ms(uint32_t a, uint32_t b) { return b > UINT32_MAX - a ? UINT32_MAX : a + b; }

static void enter(power_t *p, power_state_t s)
{
    p->state = s;
    p->t_ms = 0;
}

static void wake_up(power_t *p)
{
    enter(p, POWER_AWAKE);
    p->idle_ms = 0;
    p->brightness = p->bright;
    p->wake_wanted = false;
}

static int dim_of(const power_t *p) { return p->bright < POWER_DIM ? p->bright : POWER_DIM; }

static void fade_out(power_t *p)
{
    p->fade_from = p->brightness;
    enter(p, POWER_FADING);
}

void power_sleep_now(power_t *p)
{
    if (p->state == POWER_AWAKE || p->state == POWER_DIMMED) fade_out(p);
    p->wake_wanted = false;
}

int power_face(power_t *p, uint32_t gap_ms, float z, int up_sign)
{
    const bool down = up_sign && z * (float)up_sign < -FACE_DOWN_G;
    if (down) {
        p->down_ms = add_ms(p->down_ms, gap_ms);
        if (!p->face_down && p->down_ms >= FACE_DOWN_AFTER_MS) {
            p->face_down = true;
            return 1;
        }
        return 0;
    }
    p->down_ms = 0;
    if (!p->face_down) return 0;
    p->face_down = false;
    return -1;
}

key_event_t power_key(power_key_t *k, uint32_t gap_ms, bool down)
{
    if (k->deaf) return KEY_NOTHING;
    if (down) {
        k->held_ms = k->down ? add_ms(k->held_ms, gap_ms) : 0;
        k->down = true;
        if (k->held_ms >= POWER_KEY_STUCK_MS) {
            k->deaf = true;
            return KEY_STUCK;
        }
        return KEY_NOTHING;
    }
    const bool short_press = k->down && k->seen_up && add_ms(k->held_ms, gap_ms) < POWER_KEY_SHORT_MS;
    k->down = false;
    k->seen_up = true;
    k->held_ms = 0;
    return short_press ? KEY_SHORT : KEY_NOTHING;
}

void power_init(power_t *p)
{
    *p = (power_t){ .bright = POWER_BRIGHT };
    wake_up(p);
}

panel_cmd_t power_step(power_t *p, uint32_t gap_ms, bool activity)
{
    p->t_ms = add_ms(p->t_ms, gap_ms);

    switch (p->state) {
    case POWER_AWAKE:
        p->brightness = p->bright;
        p->idle_ms = activity ? 0 : add_ms(p->idle_ms, gap_ms);
        if (p->idle_ms >= POWER_DIM_AFTER_MS) enter(p, POWER_DIMMED);
        break;

    case POWER_DIMMED:
        if (activity) {
            wake_up(p);
            break;
        }
        p->brightness = p->t_ms >= POWER_DIM_FADE_MS ? dim_of(p)
                      : p->bright - (int)((p->bright - dim_of(p)) * (int)p->t_ms / POWER_DIM_FADE_MS);
        if (p->t_ms >= POWER_SLEEP_AFTER_MS) fade_out(p);
        break;

    case POWER_FADING:
        if (activity) {
            wake_up(p);
            break;
        }
        if (p->t_ms >= POWER_OFF_FADE_MS) {
            p->brightness = 0;
            enter(p, POWER_ASLEEP);
            return PANEL_SLEEP;
        }
        p->brightness = p->fade_from - (int)(p->fade_from * (int)p->t_ms / POWER_OFF_FADE_MS);
        break;

    case POWER_ASLEEP:
        if (activity) p->wake_wanted = true;
        if (p->wake_wanted && p->t_ms >= POWER_PANEL_WAIT_MS) {
            enter(p, POWER_WAKING);
            return PANEL_SLEEP_OUT;
        }
        break;

    case POWER_WAKING:
        if (p->t_ms >= POWER_PANEL_WAIT_MS) {
            wake_up(p);
            return PANEL_ON;
        }
        break;
    }
    return PANEL_NONE;
}

void power_panel_failed(power_t *p, panel_cmd_t cmd)
{
    if (cmd == PANEL_SLEEP_OUT) {
        enter(p, POWER_ASLEEP);
        p->wake_wanted = true;
    } else if (cmd == PANEL_ON) {
        enter(p, POWER_WAKING);
    } else {
        return;     /* a failed sleep leaves the light off, and waking works from there anyway */
    }
    p->brightness = 0;
}

const char *power_name(const power_t *p)
{
    static const char *const names[] = { "awake", "dim", "going to sleep", "asleep", "waking" };
    return names[p->state];
}
