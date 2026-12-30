/* SPDX-License-Identifier: MIT */
#ifndef KMUX_LAYOUT_INTERNAL_H
#define KMUX_LAYOUT_INTERNAL_H
#include "layout.h"

/* The tree behind KmLayout, for the layout files only.
 *
 * A node has children side by side or on top of each other, a leaf has a pane. Floating panes are
 * leaves too: they keep their position between their siblings, so that they can go back there, but
 * take no space. Sizes are unsigned and wrap in a few places where tmux lets them. */
typedef struct Cell Cell;
typedef struct Slot Slot;
typedef enum { CELL_PANE, CELL_LEFTRIGHT, CELL_TOPBOTTOM } CellKind;
struct Cell {
    Cell *parent,*first,*last,*prev,*next;
    CellKind kind;
    bool floating;           /* leaves only */
    unsigned tiled;          /* tiled leaves in here, itself included. 0 takes no space */
    Slot *slot;              /* the pane of a leaf */
    int x,y; unsigned cols,rows;
    bool remembered;         /* the next four are where it floated last */
    int float_x,float_y; unsigned float_cols,float_rows;
};
struct Slot {
    uint32_t pane;
    KmLayoutTraits traits;
    Cell *cell;              /* NULL while hidden by a zoomed pane */
    Cell *saved;             /* its cell in saved_root */
    bool zoomed;
};
struct KmLayout {
    Cell *root;
    Cell *saved_root;        /* the whole layout while a pane is zoomed, else NULL */
    unsigned cols,rows;      /* of the window. The root can differ if all panes float */
    Slot **order,**stack;    /* the same slots by index, and from top to bottom */
    size_t count,capacity;
    uint32_t active;
    KmLayoutRules rules;
    int next_x,next_y;       /* last place chosen for a new floating pane, 0 for none */
};

static inline CellKind cell_kind(KmSplit s) { return s==KM_SPLIT_LEFTRIGHT?CELL_LEFTRIGHT:CELL_TOPBOTTOM; }
static inline KmSplit cell_split(const Cell *c) { return c->kind==CELL_LEFTRIGHT?KM_SPLIT_LEFTRIGHT:KM_SPLIT_TOPBOTTOM; }
static inline KmSplit split_other(KmSplit s) { return s==KM_SPLIT_LEFTRIGHT?KM_SPLIT_TOPBOTTOM:KM_SPLIT_LEFTRIGHT; }
static inline unsigned cell_length(const Cell *c, KmSplit s) { return s==KM_SPLIT_LEFTRIGHT?c->cols:c->rows; }
static inline void cell_set_length(Cell *c, KmSplit s, unsigned n) { if(s==KM_SPLIT_LEFTRIGHT) c->cols=n; else c->rows=n; }
static inline void cell_place(Cell *c, unsigned cols, unsigned rows, int x, int y) {
    c->cols=cols; c->rows=rows; c->x=x; c->y=y;
}

Cell *cell_new(CellKind);
void cell_free(Cell *);                              /* with its children */
void cell_link(Cell *parent, Cell *after, Cell *);   /* after NULL puts it first */
void cell_unlink(Cell *);
void cell_replace(Cell *old, Cell *new_cell);        /* old is left without parent */
void cell_set_floating(Cell *, bool);
void cell_set_slot(Cell *, Slot *);
Cell *cell_neighbour(Cell *);                        /* who gets or gives space */
Cell *cell_wrap(Cell **root, Cell *, KmSplit);       /* puts a new node in its place, with it inside */
void cell_destroy(KmLayout *, Cell **root, Cell *);  /* gives its space away. No slot may use it */
bool cell_touches_status(const Cell *root, const Cell *, KmBorderStatus);

unsigned cell_spare(const KmLayout *, const Cell *, KmSplit); /* how much it can shrink */
void cell_adjust(const KmLayout *, Cell *, KmSplit, int change);
bool cell_spread(const KmLayout *, Cell *parent);
void cell_remove_tile(KmLayout *, Cell *);
bool cell_split_fits(const KmLayout *, const Cell *, KmSplit, const Slot *);
void cell_split_sizes(const Cell *, KmSplit, int size, bool before, unsigned *first, unsigned *second);
void layout_fix_offsets(KmLayout *);

Slot *layout_slot(const KmLayout *, uint32_t pane);
Cell *layout_cell(const KmLayout *, uint32_t pane);  /* visible cell or NULL */
Slot *layout_new_slot(uint32_t pane);
void layout_insert_slot(KmLayout *, Slot *, size_t order, size_t stack);
void layout_take_slot(KmLayout *, Slot *);           /* out of both lists */
size_t layout_order_index(const KmLayout *, const Slot *);
size_t layout_stack_index(const KmLayout *, const Slot *);
void layout_restack(KmLayout *, Slot *, size_t index); /* index counts without the slot itself */
#endif
