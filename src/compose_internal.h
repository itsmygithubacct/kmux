/* SPDX-License-Identifier: MIT */
#ifndef KMUX_COMPOSE_INTERNAL_H
#define KMUX_COMPOSE_INTERNAL_H
#include "compose.h"

/* What is at one place of the client. Everything visible is marked first, from the lowest up, and only
 * what is left at the end gets drawn. */
typedef enum { MAP_OUTSIDE, MAP_EMPTY, MAP_PANE, MAP_BORDER, MAP_STATUS, MAP_BAR, MAP_SCREEN } MapKind;
enum { MAP_LEFT=1, MAP_RIGHT=2, MAP_UP=4, MAP_DOWN=8 }; /* where a line goes on */
enum { MAP_NOBODY=UINT16_MAX };
typedef struct {
    uint8_t kind,lines;               /* lines: MAP_LEFT and so on */
    bool arrow;
    uint16_t owner;                   /* pane, or number of the screen. A border: who gives the style */
    union {
        struct { int32_t x,y; } at;   /* in the pane, screen, bar or status line */
        struct { uint16_t top,bottom,left,right; } beside; /* panes next to a border */
    };
} MapCell;
typedef struct {
    const KmScene *scene;
    unsigned cols,rows,top,view_rows; /* rows of the window start at top */
    MapCell *cells;
    KmSceneScreen *screens; size_t screen_count;
    unsigned *status_widths;          /* for each pane */
} Map;
void map_build(Map *, const KmScene *);
void map_free(Map *);
static inline bool map_beside(const MapCell *c, unsigned pane) {
    return c->beside.top==pane || c->beside.bottom==pane || c->beside.left==pane || c->beside.right==pane;
}
/* Whether a pane's box, border and bar included, that lies over the active one hides this window place. */
bool map_covers(const KmScenePane *, const KmScene *, int x, int y);
/* Fills the images of the frame, and marks placeholders or draws boxes in its cells. After the text. */
void compose_images(const Map *, KmFrame *);
#endif
