#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "power.h"
#include "sound.h"
#include "world_int.h"

#define TAU_F 6.2831853f
#define PET_LOW .05f
#define PET_AWAY_RATE (.95f / (4 * 3600.0f))    /* left alone, a full bar lasts four hours */

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static bool hit(float px, float py, float x, float y, float w, float h) { return fabsf(px - x) < w / 2 && fabsf(py - y) < h / 2; }

/* ---------------------------------------------------------------- balance */

static void balance_enter(balance_t *b)
{
    const float best = b->best;
    *b = (balance_t){ .x = 90, .y = -60, .best = best, .won_ago = 99 };
}

/* The ball runs on how far the device really is from level, not on how it has been held. */
static void balance_step(world_t *w, float dt)
{
    balance_t *b = &w->app.bal;
    b->vx += w->level_x * 1500 * dt;
    b->vy += w->level_y * 1500 * dt;
    const float f = expf(-1.1f * dt);
    b->vx *= f;
    b->vy *= f;
    b->x += b->vx * dt;
    b->y += b->vy * dt;
    const float d = hypotf(b->x, b->y), edge = 196;
    if (d > edge) {
        const float nx = b->x / d, ny = b->y / d, v = b->vx * nx + b->vy * ny;
        b->x = nx * edge;
        b->y = ny * edge;
        if (v > 0) {
            b->vx -= 1.6f * v * nx;
            b->vy -= 1.6f * v * ny;
            if (v > 90) sound_note(130 + v / 5, .06f, WAVE_TRIANGLE, .3f, 0, 0);
        }
    }
    b->won_ago += dt;
    if (d < 46) {
        b->hold += dt;
        if (b->hold > b->best) b->best = b->hold;
        if (b->hold > 3 && b->won_ago > 6) {
            b->won_ago = 0;
            world_burst(w, SCREEN_C, SCREEN_C, 34, 300, BIT_RAINBOW);
            sound_note(523, .2f, WAVE_TRIANGLE, .3f, 0, 0);
            sound_note(659, .2f, WAVE_TRIANGLE, .3f, .09f, 0);
            sound_note(784, .2f, WAVE_TRIANGLE, .3f, .18f, 0);
        }
    } else {
        b->hold = 0;
    }
    b->deg = hypotf(w->level_x, w->level_y) * 25;
    if (b->ntrail == BAL_TRAIL) memmove(b->trail, b->trail + 1, sizeof b->trail[0] * (BAL_TRAIL - 1));
    else b->ntrail++;
    b->trail[b->ntrail - 1].x = b->x;
    b->trail[b->ntrail - 1].y = b->y;
}

/* ---------------------------------------------------------------- calculator */

static const char KEYS[16] = "789/456*123-C0=+";

static int calc_key(float x, float y)
{
    for (int i = 0; i < 16; i++)
        if (hypotf(x - (SCREEN_C - 114 + (i % 4) * 76), y - (162 + (i / 4) * 68)) < 37) return i;
    return -1;
}

/* At most CALC_DIGITS characters, eight figures, and never a number cut off half way. */
static void calc_format(char *out, size_t room, double v)
{
    if (v == 0) {
        snprintf(out, room, "0");
        return;
    }
    char t[40];
    if (fabs(v) < 1e9 && fabs(v) >= 1e-6) {
        for (int p = 8; p >= 1; p--) {
            snprintf(t, sizeof t, "%.*g", p, v);
            /* %g turns to powers of ten for small numbers: keep it only if it fits */
            if (strlen(t) <= CALC_DIGITS && !strchr(t, 'e')) {
                snprintf(out, room, "%s", t);
                return;
            }
        }
    }
    for (int p = 6; p >= 0; p--) {
        snprintf(t, sizeof t, "%.*e", p, v);
        char *e = strchr(t, 'e');
        const int power = atoi(e + 1);
        /* trailing zeros of the figures go */
        char *end = e;
        if (memchr(t, '.', (size_t)(e - t))) {
            while (end[-1] == '0') end--;
            if (end[-1] == '.') end--;
        }
        char shortened[40];
        snprintf(shortened, sizeof shortened, "%.*se%d", (int)(end - t), t, power);
        if (strlen(shortened) <= CALC_DIGITS) {
            snprintf(out, room, "%s", shortened);
            return;
        }
    }
    snprintf(out, room, "No");
}

static void calc_clear(calc_t *c)
{
    c->a = 0;
    c->op = CALC_NONE;
    c->fresh = c->error = false;
    strcpy(c->s, "0");
}

static void calc_press(calc_t *c, char k)
{
    if (k == 'C') {
        calc_clear(c);
        return;
    }
    if (k >= '0' && k <= '9') {
        const size_t n = strlen(c->s);
        if (c->error || c->fresh || !strcmp(c->s, "0")) snprintf(c->s, sizeof c->s, "%c", k);
        else if (n < CALC_DIGITS) c->s[n] = k, c->s[n + 1] = 0;
        c->fresh = c->error = false;
        return;
    }
    if (c->error) return;               /* "No" stays until C or a new number */
    const double b = atof(c->s);
    if (c->op != CALC_NONE && !c->fresh) {
        const double r = c->op == CALC_DIV ? c->a / b : c->op == CALC_MUL ? c->a * b
                       : c->op == CALC_SUB ? c->a - b : c->a + b;
        if (!isfinite(r)) {
            calc_clear(c);
            strcpy(c->s, "No");
            c->fresh = c->error = true;
            return;
        }
        calc_format(c->s, sizeof c->s, r);
    }
    c->a = atof(c->s);
    c->op = k == '/' ? CALC_DIV : k == '*' ? CALC_MUL : k == '-' ? CALC_SUB : k == '+' ? CALC_ADD : CALC_NONE;
    c->fresh = true;
}

/* ---------------------------------------------------------------- focus */

static void focus_set_from(focus_t *f, float x, float y)
{
    float a = atan2f(y - SCREEN_C, x - SCREEN_C) + TAU_F / 4;
    a = fmodf(a + TAU_F, TAU_F);
    float minutes = floorf(a / TAU_F * 60 + .5f);
    if (minutes < 1) minutes = 1;
    f->left = f->total = minutes * 60;
    f->run = false;
}

static void focus_toggle(world_t *w)
{
    focus_t *f = &w->app.focus;
    if (f->run) {
        f->left = (float)fmax(0, f->end_at - w->clock);
        f->run = false;
    } else {
        if (f->left <= 0) f->left = f->total;       /* again */
        f->end_at = w->clock + f->left;
        f->run = true;
    }
    sound_note(f->run ? 620 : 420, .12f, WAVE_TRIANGLE, .3f, 0, 0);
}

/* ---------------------------------------------------------------- draw */

static const uint8_t PEN_YELLOW = 4, PEN_GREEN = 5, PEN_PINK = 8, PEN_SOFT = 9;

static void ink_touched(ink_t *ink, int x0, int y0, int x1, int y1)
{
    if (ink->x0 > ink->x1) {
        ink->x0 = (int16_t)x0, ink->y0 = (int16_t)y0, ink->x1 = (int16_t)x1, ink->y1 = (int16_t)y1;
    } else {
        if (x0 < ink->x0) ink->x0 = (int16_t)x0;
        if (y0 < ink->y0) ink->y0 = (int16_t)y0;
        if (x1 > ink->x1) ink->x1 = (int16_t)x1;
        if (y1 > ink->y1) ink->y1 = (int16_t)y1;
    }
    ink->edits++;
}

/* A round-ended line 13 wide, so a fast finger leaves no gaps. */
static void ink_line(ink_t *ink, float ax, float ay, float bx, float by, uint8_t pen)
{
    if (!ink->px) return;
    const float r = 6.5f;
    const int x0 = (int)clampf(floorf(fminf(ax, bx) - r), 0, INK_PX - 1), x1 = (int)clampf(ceilf(fmaxf(ax, bx) + r), 0, INK_PX - 1);
    const int y0 = (int)clampf(floorf(fminf(ay, by) - r), 0, INK_PX - 1), y1 = (int)clampf(ceilf(fmaxf(ay, by) + r), 0, INK_PX - 1);
    const float dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy, inv = len2 > 0 ? 1 / len2 : 0;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            const float px = x + .5f - ax, py = y + .5f - ay, t = clampf((px * dx + py * dy) * inv, 0, 1);
            const float ex = px - t * dx, ey = py - t * dy;
            if (ex * ex + ey * ey <= r * r) ink->px[y * INK_PX + x] = pen;
        }
    ink_touched(ink, x0, y0, x1, y1);
}

static void ink_clear(ink_t *ink)
{
    if (!ink->px) return;
    memset(ink->px, 0, INK_PX * INK_PX);
    ink_touched(ink, 0, 0, INK_PX - 1, INK_PX - 1);
}

/* the mock's creature, shown before anything has been drawn */
static void ink_sample(world_t *w)
{
    ink_t *ink = &w->app.ink;
    if (!ink->px) return;
    float px = 0, py = 0;
    for (int i = 0; i <= 40; i++) {
        const float a = TAU_F * i / 40, r = 72 + (i % 8 < 4 ? 10 : -6) * sinf(a * 4);
        const float qx = SCREEN_C + cosf(a) * r, qy = 218 + sinf(a) * r * .82f;
        if (i) ink_line(ink, px, py, qx, qy, PEN_GREEN);
        px = qx, py = qy;
    }
    for (int y = 160; y <= 276; y++)
        for (int x = 163; x <= 303; x++) {
            const float nx = (x + .5f - SCREEN_C) / 70, ny = (y + .5f - 218) / 58;
            if (nx * nx + ny * ny <= 1 && !ink->px[y * INK_PX + x]) ink->px[y * INK_PX + x] = PEN_SOFT;
        }
    ink_line(ink, 200, 150, 180, 108, PEN_YELLOW);
    ink_line(ink, 266, 150, 290, 108, PEN_YELLOW);
    ink_line(ink, 205, 282, 196, 312, PEN_PINK);
    ink_line(ink, 262, 282, 270, 312, PEN_PINK);
    w->app.draw.any = true;
}

static void draw_wake(world_t *w)
{
    draw_t *d = &w->app.draw;
    const ink_t *ink = &w->app.ink;
    if (!ink->px) return;
    int a = INK_PX, b = INK_PX, c = 0, e = 0;
    for (int y = 0; y < INK_PX; y += 2)
        for (int x = 0; x < INK_PX; x += 2)
            if (ink->px[y * INK_PX + x]) {
                if (x < a) a = x;
                if (y < b) b = y;
                if (x > c) c = x;
                if (y > e) e = y;
            }
    if (c <= a) {
        d->empty_msg = 1.8f;
        return;
    }
    d->bx = a - 2 < 0 ? 0 : a - 2;
    d->by = b - 2 < 0 ? 0 : b - 2;
    d->bw = c - a + 4 > INK_PX - d->bx ? INK_PX - d->bx : c - a + 4;
    d->bh = e - b + 4 > INK_PX - d->by ? INK_PX - d->by : e - b + 4;
    d->live = true;
    d->woke = w->now;
    w->wipe_at = w->now;
    w->wipe_x = SCREEN_C;
    w->wipe_y = 404;
    world_burst(w, SCREEN_C, SCREEN_C, 30, 300, BIT_RAINBOW);
    static const float tune[4] = { 392, 523, 659, 784 };
    for (int i = 0; i < 4; i++) sound_note(tune[i], .18f, WAVE_TRIANGLE, .3f, i * .08f, 0);
}

static void draw_down(world_t *w, float x, float y)
{
    draw_t *d = &w->app.draw;
    d->pen = false;
    if (d->live || y > 374 || hit(x, y, SCREEN_C - 140, 352, 90, 50)) return;
    if (hypotf(x - SCREEN_C, y - SCREEN_C) > 170 && y < SCREEN_C) {
        float closest = 99;
        for (int i = 0; i < 8; i++) {
            const float a = TAU_F / 2 + .42f + i * (TAU_F / 2 - .84f) / 7;
            const float m = hypotf(x - SCREEN_C - cosf(a) * 204, y - SCREEN_C - sinf(a) * 204);
            if (m < closest) closest = m, d->color = i + 1;
        }
        sound_note(700, .04f, WAVE_TRIANGLE, .3f, 0, 0);
        return;
    }
    d->pen = true;
    d->lx = x;
    d->ly = y;
    ink_line(&w->app.ink, x, y, x, y, (uint8_t)d->color);
    d->any = true;
}

static void draw_up(world_t *w, bool tap)
{
    draw_t *d = &w->app.draw;
    const float x = w->p.x, y = w->p.y;
    if (!tap || d->pen) return;
    if (d->live) {
        if (y > 380) {
            d->live = false;
            w->wipe_at = w->now;
            w->wipe_x = x;
            w->wipe_y = y;
        } else {
            world_burst(w, x, y, 8, 200, BIT_RAINBOW);
        }
    } else if (y > 374) {
        draw_wake(w);
    } else if (hit(x, y, SCREEN_C - 140, 352, 90, 50)) {
        ink_clear(&w->app.ink);
        d->any = false;
    }
}

/* ---------------------------------------------------------------- pet */

static void pet_up(world_t *w, float x, float y)
{
    pet_t *p = &w->app.pet;
    for (int i = 0; i < 3; i++)
        if (hit(x, y, SCREEN_C - 106 + i * 106.0f, i == 1 ? 404.0f : 380.0f, 104, 56)) {
            p->need[i] = fminf(1, p->need[i] + .3f);
            p->food = true;
            p->fy = 60;
            p->fv = 0;
            p->food_kind = i;
            p->say = i + 1;
            sound_note(500, .06f, WAVE_TRIANGLE, .3f, 0, 0);
            return;
        }
    p->qv += 5;
    p->say = 4;
    sound_note(520, .08f, WAVE_TRIANGLE, .3f, 0, 700);
}

static void pet_step(world_t *w, float dt)
{
    pet_t *p = &w->app.pet;
    for (int i = 0; i < 3; i++) p->need[i] = fmaxf(PET_LOW, p->need[i] - dt * .004f);
    p->qv += (-p->q * 300 - p->qv * 9) * dt;
    p->q = clampf(p->q + p->qv * dt, -.3f, .3f);
    if (!p->food) return;
    p->fy += p->fv * dt;
    p->fv += 900 * dt;
    const float h = 11 * 13 * (1 - p->q), hop = fmaxf(0, sinf((float)fmod(w->now, 3600) * 2.4f)) * 8;
    const float top = 316 - h - hop;
    if (p->fy > top + 40) {
        p->food = false;
        p->qv += 7;
        world_burst(w, SCREEN_C, top + 50, 10, 160, BIT_RAINBOW);
        sound_note(660, .1f, WAVE_TRIANGLE, .3f, 0, 0);
        sound_note(880, .12f, WAVE_TRIANGLE, .3f, .09f, 0);
    }
}

/* ---------------------------------------------------------------- bubble wrap */

static void bubbles_fill(bubbles_t *bb)
{
    bb->n = 0;
    for (int r = -3; r <= 3; r++)
        for (int c = -3; c <= 3; c++) {
            const int x = SCREEN_C + c * 64 + (r % 2 ? 32 : 0), y = SCREEN_C + r * 56;
            if (hypotf((float)(x - SCREEN_C), (float)(y - SCREEN_C)) < 188 && bb->n < BUBBLE_MAX) {
                bb->b[bb->n].x = (int16_t)x;
                bb->b[bb->n].y = (int16_t)y;
                bb->b[bb->n].gone = false;
                bb->b[bb->n].popped = 0;
                bb->n++;
            }
        }
}

static void bubbles_pop(world_t *w, float x, float y)
{
    bubbles_t *bb = &w->app.bubbles;
    for (int i = 0; i < bb->n; i++)
        if (!bb->b[i].gone && hypotf(x - bb->b[i].x, y - bb->b[i].y) < 30) {
            bb->b[i].gone = true;
            bb->b[i].popped = 0;
            sound_note(180 + world_rnd(w) * 160, .05f, WAVE_SQUARE, .14f, 0, 80);
            world_burst(w, bb->b[i].x, bb->b[i].y, 4, 130, BIT_WATER);
        }
}

static void bubbles_step(world_t *w, float dt)
{
    bubbles_t *bb = &w->app.bubbles;
    bool all = true;
    float newest = 1e9f;
    for (int i = 0; i < bb->n; i++) {
        if (!bb->b[i].gone) {
            all = false;
            continue;
        }
        if (bb->b[i].popped < 100) bb->b[i].popped += dt;
        newest = fminf(newest, bb->b[i].popped);
    }
    if (all && bb->n && newest > .7f) {
        bubbles_fill(bb);
        world_burst(w, SCREEN_C, SCREEN_C, 30, 300, BIT_RAINBOW);
    }
}

/* ---------------------------------------------------------------- controls and music */

static void controls_move(world_t *w, float y)
{
    controls_t *c = &w->app.ctl;
    const float v = clampf((358 - y) / 250, 0, 1);
    if (c->zone == 1) c->bright = (int)(fmaxf(.25f, v) * 100 + .5f);
    if (c->zone == 2) {
        c->volume = (int)(v * 100 + .5f);
        sound_set_volume(c->volume / 100.0f);
    }
}

static void controls_up(world_t *w, bool tap)
{
    controls_t *c = &w->app.ctl;
    if (c->zone) {
        c->zone = 0;
        return;
    }
    if (!tap) {
        if (w->p.y < w->p.sy - 50) world_go(w, VIEW_HOME, SCREEN_C, 440);
        return;
    }
    if (fabsf(w->p.y - 244) < 36 && fabsf(w->p.x - SCREEN_C) < 100) {
        c->quiet = !c->quiet;
        sound_set_quiet(c->quiet);
        sound_note(600, .08f, WAVE_TRIANGLE, .3f, 0, 0);
    }
}

int songs_count(void) { return MUSIC_TRACKS; }

song_t song_at(int i)
{
    static const song_t tune[MUSIC_TRACKS] = {
        { "Low tide", "Calm, for focus", 0x80CDFF },
        { "Brick by brick", "Upbeat", 0xFFDA6B },
        { "Desert drive", "Late night", 0xFC86AE },
    };
    return tune[i >= 0 && i < MUSIC_TRACKS ? i : 0];
}

static void music_up(world_t *w, bool tap)
{
    const float x = w->p.x - SCREEN_C;
    if (!tap || w->p.y < 310) return;
    if (fabsf(x) < 50) {
        if (music_playing()) music_pause();
        else music_play(music_track());
        return;
    }
    const int next = (music_track() + (x > 0 ? 1 : songs_count() - 1)) % songs_count();
    if (music_playing()) music_play(next);
    else music_select(next);
}

/* ---------------------------------------------------------------- the whole lot */

void apps_init(world_t *w)
{
    apps_t *a = &w->app;
    calc_clear(&a->calc);
    a->calc.hot = -1;
    a->focus.left = a->focus.total = 1500;
    a->draw.color = 3;
    a->pet.need[0] = .55f;
    a->pet.need[1] = .8f;
    a->pet.need[2] = .4f;
    a->ctl.bright = 95;
    a->ctl.volume = 60;
    a->ctl.battery = -1;
    a->ink.x0 = 1;              /* nothing changed */
    a->ink.x1 = 0;
    bubbles_fill(&a->bubbles);
}

void apps_enter(world_t *w, view_t view)
{
    apps_t *a = &w->app;
    switch (view) {
    case VIEW_BALANCE: balance_enter(&a->bal); break;
    case VIEW_CALC: a->calc.hot = -1; break;
    case VIEW_FOCUS: a->focus.rim = false; break;
    case VIEW_DRAW:
        a->draw.live = a->draw.pen = false;
        a->draw.empty_msg = 0;
        if (!a->draw.any && !a->draw.offered) ink_sample(w);
        a->draw.offered = true;
        break;
    case VIEW_PET: a->pet.say = 0; a->pet.food = false; a->pet.q = a->pet.qv = 0; break;
    case VIEW_BUBBLES: bubbles_fill(&a->bubbles); break;
    case VIEW_CONTROLS: a->ctl.zone = 0; break;
    default: break;
    }
}

void apps_leave(world_t *w, view_t view)
{
    if (view == VIEW_DRAW) w->app.draw.pen = false;
    if (view == VIEW_CONTROLS) w->app.ctl.zone = 0;
    if (view == VIEW_CALC) w->app.calc.hot = -1;
}

void apps_step(world_t *w, float dt)
{
    switch (w->view) {
    case VIEW_BALANCE: balance_step(w, dt); break;
    case VIEW_PET: pet_step(w, dt); break;
    case VIEW_BUBBLES: bubbles_step(w, dt); break;
    case VIEW_DRAW: w->app.draw.empty_msg = fmaxf(0, w->app.draw.empty_msg - dt); break;
    default: break;
    }
}

void apps_down(world_t *w, float x, float y)
{
    apps_t *a = &w->app;
    switch (w->view) {
    case VIEW_CALC:
        a->calc.hot = calc_key(x, y);
        if (a->calc.hot >= 0) sound_note(420.0f + a->calc.hot * 22, .05f, WAVE_TRIANGLE, .3f, 0, 0);
        break;
    case VIEW_FOCUS:
        a->focus.rim = hypotf(x - SCREEN_C, y - SCREEN_C) > 160;
        if (a->focus.rim) focus_set_from(&a->focus, x, y);
        break;
    case VIEW_DRAW: draw_down(w, x, y); break;
    case VIEW_BUBBLES: bubbles_pop(w, x, y); break;
    case VIEW_CONTROLS:
        a->ctl.zone = x < 120 ? 1 : x > 346 ? 2 : 0;
        if (a->ctl.zone) controls_move(w, y);
        break;
    default: break;
    }
}

void apps_move(world_t *w, float x, float y)
{
    apps_t *a = &w->app;
    switch (w->view) {
    case VIEW_FOCUS:
        if (a->focus.rim) focus_set_from(&a->focus, x, y);
        break;
    case VIEW_DRAW:
        if (a->draw.pen) {
            ink_line(&a->ink, a->draw.lx, a->draw.ly, x, y, (uint8_t)a->draw.color);
            a->draw.lx = x;
            a->draw.ly = y;
        }
        break;
    case VIEW_BUBBLES: bubbles_pop(w, x, y); break;
    case VIEW_CONTROLS:
        if (a->ctl.zone) controls_move(w, y);
        break;
    default: break;
    }
}

void apps_up(world_t *w, bool tap)
{
    apps_t *a = &w->app;
    switch (w->view) {
    case VIEW_CALC: {
        const int k = calc_key(w->p.x, w->p.y);
        a->calc.hot = -1;
        if (k >= 0) calc_press(&a->calc, KEYS[k]);
        break;
    }
    case VIEW_FOCUS:
        if (tap && !a->focus.rim) focus_toggle(w);
        a->focus.rim = false;
        break;
    case VIEW_DRAW: draw_up(w, tap); break;
    case VIEW_PET:
        if (tap) pet_up(w, w->p.x, w->p.y);
        break;
    case VIEW_MUSIC: music_up(w, tap); break;
    case VIEW_CONTROLS: controls_up(w, tap); break;
    default: break;
    }
}

bool world_background(world_t *w, double clock, float dt)
{
    apps_t *a = &w->app;
    w->clock = clock;
    if (w->view != VIEW_PET)
        for (int i = 0; i < 3; i++) a->pet.need[i] = fmaxf(PET_LOW, a->pet.need[i] - dt * PET_AWAY_RATE);

    focus_t *f = &a->focus;
    if (!f->run) return false;
    f->left = (float)fmax(0, f->end_at - clock);
    if (f->left > 0) return false;
    f->run = false;
    world_burst(w, SCREEN_C, SCREEN_C, 40, 320, BIT_RAINBOW);   /* seen on whatever screen is up */
    if (w->dozing) w->resume = VIEW_FOCUS;                      /* and waking shows the timer */
    for (int i = 0; i < 3; i++) {
        sound_note(660, .2f, WAVE_TRIANGLE, .35f, i * .8f, 0);
        sound_note(880, .3f, WAVE_TRIANGLE, .35f, i * .8f + .3f, 0);
    }
    return true;
}

bool world_busy(const world_t *w)
{
    /* a ball being kept level in the hand moves a little even when the device barely does */
    return w->view == VIEW_BALANCE && hypotf(w->app.bal.vx, w->app.bal.vy) > 15;
}

void world_set_ink(world_t *w, uint8_t *ink)
{
    w->app.ink.px = ink;
    if (!ink) return;
    for (int i = 0; i < INK_PX * INK_PX; i++)
        if (ink[i]) {
            w->app.draw.any = true;
            break;
        }
}

void world_set_ink_copy(world_t *w, uint8_t *left)
{
    w->app.ink.left_px = left;
}

bool world_load_ink(world_t *w, const uint8_t *data, size_t len)
{
    if (!w->app.ink.px || !ink_unpack(data, len, w->app.ink.px)) return false;
    world_set_ink(w, w->app.ink.px);
    w->app.draw.offered = true;     /* a kept page is shown as it was left, empty or not */
    return true;
}

void world_keep(const world_t *w, kept_t *k)
{
    const apps_t *a = &w->app;
    memset(k, 0, sizeof *k);
    k->balance_best_ms = (uint32_t)(a->bal.best * 1000);
    for (int i = 0; i < 3; i++) k->pet[i] = (uint8_t)(a->pet.need[i] * 100 + .5f);
    k->bright = (uint8_t)a->ctl.bright;
    k->volume = (uint8_t)a->ctl.volume;
    k->quiet = a->ctl.quiet;
    k->track = (uint8_t)music_track();
    k->up_votes = (int8_t)a->ctl.up_votes;
}

void world_restore(world_t *w, const kept_t *k)
{
    apps_t *a = &w->app;
    a->bal.best = k->balance_best_ms / 1000.0f;
    if (k->pet[0] && k->pet[1] && k->pet[2])
        for (int i = 0; i < 3; i++) a->pet.need[i] = clampf(k->pet[i] / 100.0f, PET_LOW, 1);
    if (k->bright >= 25 && k->bright <= 100) {      /* zero: nothing was ever saved */
        a->ctl.bright = k->bright;
        a->ctl.volume = k->volume <= 100 ? k->volume : 60;
        a->ctl.quiet = k->quiet;
    }
    a->ctl.up_votes = k->up_votes > FACE_VOTES_MAX ? FACE_VOTES_MAX : k->up_votes < -FACE_VOTES_MAX ? -FACE_VOTES_MAX : k->up_votes;
    sound_set_volume(a->ctl.volume / 100.0f);
    sound_set_quiet(a->ctl.quiet);
    if (k->track < songs_count()) music_select(k->track);
}

/* ---------------------------------------------------------------- keeping the drawing */

size_t ink_pack(const uint8_t *ink, uint8_t *out, size_t room)
{
    size_t n = 0;
    for (int i = 0; i < INK_PX * INK_PX;) {
        int run = 1;
        while (run < 65535 && i + run < INK_PX * INK_PX && ink[i + run] == ink[i]) run++;
        if (n + 3 > room) return 0;
        out[n++] = (uint8_t)run;
        out[n++] = (uint8_t)(run >> 8);
        out[n++] = ink[i];
        i += run;
    }
    return n;
}

bool ink_take(ink_keep_t *k, const ink_t *ink, size_t room)
{
    const uint8_t *page = ink->left_px;     /* only the page as it was left, never the one being drawn on */
    if (!page || ink->left_at <= k->taken) return true;
    k->taken = ink->left_at;
    const size_t n = ink_pack(page, k->spare, room);    /* a cleared page packs small and is kept too */
    if (!n) return false;                               /* one still waiting to be written stays */
    uint8_t *const was = k->held;
    k->held = k->spare;
    k->spare = was;
    k->len = n;
    k->retry_at = 0;                            /* a new page does not wait out an old failure */
    return true;
}

bool ink_write_due(const ink_keep_t *k, int64_t now_us)
{
    return k->len > 0 && now_us >= k->retry_at;
}

void ink_wrote(ink_keep_t *k, bool ok, int64_t now_us)
{
    if (ok) k->len = 0;
    else k->retry_at = now_us + INK_RETRY_US;
}

bool ink_unpack(const uint8_t *data, size_t len, uint8_t *ink)
{
    int at = 0;
    size_t n;
    for (n = 0; n + 3 <= len; n += 3) {
        const int run = data[n] | data[n + 1] << 8;
        if (!run || run > INK_PX * INK_PX - at || data[n + 2] > INK_COLORS) break;
        memset(ink + at, data[n + 2], (size_t)run);
        at += run;
    }
    if (at == INK_PX * INK_PX && n == len) return true;    /* every record used, none left over */
    memset(ink, 0, INK_PX * INK_PX);
    return false;
}
