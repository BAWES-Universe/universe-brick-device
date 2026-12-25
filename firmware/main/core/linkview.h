/*
 * What the screen knows about linking to Universe, and what it asks of the board. Plain C.
 * The board keeps a link_t (link.c) and hands its view over; linkview.c and draw_link.c only read it.
 */
#pragma once

#include "link.h"

/* the pages of VIEW_LINK */
enum {
    LINKPAGE_LINK,      /* making a link: the code, the question, the wait */
    LINKPAGE_ABOUT,     /* linked: how it stands, and Unlink */
    LINKPAGE_SURE,      /* the second press */
    LINKPAGE_GONE,      /* unlinked here: disconnect it on the phone too */
};

typedef struct {
    linkview_t v;                   /* the board's word */
    uint32_t request;               /* LINKREQ_ bits, taken by the board */
    uint8_t page;                   /* LINKPAGE_ */
    bool known;                     /* the board has been heard from at least once */
    bool under_way;                 /* this link has been seen to start */
    bool resting;                   /* put to sleep while linking: not left */
    uint16_t linked_rev, lost_rev;
    uint16_t gone_rev;              /* the board's when Unlink was pressed: the same until it is saved */
    uint16_t pressed_rev;           /* the question on the screen when the finger came down */
    double since;                   /* when the stage or the page last changed, on the animation clock */
    double lost_at;                 /* when "Not linked any more" began */
} linkui_t;

struct world;
struct render;

/* What the board knows now. */
void world_set_link(struct world *w, const linkview_t *v);
/* The LINKREQ_ bits asked since the last call, which are then forgotten, and the Brick chosen. */
unsigned world_take_link_request(struct world *w, unsigned *front);

/* for world.c and apps.c */
void linkview_step(struct world *w);
void linkview_up(struct world *w, bool tap);
void linkview_leave(struct world *w);
bool linkview_busy(const struct world *w);              /* a code or a question is up: do not dim */
bool linkview_swipe(struct world *w, int way);          /* on home: the next Brick (1) or the one before (-1) */
void linkview_pill_up(struct world *w);                 /* "Link to Universe" in controls was tapped */
/* The words on that pill, or NULL when it is not shown. */
const char *linkview_pill(const struct world *w, bool *lit);
/* What home says under the Brick, or NULL. `room` is for a name made up here. */
const char *linkview_label(const struct world *w, char *room, int size);

/* drawing: draw_link.c */
void link_build(struct render *r, const struct world *w);
void link_build_home(struct render *r, const struct world *w);
