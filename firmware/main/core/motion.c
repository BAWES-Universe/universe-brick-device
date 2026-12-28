#include "motion.h"

#include <math.h>
#include <string.h>

static float clamp1(float v) { return v < -1 ? -1 : v > 1 ? 1 : v; }

void motion_init(motion_t *m) { memset(m, 0, sizeof *m); }

void motion_woken(motion_t *m)
{
    m->lift_s = LIFT_MOST_S;
    m->still_s = 0;
}

/* how long the reading has stayed within reach of where it was; it starts again when it has not */
static float stayed(float *x, float *y, float *z, float was, const motion_t *m, float reach, float dt)
{
    const float dx = m->fx - *x, dy = m->fy - *y, dz = m->fz - *z;
    if (dx * dx + dy * dy + dz * dz <= reach * reach) return was + dt;
    *x = m->fx;
    *y = m->fy;
    *z = m->fz;
    return 0;
}

/* how quickly level follows the way it is held now, as a time in seconds; turning is in g a second */
static float level_time(motion_t *m, float turning, float dt)
{
    m->lying_s = stayed(&m->ox, &m->oy, &m->oz, m->lying_s, m, LIE_G, dt);
    m->holding_s = stayed(&m->ex, &m->ey, &m->ez, m->holding_s, m, HOLD_G, dt);
    m->since_lying = !m->in_hand || m->lying_s >= LIE_S ? 0 : m->since_lying + dt;
    if (m->lift_s <= 0 && m->since_lying < LIFT_SOON_S && turning > LIFT_G_S) {
        motion_woken(m);
        m->in_hand = true;                  /* once for each lift */
        m->hand_t = HAND_KEEP_S;
        m->lying_s = 0;
        m->since_lying = LIFT_SOON_S;
    }
    if (m->lift_s > 0) {
        m->lift_s -= dt;
        m->still_s = turning < LIFT_STILL_G_S ? m->still_s + dt : 0;
        if (m->still_s >= LIFT_STILL_S) m->lift_s = 0;
        return LIE_LEVEL_S;
    }
    const bool flat = m->fz > 0 && hypotf(m->fx, m->fy) < LIE_FLAT_G;
    if (m->since_lying <= 0 || (flat && m->lying_s >= LIE_FLAT_S)) return LIE_LEVEL_S;
    return m->holding_s >= HOLD_S ? HOLD_LEVEL_S : TILT_REST_SECONDS;
}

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
        m->qx = m->mx = m->lx = ax;
        m->qy = m->my = m->ly = ay;
        m->qz = m->mz = m->lz = az;
        m->sx = ax;
        m->sy = ay;
        m->sz = az;
        m->hx = ax;
        m->hy = ay;
        m->hz = az;
        m->ox = m->ex = ax;
        m->oy = m->ey = ay;
        m->oz = m->ez = az;
        m->since_lying = LIFT_SOON_S;
        return false;
    }

    const float kq = dt / (LEVEL_QUICK_S + dt);
    m->qx += (ax - m->qx) * kq;
    m->qy += (ay - m->qy) * kq;
    m->qz += (az - m->qz) * kq;
    const float km2 = dt / (LEVEL_LONG_S + dt);
    m->mx += (ax - m->mx) * km2;
    m->my += (ay - m->my) * km2;
    m->mz += (az - m->mz) * km2;
    const float speed = sqrtf((m->qx - m->mx) * (m->qx - m->mx) + (m->qy - m->my) * (m->qy - m->my)
                              + (m->qz - m->mz) * (m->qz - m->mz)) / (LEVEL_LONG_S - LEVEL_QUICK_S);

    const float kf = fminf(1, dt / .05f), kg = fminf(1, dt / .25f);
    m->fx += (ax - m->fx) * kf;
    m->fy += (ay - m->fy) * kf;
    m->fz += (az - m->fz) * kf;
    const float kr = fminf(1, dt / level_time(m, speed, dt));
    m->rx += (m->fx - m->rx) * kr;
    m->ry += (m->fy - m->ry) * kr;
    m->rz += (m->fz - m->rz) * kr;

    float dx = m->fx - m->rx, dy = m->fy - m->ry, dz = m->fz - m->rz;
    const float behind = sqrtf(dx * dx + dy * dy + dz * dz);
    if (behind > TILT_LEASH_G) {
        const float k = TILT_LEASH_G / behind;
        dx *= k, dy *= k, dz *= k;
        m->rx = m->fx - dx;
        m->ry = m->fy - dy;
        m->rz = m->fz - dz;
    }
    const float steep = fminf(1, fmaxf(0, (hypotf(m->fx, m->fy) - FLAT_NONE_G) / (FLAT_FULL_G - FLAT_NONE_G)));
    (void)dz;
    m->tilt_x = steep * clamp1(TILT_SCREEN_X(dx, dy, dz) / TILT_FULL_G);
    m->tilt_y = steep * clamp1(TILT_SCREEN_Y(dx, dy, dz) / TILT_FULL_G);

    const float cut = LEVEL_CUT_HZ + LEVEL_GAIN * fmaxf(0, speed - LEVEL_FREE_G_S);
    const float kl = dt / (1 / (6.2831853f * cut) + dt);
    m->lx += (ax - m->lx) * kl;
    m->ly += (ay - m->ly) * kl;
    m->lz += (az - m->lz) * kl;
    m->gravity_x = TILT_SCREEN_X(m->lx, m->ly, m->lz);
    m->gravity_y = TILT_SCREEN_Y(m->lx, m->ly, m->lz);
    m->face_z = m->fz;

    const float kh = fminf(1, dt / .5f), kw = fminf(1, dt / 1.0f);
    m->hx += (m->fx - m->hx) * kh;
    m->hy += (m->fy - m->hy) * kh;
    m->hz += (m->fz - m->hz) * kh;
    const float wx = m->fx - m->hx, wy = m->fy - m->hy, wz = m->fz - m->hz;
    m->wander += (sqrtf(wx * wx + wy * wy + wz * wz) - m->wander) * kw;
    m->hand_t = m->wander > HAND_G ? HAND_KEEP_S : fmaxf(0, m->hand_t - dt);
    m->in_hand = m->hand_t > 0;

    /* Movement: the reading has to sit away from where it was, on one side, for a moment.
       Vibration goes both ways and averages out; a hand picking it up does not. */
    const float ks = fminf(1, dt / MOVE_SMOOTH_S), km = fminf(1, dt / MOVE_REST_S);
    m->dx += (ax - m->sx - m->dx) * ks;
    m->dy += (ay - m->sy - m->dy) * ks;
    m->dz += (az - m->sz - m->dz) * ks;
    m->sx += (ax - m->sx) * km;
    m->sy += (ay - m->sy) * km;
    m->sz += (az - m->sz) * km;
    m->moving = m->dx * m->dx + m->dy * m->dy + m->dz * m->dz > MOVE_G * MOVE_G;

    /* A shake is three strong jolts, each roughly opposite to the one before, close together. */
    const float hx = ax - m->gx, hy = ay - m->gy, hz = az - m->gz;
    m->gx += hx * kg;
    m->gy += hy * kg;
    m->gz += hz * kg;
    m->since_jolt += elapsed;
    m->shaken_for += elapsed;
    if (m->cooldown > 0) m->cooldown -= elapsed;
    if (m->since_jolt > .5f) m->jolts = 0;

    if (sqrtf(hx * hx + hy * hy + hz * hz) > SHAKE_G
        && (m->jolts == 0 || (m->since_jolt >= SHAKE_APART_S && hx * m->px + hy * m->py + hz * m->pz < 0))) {
        if (!m->jolts) m->shaken_for = 0;
        m->jolts++;
        m->since_jolt = 0;
        m->px = hx;
        m->py = hy;
        m->pz = hz;
    }
    if (m->jolts >= 3 && m->shaken_for >= SHAKE_LASTS_S && m->cooldown <= 0) {
        m->jolts = 0;
        m->cooldown = 3;
        return true;
    }
    return false;
}
