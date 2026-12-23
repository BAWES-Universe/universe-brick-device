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
    p->brightness = POWER_BRIGHT;
    p->wake_wanted = false;
}

void power_init(power_t *p)
{
    *p = (power_t){ 0 };
    wake_up(p);
}

panel_cmd_t power_step(power_t *p, uint32_t gap_ms, bool activity)
{
    p->t_ms = add_ms(p->t_ms, gap_ms);

    switch (p->state) {
    case POWER_AWAKE:
        p->idle_ms = activity ? 0 : add_ms(p->idle_ms, gap_ms);
        if (p->idle_ms >= POWER_DIM_AFTER_MS) enter(p, POWER_DIMMED);
        break;

    case POWER_DIMMED:
        if (activity) {
            wake_up(p);
            break;
        }
        p->brightness = p->t_ms >= POWER_DIM_FADE_MS ? POWER_DIM
                      : POWER_BRIGHT - (int)((POWER_BRIGHT - POWER_DIM) * p->t_ms / POWER_DIM_FADE_MS);
        if (p->t_ms >= POWER_SLEEP_AFTER_MS) enter(p, POWER_FADING);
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
        p->brightness = POWER_DIM - (int)(POWER_DIM * p->t_ms / POWER_OFF_FADE_MS);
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

const char *power_name(const power_t *p)
{
    static const char *const names[] = { "awake", "dim", "going to sleep", "asleep", "waking" };
    return names[p->state];
}
