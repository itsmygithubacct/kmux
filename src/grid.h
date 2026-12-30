/* SPDX-License-Identifier: MIT */
#ifndef KMUX_GRID_H
#define KMUX_GRID_H
#include "base.h"
#include "cell.h"
#include "links.h"

/* Rows of cells with history above them. Row 0 is the oldest history line; the visible
 * area starts at km_grid_history(). Columns past the end of a stored line read as
 * default cells, so short lines stay cheap. */
typedef struct KmGrid KmGrid;

enum { KM_LINE_WRAPPED=1,        /* continues on the next line */
       KM_LINE_EXTENDED=2, KM_LINE_DEAD=4,
       KM_LINE_PROMPT=8, KM_LINE_OUTPUT=16 }; /* OSC 133 marks */

KmGrid *km_grid_new(unsigned cols, unsigned rows, unsigned history_limit);
void km_grid_free(KmGrid *);
KmGrid *km_grid_copy(const KmGrid *);
unsigned km_grid_cols(const KmGrid *);
unsigned km_grid_rows(const KmGrid *);
unsigned km_grid_history(const KmGrid *);        /* lines above the visible area */
unsigned km_grid_history_limit(const KmGrid *);
void km_grid_set_history_limit(KmGrid *, unsigned);
size_t km_grid_bytes(const KmGrid *);            /* memory in use, for #{history_bytes} */

void km_grid_get(const KmGrid *, unsigned x, unsigned row, KmCell *);
void km_grid_set(KmGrid *, unsigned x, unsigned row, const KmCell *);
unsigned km_grid_line_flags(const KmGrid *, unsigned row);
void km_grid_set_line_flags(KmGrid *, unsigned row, unsigned flags);
int64_t km_grid_line_time(const KmGrid *, unsigned row);
unsigned km_grid_line_cells(const KmGrid *, unsigned row);  /* stored cells */
unsigned km_grid_line_length(const KmGrid *, unsigned row); /* without trailing blanks */
/* Counts every change to the row, so a reader can skip unchanged ones. */
uint64_t km_grid_line_revision(const KmGrid *, unsigned row);

void km_grid_clear(KmGrid *, unsigned x, unsigned row, unsigned cols, unsigned rows, int32_t bg);
void km_grid_clear_history(KmGrid *);
void km_grid_scroll_history(KmGrid *, int32_t bg); /* push the top visible line into history */
void km_grid_scroll_region(KmGrid *, unsigned top, unsigned bottom, int32_t bg, bool keep_history);
void km_grid_reflow(KmGrid *, unsigned cols, unsigned *cx, unsigned *row); /* follows one position */
void km_grid_resize(KmGrid *, unsigned cols, unsigned rows);

/* Text of part of a row, as capture-pane prints it. last carries the style from the
 * previous call when escapes are wanted; start it with KM_CELL_DEFAULT. */
enum { KM_TEXT_ESCAPES=1,   /* SGR and OSC 8 (-e) */
       KM_TEXT_OCTAL=2,     /* print escapes as \ooo (-C) */
       KM_TEXT_TRIM=4,      /* drop trailing spaces */
       KM_TEXT_USED_ONLY=8, /* stop at the last stored cell (-T) */
       KM_TEXT_EMPTY_CELLS=16 }; /* include cells never written (-N) */
char *km_grid_text(const KmGrid *, const KmLinks *, unsigned x, unsigned row, unsigned cols,
                   unsigned flags, KmCell *last);
#endif
