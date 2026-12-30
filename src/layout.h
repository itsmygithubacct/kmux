/* SPDX-License-Identifier: MIT */
#ifndef KMUX_LAYOUT_H
#define KMUX_LAYOUT_H
#include "base.h"
#include <limits.h>

/* How a window is divided. Works on pane numbers and cells only; it never touches a pane.
 * After a change the window reads the new places with km_layout_places(). A cell can have
 * any number of children. Sizes and results must match tmux 3.8a exactly, because
 * #{window_layout} and scripts depend on them.
 *
 * A layout also keeps the two lists that tmux keeps in the window, because results depend on
 * them: the order of the panes (their index, and the order named layouts use) and the order
 * from top to bottom. A pane number that is not in the layout is ignored everywhere. */
typedef struct KmLayout KmLayout;
typedef enum { KM_SPLIT_LEFTRIGHT, KM_SPLIT_TOPBOTTOM } KmSplit;
enum { KM_SPLIT_BEFORE=1, KM_SPLIT_FULL_SIZE=2 };
enum { KM_PANE_MINIMUM=1, KM_LAYOUT_MAXIMUM=10000 };
#define KM_PANE_NONE UINT32_MAX
typedef struct { uint32_t pane; int x,y; unsigned cols,rows; bool floating; } KmPlace;
typedef enum { KM_BORDER_STATUS_OFF, KM_BORDER_STATUS_TOP, KM_BORDER_STATUS_BOTTOM } KmBorderStatus;

KmLayout *km_layout_new(unsigned cols, unsigned rows, uint32_t pane);
void km_layout_free(KmLayout *);
KmLayout *km_layout_copy(const KmLayout *);
/* The size of the window. Named layouts and layout text can change it. */
void km_layout_size(const KmLayout *, unsigned *cols, unsigned *rows);
size_t km_layout_count(const KmLayout *);
size_t km_layout_count_tiled(const KmLayout *);
/* Pane numbers by index, or from top to bottom. Writes at most capacity, returns the number. */
size_t km_layout_order(const KmLayout *, uint32_t *panes, size_t capacity);
size_t km_layout_stack(const KmLayout *, uint32_t *panes, size_t capacity);

/* Options that change how small a pane can be. Set them when an option changes; this moves
 * nothing by itself. */
typedef struct {
    KmBorderStatus border_status; /* the window's; the values for floating panes only are OFF */
    bool bars;                    /* pane-scrollbars on, so they take columns from every pane */
    bool bars_left;
} KmLayoutRules;
void km_layout_set_rules(KmLayout *, const KmLayoutRules *);
typedef struct {
    bool borderless;              /* pane-border-lines none, for when it floats */
    bool over_zoom;               /* stays visible over a zoomed pane (new-pane -A) */
    bool bar_hidden;              /* no bar in spite of the rules: the alternate screen is on */
    unsigned bar;                 /* columns of its scroll bar with padding, at least 1 */
} KmLayoutTraits;
void km_layout_set_traits(KmLayout *, uint32_t pane, const KmLayoutTraits *);
void km_layout_set_active(KmLayout *, uint32_t pane);

/* size -1 halves. False if there is no space ("no space for a new pane"), or if target floats
 * ("can't split a floating pane"). */
bool km_layout_split(KmLayout *, uint32_t target, uint32_t pane, KmSplit, int size, unsigned flags);
/* The same with a pane that is taken from a layout, which can be this one (join-pane). */
bool km_layout_join(KmLayout *, uint32_t target, KmLayout *from, uint32_t pane, KmSplit, int size,
                    unsigned flags);
void km_layout_remove(KmLayout *, uint32_t pane);        /* gives the space to a neighbour */
bool km_layout_swap(KmLayout *, uint32_t, uint32_t);
bool km_layout_swap_between(KmLayout *, uint32_t, KmLayout *, uint32_t);
void km_layout_rotate(KmLayout *, bool down);            /* rotate-window */
void km_layout_resize(KmLayout *, unsigned cols, unsigned rows); /* the whole window */
void km_layout_resize_pane(KmLayout *, uint32_t pane, KmSplit, int change, bool opposite);
void km_layout_resize_pane_to(KmLayout *, uint32_t pane, KmSplit, unsigned size);
bool km_layout_spread(KmLayout *, uint32_t pane);        /* select-layout -E */

/* Only this pane, and those that stay over it. Every function that edits tiled panes ends the
 * zoom first, as tmux does. Zooming fails if there is one pane or one is zoomed already. */
bool km_layout_zoom(KmLayout *, uint32_t pane);
bool km_layout_unzoom(KmLayout *);
uint32_t km_layout_zoomed(const KmLayout *);             /* KM_PANE_NONE if not */

/* Floating panes lie above the tiled ones. x, y, cols and rows are the inside, without border.
 * A pane of the layout starts to float, or a new one is added next to the active pane. */
void km_layout_float(KmLayout *, uint32_t pane, int x, int y, unsigned cols, unsigned rows);
/* Adds a new one after target, or KM_PANE_NONE for the whole window. It goes to the top, or under
 * a modal pane. */
bool km_layout_add_floating(KmLayout *, uint32_t target, const KmPlace *, unsigned flags, uint32_t modal);
/* split-window with a floating target: the space is shared if there is not enough. The pane is
 * added as above. */
bool km_layout_split_floating(KmLayout *, uint32_t target, uint32_t pane, KmSplit, unsigned flags,
                              bool borderless, uint32_t modal);
bool km_layout_tile(KmLayout *, uint32_t pane);          /* back into the layout; false if no space */
bool km_layout_move_floating(KmLayout *, uint32_t pane, int x, int y, unsigned cols, unsigned rows);
/* resize-pane for one. Sizes given to _to include the border. *error is tmux's text. */
bool km_layout_resize_floating(KmLayout *, uint32_t pane, KmSplit, int change, bool opposite, char **error);
bool km_layout_resize_floating_to(KmLayout *, uint32_t pane, KmSplit, unsigned size, char **error);
/* Where new-pane and break-pane -W put a pane. Fields that were not given are KM_UNSET; sizes and
 * places given include the border. pane is the one that will float, if it exists: it goes back to
 * where it floated before. */
#define KM_UNSET INT_MAX
typedef struct { int x,y,cols,rows; } KmFloatRequest;
bool km_layout_choose_place(KmLayout *, uint32_t pane, bool borderless, const KmFloatRequest *,
                            KmPlace *, char **error);
void km_layout_raise(KmLayout *, uint32_t pane);
void km_layout_set_depth(KmLayout *, uint32_t pane, unsigned depth); /* move-pane -z */
/* A position of move-pane -P: a place such as top-left or a depth such as backward-loop. */
bool km_layout_put(KmLayout *, uint32_t pane, const char *position);

/* Named layouts: even-horizontal, tiled and so on. A unique prefix is enough; -1 if unknown.
 * The sizes are the text of the options, in cells or percent. NULL is the default. */
typedef struct {
    const char *main_width,*main_height,*other_width,*other_height;
    unsigned tiled_columns; /* tiled-layout-max-columns, 0 for no limit */
} KmLayoutSizes;
int km_layout_find(const char *name);
const char *km_layout_name(int index);
int km_layout_next(int index, int step); /* index -1 if none was used yet */
void km_layout_arrange(KmLayout *, int index, const KmLayoutSizes *);

/* The text of #{window_layout} and back. last lists the panes that were active before, latest
 * first; it and first_index are only printed. */
enum { KM_LAYOUT_VISIBLE=1,     /* #{window_visible_layout}: as it is while zoomed */
       KM_LAYOUT_OLD=2 };       /* the format with a checksum, for control clients */
char *km_layout_print(const KmLayout *, unsigned flags, unsigned first_index, const uint32_t *last,
                      size_t last_count);
/* What a text says about the panes besides places. In the old format it says nothing: focus is
 * false and the window keeps its active pane and its list. */
typedef struct {
    bool focus;
    uint32_t active;              /* KM_PANE_NONE: keep the active one */
    uint32_t *last; size_t last_count; /* replaces the window's list. The caller frees it */
} KmLayoutFocus;
/* Gives the panes of this layout the places in the text. On failure nothing changes and *error is
 * tmux's text. window is only for that text. */
bool km_layout_apply(KmLayout *, const char *text, uint32_t window, KmLayoutFocus *, char **error);
/* A new layout from text. panes gives the numbers to use in order. */
KmLayout *km_layout_parse(const char *, const uint32_t *panes, size_t count, char **error);

/* Where each visible pane is, from top to bottom. rows of tiled panes that touch the edge named by
 * the status are one less, and scroll bars are taken off. As in tmux, odd option values can give a
 * size of 0. Writes at most capacity and returns the number of panes. */
size_t km_layout_places(const KmLayout *, KmBorderStatus, KmPlace *, size_t capacity);
/* The place in the layout, before status line and scroll bar. */
bool km_layout_place(const KmLayout *, uint32_t pane, KmPlace *);
/* The layout as it is without a zoomed pane, whether there is one now or not: its size, the cell of a pane, if that
 * gives a row to a status on the border, and the lines between tiled panes, inner ones first. Writes at most
 * capacity lines and returns the number of them. */
void km_layout_whole_size(const KmLayout *, unsigned *cols, unsigned *rows);
bool km_layout_whole_place(const KmLayout *, uint32_t pane, KmPlace *);
bool km_layout_whole_touches(const KmLayout *, uint32_t pane, KmBorderStatus);
typedef struct { bool down; int at,from,to; } KmLayoutLine; /* a column with rows from up to before to, or a row with columns */
size_t km_layout_whole_lines(const KmLayout *, KmLayoutLine *, size_t capacity);
/* The pane whose right or bottom border is at this position. If a group of panes ends there, one
 * pane of the group. */
bool km_layout_border_at(const KmLayout *, unsigned x, unsigned y, uint32_t *pane, KmSplit *);
/* Whether exactly two tiled panes are visible, and how they are split. Their border can be half in the
 * colour of each. */
bool km_layout_two_panes(const KmLayout *, KmSplit *);
/* Dragging the border at from with the mouse. A corner moves both borders. True if there was
 * something to resize. */
bool km_layout_drag(KmLayout *, unsigned from_x, unsigned from_y, unsigned x, unsigned y);
#endif
