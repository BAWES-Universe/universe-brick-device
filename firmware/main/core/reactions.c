/* The reaction mock's functions `reactions`, `poke`, `dizzyStars` and the rim hits, in plain C. */
#include "world.h"

#include <math.h>
#include <string.h>

#include "sound.h"
#include "stickers.h"
#include "world_int.h"

#define TAU_F 6.2831853f
#define TOP_Y 140           /* from where the Brick stands to the top of its head */

static void add(world_t *w, int kind, int ink, float x, float y, float z, sticker_fx_t f)
{
    fun_t *n = &w->fun;
    if (n->nfx >= FX_MAX) return;
    f.kind = (uint8_t)kind;
    f.ink = (uint8_t)ink;
    f.x = x;
    f.y = y;
    f.z = z;
    if (f.life <= 0) f.life = .9f;
    n->fx[n->nfx++] = f;
}

/* a ring running outwards, after `wait` seconds */
static void ripple(world_t *w, float x, float y, uint32_t color, float reach, float width, float life, float wait)
{
    fun_t *n = &w->fun;
    if (n->nripple >= RIPPLE_MAX) return;
    n->ripple[n->nripple++] = (ripple_t){ x, y, reach, width, life, -wait, color };
}

static float clamp01f(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

void fun_clear(world_t *w)
{
    fun_t *n = &w->fun;
    n->nfx = n->nripple = 0;
    n->fit = n->roll = n->love = 0;
    n->big = n->wow = n->flipping = false;
    n->pokes = n->hits = n->ntrail = 0;
    n->phew_at = n->flip_at = n->wink_at = n->poke_at = -100;
    n->next_ha = n->next_drop = n->next_love = n->next_spark = n->next_z = 0;
}

static void tickle(world_t *w, float dt, look_t *o)
{
    fun_t *n = &w->fun;
    const brick_body_t *b = &w->b;
    const float now = (float)fmod(w->now, 3600.0 * 24);
    n->fit += dt;
    n->love = 0;
    const bool wild = n->fit > .85f;
    n->big = n->big || wild;
    o->face = wild || (int)floorf(now * 7) % 2 ? FACE_LAUGH : FACE_JOY;
    o->blink = false;
    o->blush = 1;
    n->roll += ((wild ? 1 : .25f) - n->roll) * fminf(1, dt * 6);
    if (w->now > n->next_ha) {
        n->next_ha = w->now + (wild ? .26 : .26);
        n->turn = (uint8_t)((n->turn + 1) % 6);
        static const float out[3] = { 66, 128, 96 }, up[3] = { 158, 112, 136 };
        const float s = n->turn % 2 ? -1 : 1, z = (wild ? 4.6f : 3.4f) + world_rnd(w) * 1.2f;
        const int where = n->turn >> 1;
        const float rot = s * (.1f + world_rnd(w) * .3f);
        add(w, world_rnd(w) < .25f ? STICK_HEE : STICK_HA, world_rnd(w) < .45f ? INK_GOLD : INK_WHITE, b->x + s * out[where],
            b->y - up[where] - world_rnd(w) * 10, z,
            (sticker_fx_t){ .vx = s * (20 + world_rnd(w) * 20), .vy = -84 - world_rnd(w) * 30, .rot = rot, .life = .72f });
        sound_note(620 + world_rnd(w) * 380, .07f, WAVE_TRIANGLE, .28f, 0, 1000);
    }
    if (wild && w->now > n->next_drop) {
        n->next_drop = w->now + .34;
        const float s = world_rnd(w) < .5f ? -1 : 1;
        add(w, STICK_DROP, INK_BLUE, b->x + s * 64, b->y - 74, 3.4f + world_rnd(w) * 1.4f,
            (sticker_fx_t){ .vx = s * (200 + world_rnd(w) * 150), .vy = -270 - world_rnd(w) * 120, .g = 950, .aim = 1, .life = .8f });
    }
}

/* out of breath after a fit: PHEW and a sweat drop */
static void tickle_over(world_t *w, look_t *o)
{
    fun_t *n = &w->fun;
    const brick_body_t *b = &w->b;
    if (n->fit > 0 && b->tk < .15f) {
        if (n->big) {
            n->phew_at = w->now;
            add(w, STICK_PHEW, INK_WHITE, b->x, b->y - 178, 3.6f, (sticker_fx_t){ .vy = -24, .life = 1.3f, .t = -.25f });
            add(w, STICK_DROP, INK_BLUE, b->x + 78, b->y - 112, 4.4f, (sticker_fx_t){ .vy = 42, .life = 1.2f, .t = -.15f });
            sound_note(420, .5f, WAVE_SINE, .2f, .2f, 190);
        }
        n->fit = 0;
        n->big = false;
    }
    const float ph = (float)(w->now - n->phew_at);
    if (ph < 1.6f) {
        o->blush = 1 - ph / 1.6f;
        o->squash = .075f * sinf(ph * 15) * (1 - ph / 1.6f);
        o->face = ph < .9f ? FACE_BLINK : FACE_JOY;
        o->blink = false;
    }
}

static void stroke(world_t *w, float dt, look_t *o)
{
    fun_t *n = &w->fun;
    const brick_body_t *b = &w->b;
    const float now = (float)fmod(w->now, 3600.0 * 24);
    n->love += dt;
    const bool deep = n->love > 1.5f;
    o->face = deep ? FACE_LOVE : FACE_JOY;
    o->blink = false;
    o->blush = fminf(1, n->love * 2);
    o->squash = .07f + .03f * sinf(now * 5);
    o->lean = .09f * sinf(now * 4.2f);
    if (w->now > n->next_love) {
        n->next_love = w->now + (deep ? .3 : .42);
        const int ink = world_rnd(w) < .25f ? INK_LILAC : INK_PINK;
        const float x = b->x + world_rnd(w) * 150 - 75, z = (deep ? 4.4f : 3.2f) + world_rnd(w) * 1.8f;
        add(w, STICK_HEART, ink, x, b->y - 124, z,
            (sticker_fx_t){ .vy = -70 - world_rnd(w) * 36, .sway = 14, .rot = world_rnd(w) * .5f - .25f, .life = 1.35f });
        sound_note(300 + world_rnd(w) * 60, .16f, WAVE_SINE, .18f, 0, 360);
    }
    if (w->p.on && w->now > n->next_spark) {
        n->next_spark = w->now + .11;
        add(w, STICK_SPARK, world_rnd(w) < .5f ? INK_GOLD : INK_WHITE, w->p.x + world_rnd(w) * 30 - 15,
            w->p.y + world_rnd(w) * 30 - 15, 2.4f + world_rnd(w) * 1.4f, (sticker_fx_t){ .vy = 30, .life = .45f });
    }
    if (deep && !n->wow) {
        n->wow = true;
        /* grows, holds still, shrinks: its size and place do not change in between */
        add(w, STICK_BIGHEART, INK_PINK, b->x, b->y - 128, 10.2f, (sticker_fx_t){ .life = 1.2f, .back = 1 });
        /* the rings wait for the heart to stand still, and run one after the other: together
           they would repaint most of the screen in one frame */
        ripple(w, b->x, b->y - 70, 0xff4f8b, 140, 18, .45f, .22f);
        ripple(w, b->x, b->y - 70, 0xffc2d6, 110, 10, .55f, .5f);
        static const float chord[3] = { 523, 659, 784 };
        for (int i = 0; i < 3; i++) sound_note(chord[i], .2f, WAVE_TRIANGLE, .25f, i * .08f, 0);
    }
}

static void pokes_and_flip(world_t *w, look_t *o, bool tickled)
{
    fun_t *n = &w->fun;
    const brick_body_t *b = &w->b;
    const float poked = (float)(w->now - n->poke_at);
    if (poked < .32f && !tickled) {
        o->face = FACE_SQUEEZE;
        o->blink = false;
    } else if (n->pokes >= 3 && poked < 1.3f && w->now - n->flip_at > .8) {
        o->face = FACE_CROSS;
        o->blink = false;
    }
    const float flip = (float)((w->now - n->flip_at) / .72);
    if (flip < 0) {
        o->face = FACE_SQUEEZE;
        o->blink = false;
    } else if (flip < 1) {
        o->hop = 150 * 4 * flip * (1 - flip);
        o->turn = TAU_F * flip * flip * (3 - 2 * flip);
        o->face = FACE_OPEN;
    } else if (n->flipping) {
        n->flipping = false;
        w->b.qv += 9;
        ripple(w, b->x, b->y, 0xffe9cf, 110, 12, .35f, 0);
        for (int s = -1; s <= 1; s += 2)
            for (int i = 0; i < 3; i++)
                add(w, STICK_PUFF, INK_CREAM, b->x + s * (50 + i * 16), b->y - 4, 2.6f + world_rnd(w) * 1.4f,
                    (sticker_fx_t){ .vx = s * (90 + i * 55), .vy = -20 - i * 12, .life = .5f });
        n->wink_at = w->now;
        sound_note(150, .12f, WAVE_TRIANGLE, .4f, 0, 90);
    }
    if (w->now - n->wink_at < 1.1 && flip >= 1) {
        o->face = FACE_WINKY;
        o->blink = false;
    }
}

static void step_stickers(world_t *w, float dt)
{
    fun_t *n = &w->fun;
    for (int i = n->nfx; i--;) {
        sticker_fx_t *f = &n->fx[i];
        f->t += dt;
        if (f->t < 0) continue;
        if (f->t >= f->life) {
            memmove(f, f + 1, (size_t)(--n->nfx - i) * sizeof *f);      /* keeps who is over whom */
            continue;
        }
        f->vy += f->g * dt;
        f->x += f->vx * dt;
        f->y += f->vy * dt;
        f->rot += f->vr * dt;
    }
    for (int i = n->nripple; i--;) {
        n->ripple[i].t += dt;
        if (n->ripple[i].t >= n->ripple[i].life) n->ripple[i] = n->ripple[--n->nripple];
    }
}

void fun_react(world_t *w, float dt, look_t *o)
{
    fun_t *n = &w->fun;
    brick_body_t *b = &w->b;
    const float now = (float)fmod(w->now, 3600.0 * 24);
    step_stickers(w, dt);

    const bool tickled = b->tk > .5f, petted = !tickled && b->pet > .4f;
    if (tickled) tickle(w, dt, o);
    else {
        n->roll += (0 - n->roll) * fminf(1, dt * 7);
        tickle_over(w, o);
    }
    const float roll = n->roll < .004f ? 0 : n->roll;
    o->turn = roll * .85f * sinf(now * 8.5f);
    o->side = roll * 46 * sinf(now * 8.5f);
    o->hop = roll * 20 * fabsf(cosf(now * 8.5f));
    if (tickled) {
        o->lean = .12f * sinf(now * 38);
        o->squash = .07f * sinf(now * 30);
    }
    if (petted) stroke(w, dt, o);
    else if (!tickled) {
        n->love = fmaxf(0, n->love - dt * 1.5f);
        if (n->love <= 0) n->wow = false;
    }
    pokes_and_flip(w, o, tickled);
    if (w->dizzy > 0) {
        o->face = (int)floorf(now * 7) % 2 ? FACE_SPIN0 : FACE_SPIN1;
        o->blink = false;
        o->lean = .16f * sinf(now * 6);
        o->side = 14 * sinf(now * 6);
    }
    if (w->dozing) {
        if (w->now > n->next_z) {
            n->next_z = w->now + 1.15;
            add(w, STICK_Z, INK_LILAC, b->x + 62, b->y - 128, 2.8f,
                (sticker_fx_t){ .vx = 20, .vy = -46, .sway = 8, .life = 2.3f, .rot = .12f });
        }
    }
    /* where it has just been, for the copies behind a throw */
    if (n->ntrail == TRAIL) memmove(n->trail, n->trail + 1, sizeof n->trail - sizeof n->trail[0]);
    else n->ntrail++;
    n->trail[n->ntrail - 1][0] = b->x;
    n->trail[n->ntrail - 1][1] = b->y;
    o->blush = clamp01f(o->blush);
}

void fun_bounce(world_t *w, float nx, float ny, float speed)
{
    fun_t *n = &w->fun;
    if (w->b.held) return;
    if (n->hits < 250) n->hits++;
    const float x = SCREEN_C + nx * 204, y = SCREEN_C + ny * 204;
    add(w, STICK_BAM, INK_GOLD, x, y, speed > 500 ? 6.0f : 4.8f, (sticker_fx_t){ .life = .36f, .rot = world_rnd(w) * .6f - .3f });
    ripple(w, x, y, 0xffffff, 60, 10, .28f, 0);
    for (int i = 0; i < 3; i++) {
        const float a = atan2f(-ny, -nx) + (i - 1) * .7f;
        add(w, STICK_STAR, i % 2 ? INK_GOLD : INK_WHITE, x, y, 2.6f,
            (sticker_fx_t){ .vx = cosf(a) * 300, .vy = sinf(a) * 300, .g = 700, .vr = 6, .life = .6f });
    }
}

void fun_let_go(world_t *w) { w->fun.hits = 0; }

void fun_settled(world_t *w)
{
    if (w->fun.hits >= 2) w->dizzy = fmaxf(w->dizzy, 2.2f);
    w->fun.hits = 0;
}

void fun_poke(world_t *w, float x, float y)
{
    fun_t *n = &w->fun;
    brick_body_t *b = &w->b;
    n->pokes = (uint8_t)(w->now - n->poke_at < 1.1 ? n->pokes + 1 : 1);
    n->poke_at = w->now;
    b->vx += (b->x - x) * 3;
    b->qv += 10;
    add(w, STICK_BAM, INK_GOLD, x, y - 8, 4.3f, (sticker_fx_t){ .life = .34f, .rot = world_rnd(w) * .5f - .25f });
    ripple(w, x, y, 0xffffff, 64, 10, .26f, 0);
    sound_note(220, .16f, WAVE_TRIANGLE, .4f, 0, 520);
    if (n->pokes == 1)
        add(w, STICK_BOING, INK_WHITE, b->x, b->y - TOP_Y - 38, 3.2f, (sticker_fx_t){ .vy = -40, .life = .8f, .rot = -.08f });
    if (n->pokes >= 4) {
        n->pokes = 0;
        n->flip_at = w->now + .12;
        n->flipping = true;
        sound_note(300, .4f, WAVE_TRIANGLE, .3f, .12f, 900);
    }
}

void fun_shaken(world_t *w)
{
    w->b.qv += 6;
    static const float down[4] = { 500, 440, 380, 320 };
    for (int i = 0; i < 4; i++) sound_note(down[i], .1f, WAVE_TRIANGLE, .25f, i * .1f, 0);
}
