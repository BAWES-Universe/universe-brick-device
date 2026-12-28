/* What Wi-Fi setup and the clock look like. Plain C. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "net_ui.h"
#include "portal.h"
#include "qrcodegen.h"
#include "render_int.h"

/* brick_ui.h's fonts, by number: it is large, so only draw_apps.c holds it */
enum { APP_FONT_SMALL = 0, APP_FONT_MID = 1, APP_FONT_TITLE = 3 };

#define QR_PX 6             /* screen pixels per square of the code */
#define QR_QUIET 4          /* white squares round it, as the standard asks */
#define QR_TOP 103

_Static_assert(NET_QR_BYTES == qrcodegen_BUFFER_LEN_FOR_VERSION(NET_QR_VERSION), "room for the code");

/* words in one of this file's two sizes, centred on cx, the middle of the line at cy */
static void words_seen(render_t *r, int font, const char *s, float cx, float cy, uint32_t color, float alpha)
{
    const net_font_t *f = &NET_FONT[font];
    int width = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if (*p >= 32 && *p <= 127) width += f->glyph[*p - 32].adv;
    int left = (int)floorf(cx - width / 2.0f + .5f);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p < 32 || *p > 127) continue;
        const net_glyph_t *g = &f->glyph[*p - 32];
        if (g->w) {
            render_op_t op = render_op_new(OP_NETGLYPH, color, alpha);
            op.a = (int16_t)(left + g->ox);
            op.b = (int16_t)((int)floorf(cy + .5f) + g->oy);
            op.face = (uint8_t)font;
            op.color = (uint8_t)(*p - 32);
            render_add(r, op, op.a, op.b, (float)(op.a + g->w - 1), (float)(op.b + g->h - 1));
        }
        left += g->adv;
    }
}

static void words(render_t *r, int font, const char *s, float cx, float cy, uint32_t color)
{
    words_seen(r, font, s, cx, cy, color, 1);
}

/* white words with a soft shadow, so they read on a pale sky */
static void over_sky(render_t *r, int font, const char *s, float cx, float cy)
{
    words_seen(r, font, s, cx, cy + 2, 0x000000, .3f);
    words(r, font, s, cx, cy, 0xFFFFFF);
}

static void note(render_t *r, const char *s, float y) { words(r, NET_FONT_NOTE, s, SCREEN_C, y, 0xC9C8C4); }

static void title(render_t *r, const char *s, float y) { apps_words(r, APP_FONT_TITLE, s, SCREEN_C, y, 0xFFFFFF); }

static void brick(render_t *r, const world_t *w, float y, float px, brick_face_t face, int dx, int dy)
{
    render_add_brick(r, SCREEN_C, y, px, .012f * sinf((float)fmod(w->now * 1.7, 6.2831853)), 0, 0, face, w->color, dx, dy);
}

static bool code_of(const char *text, uint8_t qr[NET_QR_BYTES], uint8_t scratch[NET_QR_BYTES])
{
    return qrcodegen_encodeText(text, scratch, qr, qrcodegen_Ecc_MEDIUM, 1, 6, qrcodegen_Mask_AUTO, true);
}

bool net_code_make(const char *name, const char *pass, uint8_t qr[NET_QR_BYTES], uint8_t scratch[NET_QR_BYTES])
{
    char text[64];
    return name[0] && portal_wifi_text(name, pass, text, sizeof text) && code_of(text, qr, scratch);
}

/* Takes or makes the code if it is not the one already held; returns its side in squares, or 0. */
static int code_for(render_t *r, const netview_t *v)
{
    char text[64];
    if (!v->name[0] || !portal_wifi_text(v->name, v->pass, text, sizeof text)) return 0;
    if (strcmp(text, r->qr_for)) {
        r->qr_for[0] = 0;
        uint8_t scratch[NET_QR_BYTES];
        if (v->qr) memcpy(r->qr, v->qr, sizeof r->qr);       /* made by the board already */
        else if (!code_of(text, r->qr, scratch)) return 0;
        memcpy(r->qr_for, text, strlen(text) + 1);
    }
    return qrcodegen_getSize(r->qr);
}

static void code(render_t *r, const netview_t *v)
{
    const int side = code_for(r, v);
    if (!side) return;
    const int box = (side + 2 * QR_QUIET) * QR_PX;
    render_op_t op = render_op_new(OP_QR, 0xFFFFFF, 1);
    op.a = (int16_t)(SCREEN_C - box / 2);
    op.b = QR_TOP;
    op.c = (int16_t)box;
    op.face = QR_PX;
    /* so that a new password repaints it */
    unsigned mark = 0;
    for (const char *p = r->qr_for; *p; p++) mark = mark * 31 + (unsigned char)*p;
    op.d = (int16_t)mark;
    render_add(r, op, op.a, op.b, (float)(op.a + box - 1), (float)(op.b + box - 1));
}

static const char *failure(int fail)
{
    switch (fail) {
    case FAIL_PASSWORD: return "Wrong password";
    case FAIL_NOT_FOUND: return "Network not found";
    case FAIL_NO_INTERNET: return "No internet";
    default: return "Couldn't join";
    }
}

static void setup_screen(render_t *r, const world_t *w)
{
    const netview_t *v = &w->net.v;
    char line[48];
    switch (v->stage) {
    case SETUP_OFF:
    case SETUP_STARTING:
        title(r, "Meet your Brick", 76);
        brick(r, w, 290, 5, FACE_OPEN, 0, 0);
        note(r, "Getting ready", 352);
        return;
    case SETUP_SHOW:
        title(r, "Meet your Brick", 70);
        code(r, v);
        if (v->show_address) {
            note(r, "If no page opens, go to", 352);
            title(r, PORTAL_IP, 388);
        } else if (v->show_manual) {
            /* for a phone that cannot scan */
            snprintf(line, sizeof line, "Or join %s", v->name);
            note(r, line, 350);
            snprintf(line, sizeof line, "password %s", v->pass);
            note(r, line, 378);
            note(r, "then open " PORTAL_IP, 406);
        } else {
            note(r, "Scan with your phone and", 350);
            note(r, "pick your Wi-Fi there", 377);
        }
        return;
    case SETUP_PAGE:
        title(r, "Meet your Brick", 76);
        brick(r, w, 290, 5, FACE_HAPPY, 0, 0);
        note(r, "Pick your Wi-Fi", 346);
        note(r, "on your phone", 374);
        return;
    case SETUP_TRYING:
    case SETUP_CHECKING: {
        brick(r, w, 280, 5, FACE_FOCUS, (int)floorf(2 * sinf((float)fmod(w->now * 2, 6.2831853)) + .5f), -1);
        title(r, v->stage == SETUP_TRYING ? "Joining" : "Almost there", 340);
        const int lit = (int)(fmod(w->now, 1.2) / .4);
        for (int i = 0; i < 3; i++)
            render_add_ellipse(r, OP_ELLIPSE, SCREEN_C + (i - 1) * 24.0f, 388, 6, 6, 0xFFFFFF, i == lit ? 1.0f : .3f);
        return;
    }
    case SETUP_DONE: {
        const float u = w->net.worked_at < 0 ? 1 : clamp01((float)(w->now - w->net.worked_at) / .6f);
        brick(r, w, 290 - 80 * 4 * u * (1 - u), 6, FACE_HAPPY, 0, 0);
        words(r, NET_FONT_CLOCK, "Nice to meet you", SCREEN_C, 350, 0xFFFFFF);
        if (v->fail) {
            note(r, "No clock yet. A sign-in", 388);
            note(r, "page will not work.", 414);
        }
        return;
    }
    case SETUP_FAILED:
        if (!v->phone) {
            /* the phone dropped off while the radio changed channel: the code again */
            title(r, failure(v->fail), 70);
            code(r, v);
            note(r, "Scan to try again", 360);
            return;
        }
        title(r, failure(v->fail), 84);
        brick(r, w, 250, 4, FACE_WAIT, 0, -1);
        if (v->fail == FAIL_PASSWORD) {
            note(r, "Check it and try again", 306);
            note(r, "on your phone", 334);
        } else if (v->fail == FAIL_NOT_FOUND) {
            note(r, "I only see 2.4 GHz.", 296);
            note(r, "On an iPhone hotspot,", 328);
            note(r, "turn on Maximize", 356);
            note(r, "Compatibility.", 384);
        } else if (v->fail == FAIL_NO_INTERNET) {
            note(r, "It may need a sign-in page.", 296);
            note(r, "Try another network or", 328);
            note(r, "your phone's hotspot.", 356);
        } else {
            note(r, "Try again", 306);
            note(r, "on your phone", 334);
        }
        return;
    default: return;
    }
}

static void forget_screen(render_t *r, const world_t *w)
{
    title(r, "Forget this Wi-Fi?", 120);
    brick(r, w, 254, 3.4f, FACE_WAIT, 0, -1);
    note(r, "Your Brick goes offline", 290);
    note(r, "until you set it up again.", 318);
    apps_pill(r, SCREEN_C - 78, 374, 144, 60, 0x34353D);
    apps_words(r, APP_FONT_MID, "No", SCREEN_C - 78, 375, 0xFFFFFF);
    apps_pill(r, SCREEN_C + 78, 374, 144, 60, 0x7AEBCC);
    apps_words(r, APP_FONT_MID, "Yes", SCREEN_C + 78, 375, 0x06231B);
}

void net_build(render_t *r, const world_t *w)
{
    if (w->net.page == NETPAGE_FORGET) forget_screen(r, w);
    else setup_screen(r, w);
}

void net_build_home(render_t *r, const world_t *w)
{
    const netview_t *v = &w->net.v;
    if (v->time_known) over_sky(r, NET_FONT_CLOCK, v->time, SCREEN_C, 54);
    if (v->time_known && w->living.temp != TEMP_UNKNOWN) {
        char degrees[8];
        snprintf(degrees, sizeof degrees, "%d\x7f", w->living.temp);
        over_sky(r, NET_FONT_NOTE, degrees, SCREEN_C + 4, 87);
    }
    if (!v->missing) return;
    /* a small pixel signal sign with a cross: the remembered network is not there */
    const float x = SCREEN_C - 18, y = v->time_known ? 106 : 70;
    for (int i = 0; i < 3; i++)
        render_add_rect(r, x + i * 8, y + 8 - i * 6, 6, 8 + i * 6, 0xFFFFFF, .5f);
    for (int i = 0; i < 3; i++) {
        render_add_rect(r, x + 27 + i * 4, y + 4 + i * 4, 4, 4, 0xFF7A5C, 1);
        render_add_rect(r, x + 35 - i * 4, y + 4 + i * 4, 4, 4, 0xFF7A5C, 1);
    }
}

void net_paint(const render_t *r, uint16_t *fb, const render_op_t *op, rect_t c)
{
    if (op->type == OP_NETGLYPH) {
        const net_font_t *f = &NET_FONT[op->face];
        const net_glyph_t *g = &f->glyph[op->color];
        for (int y = c.y0; y <= c.y1; y++)
            for (int x = c.x0; x <= c.x1; x++) {
                const int i = x - op->a, j = y - op->b;
                if (i >= 0 && j >= 0 && i < g->w && j < g->h)
                    blend(&fb[y * SCREEN_PX + x], op->rgb,
                          f->alpha[g->at + (unsigned)(j * g->w + i)] * op->alpha / 255);
            }
        return;
    }
    /* the code: black squares on a white card with rounded corners. A row at a time and a square at
       a time: asking about every pixel by itself was too slow for the frame that first shows it. */
    const int side = qrcodegen_getSize(r->qr), box = op->c, radius = 18, px = op->face;
    for (int y = c.y0; y <= c.y1; y++) {
        const int j = y - op->b;
        if (j < 0 || j >= box) continue;
        const int cy = j < radius ? radius - j : j >= box - radius ? j - (box - radius - 1) : 0;
        int reach = radius;                 /* how far into a corner this row goes */
        while (reach * reach > radius * radius - cy * cy) reach--;
        int from = op->a + radius - reach, to = op->a + box - radius + reach;    /* to: just past */
        if (from < c.x0) from = c.x0;
        if (to > c.x1 + 1) to = c.x1 + 1;
        if (to <= from) continue;
        uint16_t *row = &fb[y * SCREEN_PX];
        fill_run(row + from, to - from, 0xFFFF);
        const int my = j / px - QR_QUIET;
        if (j < QR_QUIET * px || my >= side) continue;
        for (int mx = 0; mx < side; mx++) {
            if (!qrcodegen_getModule(r->qr, mx, my)) continue;
            int a = op->a + (QR_QUIET + mx) * px, b = a + px;
            if (a < from) a = from;
            if (b > to) b = to;
            if (b > a) fill_run(row + a, b - a, 0);
        }
    }
}
