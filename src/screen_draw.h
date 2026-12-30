/* SPDX-License-Identifier: MIT */
#ifndef KMUX_SCREEN_DRAW_H
#define KMUX_SCREEN_DRAW_H
#include "screen.h"
/* What control sequences do to a screen. The parser calls these; they behave like the
 * functions of the same purpose in tmux's screen-write.c. A count of 0 means 1. Coordinates
 * are in the visible area. bg is the colour of cells that become empty. */
void km_draw_set_cursor(KmScreen *, int64_t cx, int64_t cy);   /* -1 keeps one */
void km_draw_move(KmScreen *, int64_t cx, int64_t cy, bool origin); /* CUP: obeys origin mode */
void km_draw_up(KmScreen *, unsigned);
void km_draw_down(KmScreen *, unsigned);
void km_draw_right(KmScreen *, unsigned);
void km_draw_left(KmScreen *, unsigned);
void km_draw_backspace(KmScreen *);

void km_draw_cell(KmScreen *, const KmCell *);  /* wraps, inserts, combines */
/* more is how much text is known to follow. tmux grows a line for all of it at once. */
void km_draw_text(KmScreen *, const KmCell *style, const char *ascii, size_t, size_t more);
void km_draw_line_feed(KmScreen *, bool wrapped, int32_t bg);
void km_draw_reverse_index(KmScreen *, int32_t bg);
void km_draw_scroll_up(KmScreen *, unsigned, int32_t bg);
void km_draw_scroll_down(KmScreen *, unsigned, int32_t bg);
void km_draw_region(KmScreen *, unsigned top, unsigned bottom); /* DECSTBM */

void km_draw_insert_cells(KmScreen *, unsigned, int32_t bg);
void km_draw_delete_cells(KmScreen *, unsigned, int32_t bg);
void km_draw_erase_cells(KmScreen *, unsigned, int32_t bg);
void km_draw_insert_lines(KmScreen *, unsigned, int32_t bg);
void km_draw_delete_lines(KmScreen *, unsigned, int32_t bg);
void km_draw_erase_line(KmScreen *, int32_t bg);
void km_draw_erase_line_after(KmScreen *, int32_t bg);
void km_draw_erase_line_before(KmScreen *, int32_t bg);
/* With into_history (scroll-on-clear) the lines are kept there if the screen has any. */
void km_draw_erase_screen(KmScreen *, int32_t bg, bool into_history);
void km_draw_erase_screen_after(KmScreen *, int32_t bg, bool into_history);
void km_draw_erase_screen_before(KmScreen *, int32_t bg);
void km_draw_alignment_test(KmScreen *);        /* DECALN */
void km_draw_reset(KmScreen *, bool into_history); /* RIS */
#endif
