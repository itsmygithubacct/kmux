/* SPDX-License-Identifier: MIT */
#ifndef KMUX_SCREEN_H
#define KMUX_SCREEN_H
#include "base.h"
#include "cell.h"
#include "grid.h"

/* What one program sees: a grid, a cursor, modes, titles. The parser in vt.h writes to
 * it, the compositor reads it. Copy mode and menus draw into screens of their own. */

enum { KM_MODE_CURSOR=1, KM_MODE_INSERT=2, KM_MODE_KCURSOR=4, KM_MODE_KKEYPAD=8,
       KM_MODE_WRAP=0x10, KM_MODE_MOUSE_STANDARD=0x20, KM_MODE_MOUSE_BUTTON=0x40,
       KM_MODE_CURSOR_BLINKING=0x80, KM_MODE_MOUSE_UTF8=0x100, KM_MODE_MOUSE_SGR=0x200,
       KM_MODE_BRACKETPASTE=0x400, KM_MODE_FOCUSON=0x800, KM_MODE_MOUSE_ALL=0x1000,
       KM_MODE_ORIGIN=0x2000, KM_MODE_CRLF=0x4000, KM_MODE_KEYS_EXTENDED=0x8000,
       KM_MODE_CURSOR_VERY_VISIBLE=0x10000, KM_MODE_CURSOR_BLINKING_SET=0x20000,
       KM_MODE_KEYS_EXTENDED_2=0x40000, KM_MODE_THEME_UPDATES=0x80000, KM_MODE_SYNC=0x100000 };
#define KM_MODES_MOUSE (KM_MODE_MOUSE_STANDARD|KM_MODE_MOUSE_BUTTON|KM_MODE_MOUSE_ALL)

typedef enum { KM_CURSOR_DEFAULT, KM_CURSOR_BLOCK, KM_CURSOR_UNDERLINE, KM_CURSOR_BAR } KmCursorStyle;
typedef enum { KM_PROGRESS_HIDDEN, KM_PROGRESS_NORMAL, KM_PROGRESS_ERROR,
               KM_PROGRESS_INDETERMINATE, KM_PROGRESS_PAUSED } KmProgress;

typedef struct KmScreen {
    KmGrid *grid;             /* history and visible lines of the current screen */
    unsigned cols,rows;
    unsigned cx,cy;           /* cx==cols while a wrap is pending */
    unsigned top,bottom;      /* scroll region, inclusive */
    uint32_t mode;            /* KM_MODE_* */
    KmCursorStyle cursor_style; int32_t cursor_colour; /* KM_COLOUR_NONE when unset */
    char *title,*path;        /* never NULL */
    KmStrings title_stack;
    KmGrid *saved_grid;       /* the main screen while the alternate one is shown, else NULL */
    unsigned saved_cx,saved_cy; KmCell saved_cell; bool saved_history;
    uint64_t *tabs;           /* bit set */
    KmLinks *links;
    struct KmImages *images,*saved_images; /* image_screen.h; NULL for none. saved: of the main screen */
    KmProgress progress; unsigned progress_value;
    /* Changes for the compositor and for monitors. Readers compare, writers only add. */
    uint64_t revision;
} KmScreen;

KmScreen *km_screen_new(unsigned cols, unsigned rows, unsigned history_limit);
void km_screen_free(KmScreen *);
void km_screen_reset(KmScreen *);
/* reflow wraps long lines again at the new width (tmux does this only for the main
 * screen). The cursor stays on the same character. */
void km_screen_resize(KmScreen *, unsigned cols, unsigned rows, bool reflow);
bool km_screen_set_title(KmScreen *, const char *); /* false if it is not valid UTF-8 */
bool km_screen_set_path(KmScreen *, const char *);  /* the same */
void km_screen_push_title(KmScreen *);         /* keeps the last ten */
bool km_screen_pop_title(KmScreen *);          /* false if there is none */
void km_screen_set_progress(KmScreen *, KmProgress, int value); /* -1 keeps the value */
void km_screen_set_cursor_style(KmScreen *, int style); /* 0 to 6 as in DECSCUSR */
void km_screen_reset_tabs(KmScreen *);         /* every eight columns */
void km_screen_set_tab(KmScreen *, unsigned x, bool);
bool km_screen_has_tab(const KmScreen *, unsigned x);
/* The alternate screen of full-screen programs. The main screen's visible lines are put
 * aside; history stays where it is and does not grow. cursor saves and restores that, too,
 * with the cell style. Both return false if nothing changed. */
bool km_screen_enter_alternate(KmScreen *, const KmCell *style, bool cursor);
bool km_screen_leave_alternate(KmScreen *, KmCell *style, bool cursor);

/* Drawing for code that is not a terminal program: status line, menus, copy mode. */
void km_screen_move(KmScreen *, int cx, int cy);       /* -1 keeps a coordinate */
void km_screen_put_cell(KmScreen *, const KmCell *);   /* at the cursor, with wrapping */
void km_screen_put_text(KmScreen *, const KmCell *style, const char *utf8, int max_width);
void km_screen_clear(KmScreen *, unsigned x, unsigned y, unsigned cols, unsigned rows, int32_t bg);
void km_screen_scroll(KmScreen *, unsigned lines, int32_t bg);
#endif
