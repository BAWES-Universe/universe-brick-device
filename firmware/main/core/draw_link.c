/* What linking to Universe looks like. Plain C. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "net_ui.h"
#include "qrcodegen.h"
#include "render_int.h"

/* brick_ui.h's fonts, by number: it is large, so only draw_apps.c holds it */
enum { F_SMALL = 0, F_MID = 1, F_TITLE = 3, F_TIME = 6 };

#define QR_QUIET 4          /* white squares round the code, as the standard asks */
#define QR_ROOM 262         /* the most the code and its white may take across */
#define QR_TOP 62
#define BUTTON_Y 374
#define NAME_WIDE 350       /* how much of the round glass a line at 104 has */

static void title(render_t *r, const char *s, float y) { apps_words_within(r, F_TITLE, s, 340, SCREEN_C, y, 0xFFFFFF); }
static void note(render_t *r, const char *s, float y) { apps_words_within(r, F_SMALL, s, 380, SCREEN_C, y, 0xC9C8C4); }

static void button(render_t *r, int cx, int width, uint32_t fill, const char *s, uint32_t ink)
{
    apps_pill(r, cx, BUTTON_Y, width, 60, fill);
    apps_words(r, F_MID, s, (float)cx, BUTTON_Y + 1, ink);
}

static void brick(render_t *r, const world_t *w, float x, float y, float px, brick_face_t face, int color)
{
    render_add_brick(r, x, y, px, .012f * sinf((float)fmod(w->now * 1.7, 6.2831853)), 0, 0, face, color, 0, 0);
}

/* three dots, one lit in turn */
static void waiting(render_t *r, const world_t *w, float y)
{
    const int lit = (int)(fmod(w->now, 1.2) / .4);
    for (int i = 0; i < 3; i++)
        render_add_ellipse(r, OP_ELLIPSE, SCREEN_C + (i - 1) * 24.0f, y, 6, 6, 0xFFFFFF, i == lit ? 1.0f : .3f);
}

/* the square, made once and kept until the address changes; false if it cannot be made */
static bool code(render_t *r, const char *url)
{
    if (strcmp(url, r->qr_for)) {
        uint8_t scratch[NET_QR_BYTES];
        r->qr_for[0] = 0;
        if (strlen(url) >= sizeof r->qr_for
            || !qrcodegen_encodeText(url, scratch, r->qr, qrcodegen_Ecc_MEDIUM, 1, NET_QR_VERSION, qrcodegen_Mask_AUTO,
                                     true))
            return false;
        memcpy(r->qr_for, url, strlen(url) + 1);
    }
    const int side = qrcodegen_getSize(r->qr), px = QR_ROOM / (side + 2 * QR_QUIET);
    const int box = (side + 2 * QR_QUIET) * px;
    render_op_t op = render_op_new(OP_QR, 0xFFFFFF, 1);
    op.a = (int16_t)(SCREEN_C - box / 2);
    op.b = (int16_t)(QR_TOP + (QR_ROOM - box) / 2);
    op.c = (int16_t)box;
    op.face = (uint8_t)px;
    /* so that a new address repaints it */
    unsigned mark = 0;
    for (const char *p = r->qr_for; *p; p++) mark = mark * 31 + (unsigned char)*p;
    op.d = (int16_t)mark;
    render_add(r, op, op.a, op.b, (float)(op.a + box - 1), (float)(op.b + box - 1));
    return true;
}

static void question(render_t *r, const world_t *w)
{
    const linkview_t *v = &w->link.v;
    char line[96];
    /* The name is compared with the one on the phone, so it has a line to itself, in the largest letters that hold it whole */
    static const uint8_t size[] = { F_TITLE, F_MID, F_SMALL };
    snprintf(line, sizeof line, "%s?", v->owner[0] ? v->owner : "your account");
    size_t pick = 0;
    while (pick < sizeof size - 1 && apps_words_width(size[pick], line) > NAME_WIDE) pick++;
    note(r, "Link to", 64);
    apps_words_within(r, size[pick], line, NAME_WIDE, SCREEN_C, 104, 0xFFFFFF);
    const int all = v->n + v->more, shown = v->n > 4 ? 4 : v->n;
    const float px = shown > 3 ? 2.5f : 3.1f, wide = 32 * px;
    for (int i = 0; i < shown; i++)
        brick(r, w, SCREEN_C + (i - (shown - 1) / 2.0f) * wide * .98f, 218, px, FACE_OPEN, v->brick[i].color);
    if (!all) {
        note(r, "No Bricks picked yet", 250);
    } else if (all == 1) {
        snprintf(line, sizeof line, "%s moves in", v->n && v->brick[0].name[0] ? v->brick[0].name : "1 Brick");
        note(r, line, 262);
    } else {
        snprintf(line, sizeof line, "%d Bricks move in", all);
        note(r, line, 262);
        if (all > shown) {
            snprintf(line, sizeof line, "%d more than shown here", all - shown);
            note(r, line, 296);
        }
    }
    button(r, SCREEN_C - 78, 144, 0x34353D, "No", 0xFFFFFF);
    button(r, SCREEN_C + 78, 144, 0x7AEBCC, "Link", 0x06231B);
}

static void linking(render_t *r, const world_t *w)
{
    const linkview_t *v = &w->link.v;
    const bool online = w->net.v.link == LINK_ON;
    switch (v->stage) {
    case LINKV_CODE: {
        note(r, "Scan with your phone", 40);
        const bool drawn = code(r, v->url);
        char digits[8];
        snprintf(digits, sizeof digits, "%.3s %.3s", v->code, v->code + 3);
        apps_words(r, F_TIME, digits, SCREEN_C, drawn ? 362 : 233, 0xFFDA6B);
        note(r, "then type these", 414);
        return;
    }
    case LINKV_CONFIRM: question(r, w); return;
    case LINKV_NOT_READY:
        title(r, "Not ready yet", 100);
        brick(r, w, SCREEN_C, 290, 5, FACE_WAIT, w->color);
        note(r, "Linking comes with an update", 352);
        return;
    case LINKV_FAILED:
        title(r, "That didn't work", 100);
        brick(r, w, SCREEN_C, 278, 5, FACE_WAIT, w->color);
        note(r, "Nothing was linked", 318);
        button(r, SCREEN_C, 200, 0x7AEBCC, "Try again", 0x06231B);
        return;
    default:
        title(r, v->stage == LINKV_SENDING ? "Linking" : "Link to Universe", 100);
        brick(r, w, SCREEN_C, 290, 5, FACE_FOCUS, w->color);
        if (v->update) note(r, "Update needed", 346);
        else note(r, online ? "Reaching Universe" : "Waiting for Wi-Fi", 346);
        waiting(r, w, 390);
        return;
    }
}

void link_build(render_t *r, const world_t *w)
{
    const linkview_t *v = &w->link.v;
    switch (w->link.page) {
    case LINKPAGE_ABOUT: {
        char line[40];
        title(r, "Linked to Universe", 92);
        brick(r, w, SCREEN_C, 236, 3.4f, FACE_HAPPY, w->color);
        const int all = v->n + v->more;
        if (v->update) snprintf(line, sizeof line, "Update needed");
        else snprintf(line, sizeof line, "%d %s, %s", all, all == 1 ? "Brick" : "Bricks", v->online ? "online" : "offline");
        note(r, line, 282);
        button(r, SCREEN_C, 280, 0x34353D, "Unlink this device", 0xFF8D96);
        return;
    }
    case LINKPAGE_SURE:
        title(r, "Unlink?", 100);
        brick(r, w, SCREEN_C, 228, 3.4f, FACE_WAIT, w->color);
        note(r, "Your Bricks leave", 274);
        note(r, "this device", 304);
        button(r, SCREEN_C - 78, 144, 0x34353D, "No", 0xFFFFFF);
        button(r, SCREEN_C + 78, 144, 0xD92C3C, "Unlink", 0xFFFFFF);
        return;
    case LINKPAGE_GONE:
        /* not "Unlinked" until the board has saved it: until then a restart could undo it */
        title(r, v->gone_rev != w->link.gone_rev ? "Unlinked" : "Unlinking...", 100);
        brick(r, w, SCREEN_C, 270, 4.5f, FACE_REST, w->color);
        note(r, "Disconnect it on your", 320);
        note(r, "phone too", 350);
        return;
    default: linking(r, w); return;
    }
}

/* under the Brick on home: its name, and a dot for each Brick */
void link_build_home(render_t *r, const world_t *w)
{
    char room[16];
    const char *label = linkview_label(w, room, sizeof room);
    if (label) {
        const int need = apps_words_width(F_MID, label) + 44;
        const int width = need > 340 ? 340 : need < 120 ? 120 : need;
        apps_pill_faded(r, SCREEN_C, 372, width, 50, 0x000000, .72f);
        apps_words_within(r, F_MID, label, (float)(width - 36), SCREEN_C, 373, 0xFFFFFF);
    }
    const linkview_t *v = &w->link.v;
    if (!v->linked || v->n < 2) return;
    const float gap = fminf(20, 240.0f / (float)(v->n - 1));
    for (int i = 0; i < v->n; i++) {
        const float rad = i == v->front ? 6 : 4;
        render_add_ellipse(r, OP_ELLIPSE, SCREEN_C + (i - (v->n - 1) / 2.0f) * gap, 418, rad, rad, 0xFFFFFF,
                           i == v->front ? 1.0f : .55f);
    }
}
