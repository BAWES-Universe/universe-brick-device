/* What hold to talk looks like (the approved drawings, mock-talk/talk.png). Plain C. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "render_int.h"

/* brick_ui.h's fonts, by number: it is large, so only draw_apps.c holds it */
enum { F_SMALL = 0, F_MID = 1, F_TITLE = 3 };

#define WHITE 0xFFFFFF
#define QUIET_INK 0xC9C8C4          /* 12 to 1 on black */
#define MINT 0x7AEBCC

#define LINE_W 350                  /* a caption line, inside the round glass */
#define LINE_H 34
#define PAGE_LINES 4
#define LINES_MOST 40
#define CAPTION_TOP 226             /* the middle of its first line */

#define FOOT 254                    /* where the big Brick stands, its size, and the words under it */
#define BIG 4.5f
#define TITLE_Y 303

static void title(render_t *r, const char *s, float y) { apps_words_within(r, F_TITLE, s, 380, SCREEN_C, y, WHITE); }
static void note(render_t *r, const char *s, float y) { apps_words_within(r, F_SMALL, s, 380, SCREEN_C, y, QUIET_INK); }

/* the Brick in front, standing at y */
static void brick(render_t *r, const world_t *w, float y, float px, float squash, brick_face_t face)
{
    render_add_brick(r, SCREEN_C, y, px, squash, 0, 0, face, w->color, 0, 0);
}

static float breathing(const world_t *w) { return .012f * sinf((float)fmod(w->now * 1.7, 6.2831853)); }

/* the microphones: what they heard just now, newest on the right */
static void bars(render_t *r, const world_t *w)
{
    static const float SHAPE[TALKUI_BARS] = { .55f, .8f, 1.0f, .75f, .95f, .7f, .5f };
    for (int i = 0; i < TALKUI_BARS; i++) {
        const float loud = (float)w->talk.bars[i] / 255;
        const int h = 9 + (int)(loud * SHAPE[i] * 52 + .5f);
        apps_pill(r, SCREEN_C + (i - TALKUI_BARS / 2) * 17, 366, 9, h, MINT);
    }
}

static void dots(render_t *r, const world_t *w, float y)
{
    const int lit = (int)(fmod(w->now, 1.2) / .4);
    for (int i = 0; i < 3; i++)
        render_add_ellipse(r, OP_ELLIPSE, SCREEN_C + (i - 1) * 24.0f, y, 6, 6, WHITE, i == lit ? 1.0f : .3f);
}

/* Where each line of the caption starts, broken between words; a word wider than a line, anywhere
   between letters. Returns how many lines; start[n] is the end. */
static int wrap(const char *s, uint16_t start[LINES_MOST + 1])
{
    const int len = (int)strlen(s);
    int n = 0, at = 0;
    while (at < len && n < LINES_MOST) {
        start[n++] = (uint16_t)at;
        int fits = at, space = -1, i = at;
        while (i < len) {
            int next = i + 1;
            while (next < len && ((uint8_t)s[next] & 0xc0) == 0x80) next++;
            if (apps_caption_width(s + at, next - at) > LINE_W) break;
            if (s[i] == ' ') space = i;
            i = fits = next;
        }
        if (i >= len) at = len;
        else if (s[i] == ' ') at = i + 1;
        else if (space > at) at = space + 1;
        else at = fits > at ? fits : i + 1;
    }
    start[n] = (uint16_t)len;
    return n;
}

/* The page of the caption that goes with where the voice is, or with the time it has been up. */
static void caption(render_t *r, const world_t *w, const talkview_t *v)
{
    const talkui_t *l = &w->talk;
    uint16_t start[LINES_MOST + 1];
    const int len = (int)strlen(v->caption), n = wrap(v->caption, start);
    float far = 0;
    if (l->played_asked) {
        far = (float)l->progress / 1000;
    } else if (!v->sound_wanted && len) {
        double read = .06 * len;
        if (read < 4) read = 4;
        far = (float)((w->clock - l->began) / read);
    }
    int first = 0;
    for (int p = PAGE_LINES; p < n; p += PAGE_LINES)
        if ((float)start[p] <= far * (float)len) first = p;
    const int lines = n - first < PAGE_LINES ? n - first : PAGE_LINES;
    for (int i = 0; i < lines; i++) {
        int from = start[first + i], to = start[first + i + 1];
        while (to > from && v->caption[to - 1] == ' ') to--;
        apps_caption(r, v->caption + from, to - from, SCREEN_C, (float)(CAPTION_TOP + i * LINE_H), WHITE);
    }
    if (v->more && first + lines >= n) note(r, "More on your phone", 390);
}

static brick_face_t said_face(int said)
{
    switch (said) {
    case SAID_PAGE:
    case SAID_PICTURE:
    case SAID_FILE:
    case SAID_NEW_BRICK: return FACE_HAPPY;
    case SAID_HOLD:
    case SAID_NEEDS_OK: return FACE_OPEN;
    default: return FACE_WAIT;
    }
}

void talk_build_screen(render_t *r, const world_t *w)
{
    const talkui_t *l = &w->talk;
    const double t = w->clock - l->began;
    switch (l->stage) {
    case TALKUI_LISTEN: {
        brick(r, w, FOOT, BIG, breathing(w), FACE_OPEN);
        title(r, "Listening", TITLE_Y);
        bars(r, w);
        const int left = (int)ceil(TALKUI_HOLD_S + TALKUI_MOST_S - t);
        if (left <= TALKUI_COUNT_S && left > 0) {
            char s[4];
            snprintf(s, sizeof s, "%d", left);
            apps_words(r, F_MID, s, SCREEN_C, 100, QUIET_INK);
        }
        return;
    }
    case TALKUI_WAIT: {
        brick(r, w, FOOT, BIG, breathing(w), FACE_FOCUS);
        const bool connecting = l->view && l->turn && l->view->id == l->turn && l->view->stage == TALKV_CONNECTING;
        const bool still = !connecting && t >= TALKUI_STILL_S;
        title(r, connecting ? "Connecting" : still ? "Still on it" : "Thinking", TITLE_Y);
        dots(r, w, 355);
        if (still) note(r, "You can put it down", 402);
        return;
    }
    case TALKUI_ANSWER: {
        const talkview_t *v = l->view;
        if (!v) return;
        const float loud = l->played_asked ? (float)l->voice / 255 : 0;
        brick(r, w, 182 - 7 * loud, 3.2f, breathing(w) - .06f * loud, loud > .25f ? FACE_OPEN : FACE_HAPPY);
        if (v->caption_shown && v->caption[0]) caption(r, w, v);
        else if (!v->caption_shown) title(r, "Answer is on", 260), title(r, "your phone", 302);
        return;
    }
    case TALKUI_SAID:
        brick(r, w, FOOT, BIG, breathing(w), said_face(l->said));
        title(r, talkui_said_title(l->said), TITLE_Y);
        note(r, talkui_said_note(l->said), 358);
        return;
    default:
        return;
    }
}
