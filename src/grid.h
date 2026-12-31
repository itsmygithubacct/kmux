/* SPDX-License-Identifier: MIT */
#ifndef KMUX_GRID_H
#define KMUX_GRID_H
#include "base.h"
#include "cell.h"
#include "links.h"

/* Rows of cells with history above them. Row 0 is the oldest history line; the visible
 * area starts at km_grid_history(). Columns past the end of a stored line read as
 * default cells, so short lines stay cheap. A row or column out of range is ignored. */
typedef struct KmGrid KmGrid;

enum { KM_LINE_WRAPPED=1,        /* continues on the next line */
       KM_LINE_EXTENDED=2,       /* has held a cell that is more than one plain byte */
       KM_LINE_DEAD=4,           /* never seen from outside */
       KM_LINE_PROMPT=8, KM_LINE_OUTPUT=16, /* OSC 133 marks: a prompt or output starts here */
       KM_LINE_SECOND_PROMPT=32, KM_LINE_COMMAND=64, KM_LINE_OUTPUT_END=128,
       KM_LINE_LINK=256,         /* has held a hyperlink */
       /* The output of a command starts, or ended, where the line after this one starts. Only kmux has these. A shell that
        * clears the line of its prompt takes the marks above away, but not these. In a wrapped line they are in any part. */
       KM_LINE_OUTPUT_BELOW=512, KM_LINE_OUTPUT_ABOVE=1024 };
enum { KM_LINE_MARKS=KM_LINE_PROMPT|KM_LINE_OUTPUT|KM_LINE_SECOND_PROMPT|KM_LINE_COMMAND|KM_LINE_OUTPUT_END };
/* The columns of the OSC 133 marks, and the exit status of the command that ended. */
typedef struct { uint16_t prompt,command,output,output_end; uint8_t status; } KmLineMarks;

enum { KM_GRID_MAX=60000 };      /* most columns or rows; more is cut to this */
KmGrid *km_grid_new(unsigned cols, unsigned rows, unsigned history_limit);
void km_grid_free(KmGrid *);
KmGrid *km_grid_copy(const KmGrid *);
unsigned km_grid_cols(const KmGrid *);
unsigned km_grid_rows(const KmGrid *);
unsigned km_grid_history(const KmGrid *);        /* lines above the visible area */
unsigned km_grid_history_limit(const KmGrid *);
void km_grid_set_history_limit(KmGrid *, unsigned); /* drops lines over the limit */
/* A grid made with a limit of 0 keeps no history. This turns it off and on, for the
 * alternate screen. */
bool km_grid_keeps_history(const KmGrid *);
void km_grid_keep_history(KmGrid *, bool);
size_t km_grid_bytes(const KmGrid *);            /* memory in use, for #{history_bytes} */
/* How the history has moved, for a reader that keeps its place in it: lines added at the
 * bottom, dropped at the top, and how often everything was arranged anew. */
typedef struct { unsigned added,collected,generation; } KmGridCounters;
KmGridCounters km_grid_counters(const KmGrid *);
/* Brings a copy up to date with only what is new. since is from the time of the copy. False if they do not fit
 * together any more, because one was resized or cleared: copy again. */
bool km_grid_follow(KmGrid *copy, const KmGrid *from, KmGridCounters since);

void km_grid_get(const KmGrid *, unsigned x, unsigned row, KmCell *);
void km_grid_set(KmGrid *, unsigned x, unsigned row, const KmCell *);
void km_grid_set_padding(KmGrid *, unsigned x, unsigned row, int32_t bg);
/* Make a line at least this many cells long, as text of that length would. */
void km_grid_expand(KmGrid *, unsigned row, unsigned cells);
/* A run of printable ASCII in the style of one cell. */
void km_grid_set_ascii(KmGrid *, unsigned x, unsigned row, const KmCell *style, const char *, unsigned count);
/* Whether tmux would not store this cell because it looks like what is there. It does not
 * compare links and underline colours, which shows in what capture-pane prints. */
bool km_grid_set_is_skipped(const KmGrid *, unsigned x, unsigned row, const KmCell *);
unsigned km_grid_line_flags(const KmGrid *, unsigned row);
void km_grid_set_line_flags(KmGrid *, unsigned row, unsigned flags);
KmLineMarks km_grid_line_marks(const KmGrid *, unsigned row);
void km_grid_set_line_marks(KmGrid *, unsigned row, KmLineMarks);
int64_t km_grid_line_time(const KmGrid *, unsigned row); /* when it went into history, or 0 */
unsigned km_grid_line_cells(const KmGrid *, unsigned row);  /* stored cells */
unsigned km_grid_line_size(const KmGrid *, unsigned row);   /* the same with cells made ready but not written */
unsigned km_grid_line_length(const KmGrid *, unsigned row); /* without trailing blanks */
/* Counts every change to the row, so a reader can skip unchanged ones. No two different
 * lines of the server share a number, so it also tells when another line moved here. */
uint64_t km_grid_line_revision(const KmGrid *, unsigned row);

void km_grid_clear(KmGrid *, unsigned x, unsigned row, unsigned cols, unsigned rows, int32_t bg);
void km_grid_clear_history(KmGrid *);
void km_grid_clear_into_history(KmGrid *, int32_t bg); /* the visible area, as scroll-on-clear does */
void km_grid_scroll_history(KmGrid *, int32_t bg); /* push the top visible line into history */
/* Scroll visible rows top to bottom (counted from the visible area) up by one. */
void km_grid_scroll_region(KmGrid *, unsigned top, unsigned bottom, int32_t bg, bool keep_history);
/* Move rows or cells. What they leave behind is cleared, what they land on is gone. */
void km_grid_move_lines(KmGrid *, unsigned to, unsigned from, unsigned count, int32_t bg);
void km_grid_move_cells(KmGrid *, unsigned row, unsigned to, unsigned from, unsigned count, int32_t bg);
void km_grid_copy_lines(KmGrid *to, unsigned to_row, const KmGrid *from, unsigned from_row, unsigned count);

/* cx and row follow one position, and may be NULL. */
void km_grid_reflow(KmGrid *, unsigned cols, unsigned *cx, unsigned *row);
/* The same, and count more rows, in rising order, become the ones with the text that started there. */
void km_grid_reflow_rows(KmGrid *, unsigned cols, unsigned *cx, unsigned *row, unsigned *rows, size_t count);
void km_grid_set_cols(KmGrid *, unsigned cols);   /* leaves the lines as they are */
/* Without wrapping anything again. Fewer rows drop blank lines at the bottom, then move
 * lines into history. */
void km_grid_resize(KmGrid *, unsigned cols, unsigned rows);
/* The same for rows only, when there is a cursor on visible row cy: lines below it are
 * dropped first if eat_below. Returns the lines lost at the top because there is no history. */
unsigned km_grid_resize_rows(KmGrid *, unsigned rows, unsigned cy, bool eat_below);

/* Text of part of a row, as capture-pane prints it. last carries the style from the
 * previous call when escapes are wanted; start it with KM_CELL_DEFAULT. */
enum { KM_TEXT_ESCAPES=1,   /* SGR and OSC 8 (-e) */
       KM_TEXT_OCTAL=2,     /* print escapes as \ooo (-C) */
       KM_TEXT_TRIM=4,      /* drop trailing spaces (without -N and -J) */
       KM_TEXT_USED_ONLY=8, /* stop at the last stored cell (-T, -J), also with the next one */
       KM_TEXT_EMPTY_CELLS=16 }; /* include cells never written (without -T and -J) */
char *km_grid_text(const KmGrid *, const KmLinks *, unsigned x, unsigned row, unsigned cols,
                   unsigned flags, KmCell *last);
/* For searching: adds the text of the cells from x up to end. Cells never written are spaces, a tab is one tab
 * character. True if every cell gave one printable ASCII character, so that columns and bytes are the same. */
bool km_grid_add_text(const KmGrid *, unsigned x, unsigned row, unsigned end, KmBuf *);
/* Every line and cell in the format of capture-pane -R. */
char *km_grid_dump(const KmGrid *, const KmLinks *);
#endif
