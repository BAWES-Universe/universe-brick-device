#include "wake.h"

#include <math.h>
#include <string.h>

#define QUICK_S 0.02f
#define SLOW_S  0.06f
#define PAST_S  0.1f
#define GAP_S   0.6f    /* longer than any planned wait between two readings */

void wake_init(wake_t *w)
{
    memset(w, 0, sizeof *w);
    w->calm_s = JOLTS_LAST_S;
}

/* every way it was held is this one: no turn is left to count */
static void forget(wake_t *w, float x, float y, float z)
{
    for (int i = 0; i < WAKE_PAST; i++) {
        w->past[i][0] = (int8_t)lroundf(x * 127);
        w->past[i][1] = (int8_t)lroundf(y * 127);
        w->past[i][2] = (int8_t)lroundf(z * 127);
    }
}

/* held this way for this long: the history moves on by as much */
static void remember(wake_t *w, float x, float y, float z, float s)
{
    w->since_past += s;
    for (int i = 0; i < WAKE_PAST && w->since_past >= PAST_S; i++) {
        w->since_past -= PAST_S;
        w->past[w->at][0] = (int8_t)lroundf(x * 127);
        w->past[w->at][1] = (int8_t)lroundf(y * 127);
        w->past[w->at][2] = (int8_t)lroundf(z * 127);
        w->at = (w->at + 1) % WAKE_PAST;
    }
    if (w->since_past >= PAST_S) w->since_past = 0;     /* a gap longer than all that is remembered */
}

int wake_feed(wake_t *w, float ax, float ay, float az, float dt)
{
    if (!isfinite(ax) || !isfinite(ay) || !isfinite(az) || !(dt > 0)) return 0;
    const float gone = dt;      /* since the reading before */
    if (dt > .1f) dt = .1f;     /* the filters take no longer a step than this */
    if (!w->started) {
        w->started = true;
        w->fx = w->sx = ax;
        w->fy = w->sy = ay;
        w->fz = w->sz = az;
        const float n = sqrtf(ax * ax + ay * ay + az * az);
        if (n > 0) forget(w, ax / n, ay / n, az / n);
        return 0;
    }
    const float kf = dt / (QUICK_S + dt), ks = dt / (SLOW_S + dt);
    w->fx += (ax - w->fx) * kf;
    w->fy += (ay - w->fy) * kf;
    w->fz += (az - w->fz) * kf;
    w->sx += (ax - w->sx) * ks;
    w->sy += (ay - w->sy) * ks;
    w->sz += (az - w->sz) * ks;

    const bool jolt = fabsf(sqrtf(ax * ax + ay * ay + az * az) - 1) > LIFT_JOLT_G;
    w->calm_s = jolt ? 0 : fminf(w->calm_s + dt, 60);

    const float n = sqrtf(w->fx * w->fx + w->fy * w->fy + w->fz * w->fz);
    if (n < .1f) {                  /* falling: it is not held any way */
        w->held_s = 0;
        return 0;
    }
    const float x = w->fx / n, y = w->fy / n, z = w->fz / n;
    const float turning = sqrtf((w->fx - w->sx) * (w->fx - w->sx) + (w->fy - w->sy) * (w->fy - w->sy)
                                + (w->fz - w->sz) * (w->fz - w->sz)) / (SLOW_S - QUICK_S);
    if (gone > GAP_S) w->held_s = 0;    /* readings were missed: how long it has been still is not known */
    if (!jolt && turning < LIFT_TURNING_G_S && fabsf(z) >= LIFT_UP_Z) w->held_s += dt;
    else {
        w->held_s = 0;
        w->told = false;
    }

    /* time that readings were missed comes first, so that what was held before it is as old as it is */
    if (gone > dt) remember(w, x, y, z, gone - dt);
    int lift = 0;
    if (!w->told && w->held_s >= LIFT_HELD_S) {
        /* was it held some other way not long before it came to rest? */
        const int most = (int)((LIFT_WITHIN_S + LIFT_HELD_S) / PAST_S);
        for (int back = 1; back <= most && back <= WAKE_PAST && !lift; back++) {
            const int8_t *p = w->past[(w->at - back + WAKE_PAST) % WAKE_PAST];
            if ((float)p[0] * x + (float)p[1] * y + (float)p[2] * z <= LIFT_TURN_COS * 127) lift = z > 0 ? 1 : -1;
        }
        if (lift) {
            w->told = true;
            forget(w, x, y, z);
        }
    }
    remember(w, x, y, z, dt);
    return lift;
}
