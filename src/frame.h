/* SPDX-License-Identifier: MIT */
#ifndef KMUX_FRAME_H
#define KMUX_FRAME_H
#include "cell.h"
#include "links.h"
#include "screen.h"

/* Everything one client should be showing. The compositor fills it from panes, borders
 * and the status line; the terminal writer sends only what differs from last time. */
typedef struct {
    unsigned cols,rows;
    KmCell *cells;           /* cols*rows. link is an index into links below, plus 1 */
    struct { const char *uri,*id; } *links; size_t link_count;
    unsigned cx,cy;
    bool cursor_visible;
    KmCursorStyle cursor_style; bool cursor_blinking; int32_t cursor_colour;
    uint32_t mode;           /* mouse, keypad, paste, focus and extended key modes to turn on */
    const char *title;       /* NULL leaves the terminal's title alone */
    const char *path;
    KmProgress progress; unsigned progress_value;
    /* Rows [scroll_top,scroll_bottom] moved up by scroll_lines since the last frame. Only a
     * hint to save bytes; the result must be the same if it is wrong or ignored. */
    unsigned scroll_top,scroll_bottom,scroll_lines;
} KmFrame;
KmFrame *km_frame_new(unsigned cols, unsigned rows);
void km_frame_resize(KmFrame *, unsigned cols, unsigned rows); /* clears */
void km_frame_free(KmFrame *);
static inline KmCell *km_frame_cell(KmFrame *f, unsigned x, unsigned y) { return &f->cells[(size_t)y*f->cols+x]; }
#endif
