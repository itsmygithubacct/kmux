/* SPDX-License-Identifier: MIT */
#ifndef KMUX_COMPOSE_H
#define KMUX_COMPOSE_H
#include "colour.h"
#include "frame.h"
#include "layout.h"
#include "screen.h"

/* From panes and settings to a frame: what one client shows. It knows no server objects, only this
 * description, which draw.c fills. Nothing in it is kept after the call, but the frame's links point
 * into the tables of the screens. */

/* In the order of the values of the options pane-border-lines and pane-border-indicators. */
typedef enum { KM_LINES_SINGLE, KM_LINES_DOUBLE, KM_LINES_HEAVY, KM_LINES_SIMPLE, KM_LINES_NUMBER,
               KM_LINES_SPACES, KM_LINES_NONE } KmLines;
typedef enum { KM_INDICATE_OFF, KM_INDICATE_COLOUR, KM_INDICATE_ARROWS, KM_INDICATE_BOTH } KmIndicators;

typedef struct {
    const KmScreen *screen;
    int x,y; unsigned cols,rows;      /* in the window, from km_layout_places() */
    bool floating;
    unsigned index;                   /* #{pane_index}, for the line type "number" */
    int32_t fg,bg; unsigned dim;      /* window-style or window-active-style; dim in percent */
    const KmPalette *palette;         /* may be NULL */
    KmLines lines; KmCell border;     /* the active or the other border style, as is right for it */
    KmBorderStatus status;            /* OFF as well for a mode that hides it while zoomed */
    struct {
        unsigned width,pad;           /* width 0: no scroll bar now */
        bool left,overlay;            /* overlay: over the pane (modal, auto-hide), not beside it */
        KmCell style;
        bool moved; unsigned offset,lines; /* in copy mode: lines above the view, and all history */
    } bar;
    const KmScreen *prompt;           /* one row over the first or last row of the pane, or NULL */
    /* What to show on it, usually the images of the screen. In copy mode those of its text, moved by some cells. */
    const struct KmImages *images; int images_x,images_y;
} KmScenePane;
/* A screen on top, all of it. */
typedef struct { const KmScreen *screen; int x,y; } KmSceneScreen;

/* What the terminal can erase: to the end of a row, from its start, some columns, with a background colour. */
enum { KM_ERASES_END=1, KM_ERASES_START=2, KM_ERASES_SOME=4, KM_ERASES_COLOUR=8 };

/* Images that the terminal can show. Without either a Sixel image is a box of text. */
enum { KM_SHOWS_SIXEL=1, KM_SHOWS_KITTY=2 };

typedef struct {
    unsigned cols,rows;               /* the client */
    unsigned shows;                   /* KM_SHOWS_* */
    unsigned erases;                  /* KM_ERASES_*. Blanks that are not erased keep their text colour */
    unsigned status_lines; bool status_top; /* rows that the window cannot use, and where */
    const KmSceneScreen *lines; size_t line_count; /* status lines, message, prompt. Client places */

    unsigned window_cols,window_rows,view_x,view_y;
    const KmScenePane *panes; size_t pane_count; /* the visible ones, lowest first */
    int active,marked;                /* index in panes, -1 for none */
    KmIndicators indicators;
    bool halves; KmSplit halves_split; /* from km_layout_two_panes() */
    KmCell border;                    /* pane-border-style of the window, under the fill */
    KmCell inside,outside;            /* fill-character where no pane is. Size 0 is the default */
    /* The status line of a pane: its text on a new screen of this width. What is not written shows the
     * border. The screen must live until km_compose() returns. NULL is no text. */
    const KmScreen *(*pane_status)(void *data, size_t pane, unsigned width);
    void *data;

    const KmSceneScreen *menus; size_t menu_count; /* over the panes only, window places, lowest first */
    const KmSceneScreen *over; size_t over_count;  /* over everything, client places, lowest first */
    /* Cursor and modes come from here if there is a prompt, menu or popup, else from the active pane.
     * Client place of its first cell. A cursor outside the client is hidden. */
    const KmSceneScreen *focus;
    bool no_cursor;                   /* there is something on top without a cursor or modes */
    bool mouse,mouse_moves;           /* the option mouse; movement is wanted too */
    bool plain_bold;                  /* the terminal does not show bold in bright colours (Nobr) */
    const int32_t *theme;             /* KM_THEME_COLOURS colours of the client, or NULL */
    int32_t default_fg,default_bg;    /* what dim makes darker for the default; KM_COLOUR_DEFAULT if unknown */
} KmScene;
#define KM_SCENE_EMPTY ((KmScene){.erases=15,.active=-1,.marked=-1,.border=KM_CELL_DEFAULT,\
                                  .default_fg=KM_COLOUR_DEFAULT,.default_bg=KM_COLOUR_DEFAULT})

/* What is kept between the frames of one client: where everything was, and which lines it showed. If only lines
 * changed, only they are drawn again. NULL is the start. */
typedef struct KmComposed KmComposed;
typedef struct { KmComposed *last; } KmComposer;
void km_composer_free(KmComposer *);
/* The frame must have the size of the client. All of it is up to date afterwards except title and path, and the rows
 * that changed are marked. */
void km_compose(KmComposer *, const KmScene *, KmFrame *);

/* The part of a scroll bar that stands for the visible lines, from the top of the pane. */
void km_compose_slider(const KmScenePane *, unsigned *y, unsigned *rows);
/* The view offset that keeps the cursor of the active pane in sight. It is a negative int if that is left of
 * the window or above it. */
void km_compose_follow(const KmScene *, unsigned *view_x, unsigned *view_y);
#endif
