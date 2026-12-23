#include "motion.h"

#include <math.h>
#include <string.h>

static float clamp1(float v) { return v < -1 ? -1 : v > 1 ? 1 : v; }

void motion_init(motion_t *m) { memset(m, 0, sizeof *m); }

bool motion_feed(motion_t *m, float ax, float ay, float az, float dt)
{
    if (!isfinite(ax) || !isfinite(ay) || !isfinite(az)) return false;
    if (!(dt > 0)) return false;
    const float elapsed = dt;      /* the shake timers count real time, also over missed readings */
    if (dt > .1f) dt = .1f;        /* the filters take one gentle step */

    if (!m->started) {
        m->started = true;
        m->fx = m->rx = m->gx = ax;
        m->fy = m->ry = m->gy = ay;
        m->fz = m->rz = m->gz = az;
        return false;
    }

    const float kf = fminf(1, dt / .05f), kr = dt / TILT_REST_SECONDS, kg = fminf(1, dt / .25f);
    m->fx += (ax - m->fx) * kf;
    m->fy += (ay - m->fy) * kf;
    m->fz += (az - m->fz) * kf;
    m->rx += (m->fx - m->rx) * kr;
    m->ry += (m->fy - m->ry) * kr;
    m->rz += (m->fz - m->rz) * kr;

    const float dx = m->fx - m->rx, dy = m->fy - m->ry, dz = m->fz - m->rz;
    (void)dz;
    m->tilt_x = clamp1(TILT_SCREEN_X(dx, dy, dz) / TILT_FULL_G);
    m->tilt_y = clamp1(TILT_SCREEN_Y(dx, dy, dz) / TILT_FULL_G);

    /* A shake is three strong jolts, each roughly opposite to the one before, close together. */
    const float hx = ax - m->gx, hy = ay - m->gy, hz = az - m->gz;
    m->gx += hx * kg;
    m->gy += hy * kg;
    m->gz += hz * kg;
    m->since_jolt += elapsed;
    if (m->cooldown > 0) m->cooldown -= elapsed;
    if (m->since_jolt > .5f) m->jolts = 0;

    if (sqrtf(hx * hx + hy * hy + hz * hz) > SHAKE_G
        && (m->jolts == 0 || hx * m->px + hy * m->py + hz * m->pz < 0)) {
        m->jolts++;
        m->since_jolt = 0;
        m->px = hx;
        m->py = hy;
        m->pz = hz;
    }
    if (m->jolts >= 3 && m->cooldown <= 0) {
        m->jolts = 0;
        m->cooldown = 3;
        return true;
    }
    return false;
}
