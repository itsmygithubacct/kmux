/* SPDX-License-Identifier: MIT */
#ifndef KMUX_COPY_H
#define KMUX_COPY_H
#include "mode.h"
/* Copy mode, to look at the text of a pane, search in it and copy from it; and view mode, the same for what
 * commands print. Both work on a text of their own, so the program can go on. docs/copy.md describes the files. */
extern const KmMode km_copy_mode,km_view_mode;

/* For the copy-mode command. They do nothing if the pane is in another mode. */
void km_copy_line_numbers(KmPane *, bool on);
void km_copy_page_up(KmPane *, bool half);
void km_copy_page_down(KmPane *, bool half, bool leave);   /* leave: end the mode at the end of the text */
void km_copy_start_drag(KmClient *, const KmMouse *);      /* a selection that follows the mouse */
/* Moves the text so that the slider of the scroll bar is under the mouse of this client. */
void km_copy_scroll_to_mouse(KmPane *, KmClient *, const KmMouse *, bool leave);

/* What is at a place in the pane, for #{mouse_word} and so on. NULL if there is nothing. */
char *km_copy_word_at(KmPane *, unsigned x, unsigned y);
char *km_copy_line_at(KmPane *, unsigned y);
const KmScreen *km_copy_screen(const KmPane *); /* what is drawn; NULL if the pane is not in one of the two */
#endif
