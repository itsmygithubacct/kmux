/* SPDX-License-Identifier: MIT */
#ifndef KMUX_FRAME_H
#define KMUX_FRAME_H
#include "cell.h"
#include "image.h"
#include "links.h"
#include "screen.h"

/* Everything one client should be showing. The compositor fills it from panes, borders
 * and the status line; the terminal writer sends only what differs from last time.
 * The other strings are borrowed and only have to live until km_tty_draw() returns. */
typedef struct {
    unsigned cols,rows;
    KmCell *cells,**row;     /* cols*rows, and where each row is in it. link is an index into links below, plus 1 */
    bool composed;           /* km_compose() wrote it, and nothing else since */
    /* Rows that are not marked are the same as when the frame was drawn last, but for what km_frame_scroll() did.
     * km_tty_draw() clears the marks. Whoever writes cells sets them. */
    bool *changed;
    /* Row y ran over into row y+1 at the full width of the terminal. The writer lets the terminal
     * wrap there by itself, so that selecting text in it joins the two rows. */
    bool *wrapped;
    bool *kept;              /* leave row y of the terminal as it is, whatever the cells say. For frozen panes */
    struct { char *uri,*id; } *links; size_t link_count; /* its own copies */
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
    bool moved;              /* km_frame_scroll() did it: the rows moved in the frame as well */
} KmFrame;
KmFrame *km_frame_new(unsigned cols, unsigned rows);
void km_frame_resize(KmFrame *, unsigned cols, unsigned rows); /* clears */
void km_frame_clear(KmFrame *);                                /* everything but the size */
void km_frame_free(KmFrame *);
KmFrameImage *km_frame_add_image(KmFrame *);
void km_frame_clear_links(KmFrame *);
void km_frame_change_all(KmFrame *);                           /* marks every row */
/* Moves rows up and sets the hint above. The lines that come free are marked and have old cells. */
void km_frame_scroll(KmFrame *, unsigned top, unsigned bottom, unsigned lines);
uint32_t km_frame_link(KmFrame *, const char *uri, const char *id); /* a value for KmCell.link */
void km_rotate_rows(KmCell **row, unsigned count, unsigned by); /* the first ones go to the end; by<count */
static inline KmCell *km_frame_cell(KmFrame *f, unsigned x, unsigned y) { return &f->row[y][x]; }
#endif
