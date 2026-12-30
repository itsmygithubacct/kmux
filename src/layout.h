/* SPDX-License-Identifier: MIT */
#ifndef KMUX_LAYOUT_H
#define KMUX_LAYOUT_H
#include "base.h"

/* How a window is divided. Works on pane numbers and cells only; it never touches a pane.
 * After a change the window reads the new places with km_layout_places(). A cell can have
 * any number of children. Sizes and results must match tmux 3.8a exactly, because
 * #{window_layout} and scripts depend on them. */
typedef struct KmLayout KmLayout;
typedef enum { KM_SPLIT_LEFTRIGHT, KM_SPLIT_TOPBOTTOM } KmSplit;
enum { KM_SPLIT_BEFORE=1, KM_SPLIT_FULL_SIZE=2 };
enum { KM_PANE_MINIMUM=1, KM_LAYOUT_MAXIMUM=10000 };
typedef struct { uint32_t pane; int x,y; unsigned cols,rows; bool floating; } KmPlace;

KmLayout *km_layout_new(unsigned cols, unsigned rows, uint32_t pane);
void km_layout_free(KmLayout *);
KmLayout *km_layout_copy(const KmLayout *);
void km_layout_size(const KmLayout *, unsigned *cols, unsigned *rows);
size_t km_layout_count(const KmLayout *);
/* size -1 halves. False if there is no space ("no space for new pane"). */
bool km_layout_split(KmLayout *, uint32_t target, uint32_t pane, KmSplit, int size, unsigned flags);
void km_layout_remove(KmLayout *, uint32_t pane);        /* gives the space to a neighbour */
bool km_layout_swap(KmLayout *, uint32_t, uint32_t);
void km_layout_resize(KmLayout *, unsigned cols, unsigned rows); /* the whole window */
void km_layout_resize_pane(KmLayout *, uint32_t pane, KmSplit, int change, bool opposite);
void km_layout_resize_pane_to(KmLayout *, uint32_t pane, KmSplit, unsigned size);
bool km_layout_spread(KmLayout *, uint32_t pane);        /* select-layout -E */
/* Floating panes lie above the tiled ones and are listed top first. */
void km_layout_float(KmLayout *, uint32_t pane, int x, int y, unsigned cols, unsigned rows);
bool km_layout_move_floating(KmLayout *, uint32_t pane, int x, int y, unsigned cols, unsigned rows);
void km_layout_raise(KmLayout *, uint32_t pane);

/* Named layouts: even-horizontal, tiled and so on. A unique prefix is enough; -1 if unknown. */
typedef struct { int main_width,main_height,other_width,other_height; } KmLayoutSizes; /* cells, 0 for default */
int km_layout_find(const char *name);
const char *km_layout_name(int index);
int km_layout_next(int index, int step);
void km_layout_arrange(KmLayout *, int index, const KmLayoutSizes *);

/* The text of #{window_layout}, checksum included, and back. panes gives the numbers to use in
 * order. *error is tmux's text. */
char *km_layout_print(const KmLayout *);
KmLayout *km_layout_parse(const char *, const uint32_t *panes, size_t count, char **error);

/* Where each pane is. rows of panes that touch the edge named by border_status are one less.
 * Writes at most capacity and returns the number of panes. */
typedef enum { KM_BORDER_STATUS_OFF, KM_BORDER_STATUS_TOP, KM_BORDER_STATUS_BOTTOM } KmBorderStatus;
size_t km_layout_places(const KmLayout *, KmBorderStatus, KmPlace *, size_t capacity);
/* The pane whose right or bottom border is at this position, for dragging with the mouse. */
bool km_layout_border_at(const KmLayout *, unsigned x, unsigned y, uint32_t *pane, KmSplit *);
#endif
