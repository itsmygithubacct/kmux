/* SPDX-License-Identifier: MIT */
#ifndef KMUX_FRAME_H
#define KMUX_FRAME_H
#include "cell.h"
#include "image.h"
#include "links.h"
#include "screen.h"

/* Everything one client should be showing. The compositor fills it from panes, borders
 * and the status line; the terminal writer sends only what differs from last time.
 * Strings are borrowed and only have to live until km_tty_draw() returns. */
typedef struct {
    unsigned cols,rows;
    KmCell *cells;           /* cols*rows. link is an index into links below, plus 1 */
    /* Row y ran over into row y+1 at the full width of the terminal. The writer lets the terminal
     * wrap there by itself, so that selecting text in it joins the two rows. */
    bool *wrapped;
    bool *kept;              /* leave row y of the terminal as it is, whatever the cells say. For frozen panes */
    struct { const char *uri,*id; } *links; size_t link_count;
    KmFrameImage *images; size_t image_count,image_capacity;
    unsigned cx,cy;
    bool cursor_visible;
    KmCursorStyle cursor_style; bool cursor_blinking; int32_t cursor_colour;
    /* KM_MODE_* to turn on in the terminal: mouse, FOCUSON, KEYS_EXTENDED and CURSOR_VERY_VISIBLE.
     * Bracketed paste and the application keypad are always on, as in tmux. */
    uint32_t mode;
    const char *title;       /* NULL leaves the terminal's title alone */
    const char *path;
    bool together;           /* a program says that this is one update: let the terminal show it at once */
    KmProgress progress; unsigned progress_value;
    /* Rows [scroll_top,scroll_bottom] moved up by scroll_lines since the last frame. Only a
     * hint to save bytes; the result must be the same if it is wrong or ignored. */
    unsigned scroll_top,scroll_bottom,scroll_lines;
} KmFrame;
KmFrame *km_frame_new(unsigned cols, unsigned rows);
void km_frame_resize(KmFrame *, unsigned cols, unsigned rows); /* clears */
void km_frame_clear(KmFrame *);                                /* everything but the size */
void km_frame_free(KmFrame *);
KmFrameImage *km_frame_add_image(KmFrame *);
uint32_t km_frame_link(KmFrame *, const char *uri, const char *id); /* a value for KmCell.link */
static inline KmCell *km_frame_cell(KmFrame *f, unsigned x, unsigned y) { return &f->cells[(size_t)y*f->cols+x]; }
#endif
