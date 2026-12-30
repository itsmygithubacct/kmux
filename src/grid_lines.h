/* SPDX-License-Identifier: MIT */
#ifndef KMUX_GRID_LINES_H
#define KMUX_GRID_LINES_H
#include "grid.h"
/* How grid.c stores lines. Only for the grid_*.c files. */

/* A cell is five bytes: flags, then attributes, colours and character. If more is needed
 * the last four are an index into the line's items. */
enum { CELL_FG256=32, CELL_BG256=64, CELL_EXTENDED=128 }; /* after the KM_CELL_* flags */
typedef struct { uint8_t flags,attr,fg,bg,ch; } Cell;
typedef struct {
    uint32_t text;           /* the bytes, or if there are over four, where they start */
    int32_t fg,bg,us; uint32_t link; uint16_t attr; uint8_t flags,size,width;
} Item;
typedef struct {
    Item *items; uint8_t *bytes;
    uint32_t count,capacity,bytes_used,bytes_capacity; /* count includes items no cell uses now */
    KmLineMarks marks;
} Extra;
typedef struct {
    union { Cell *cells; uint8_t *packed; } u;
    Extra *extra;            /* NULL for plain lines */
    uint64_t revision;
    uint32_t time;
    /* tmux's cellused and cellsize can be seen in capture-pane, so they are kept as it
     * would have them. Only the first stored cells are in memory, the rest is cleared. */
    uint16_t used,size,stored;
    uint16_t flags;          /* KM_LINE_*, and LINE_PACKED */
} Line;
/* One byte for each cell: the character in default style, or 0 for a cleared cell. */
enum { LINE_PACKED=0x8000 };

enum { KM_LINE_CELLS_MAX=0x7FFF };
struct KmGrid {
    Line *lines; size_t start,capacity; /* row 0 is lines[start] */
    unsigned cols,rows,history,limit;
    unsigned scrolled;       /* history lines that resizing may bring back */
    bool keep;
    KmGridCounters counters;
};
static inline unsigned grid_total(const KmGrid *g) { return g->history+g->rows; }
static inline Line *grid_line(const KmGrid *g, unsigned row) { return &g->lines[g->start+row]; }

void line_touch(Line *);         /* a new revision; the functions below leave that to the caller */
void line_free(Line *);          /* leaves an empty line */
void line_empty(Line *, unsigned cols, int32_t bg);
void line_expand(Line *, unsigned cols, unsigned n);
void line_get(const Line *, unsigned x, KmCell *);
void line_set(Line *, unsigned cols, unsigned x, const KmCell *);
void line_set_ascii(Line *, unsigned cols, unsigned x, const KmCell *style, const char *, unsigned n);
void line_clear(Line *, unsigned cols, unsigned x, unsigned n, int32_t bg);
void line_move(Line *, unsigned cols, unsigned to, unsigned from, unsigned n, int32_t bg);
bool line_same_plain(const Line *, unsigned x, const KmCell *);
unsigned line_cell_width(const Line *, unsigned x);
void line_copy_cell(Line *to, unsigned cols, unsigned x, const Line *from, unsigned from_x);
void line_cut(Line *, unsigned first, unsigned count); /* keep only these cells */
void line_pack(Line *);          /* use as little memory as possible, for history */
void line_copy(Line *to, const Line *from);            /* to must be free */
size_t line_bytes(const Line *);
KmLineMarks *line_marks(Line *); /* ready to change */
#endif
