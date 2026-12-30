/* SPDX-License-Identifier: MIT */
#ifndef KMUX_COPY_INTERNAL_H
#define KMUX_COPY_INTERNAL_H
#include "copy.h"
#include "image_screen.h"
#include "loop.h"
/* Shared by the copy_*.c files.
 *
 * The text is a screen with history. A line is a row of its grid, counted from the oldest one. The view starts
 * oy lines above the end of the history, and the cursor is at cx,cy in the view. Functions here only change
 * this state. Whoever was called from outside, a command, a timer or the mouse, calls copy_draw() at the end.
 *
 * The cursor can be in a row below the view, where nobody sees it: other-end, searches with emacs keys and moving in
 * a pane of less than four rows put it there, as in tmux. But it is never below the text, which copy_stay_inside()
 * takes care of. Many loops depend on that. */
typedef struct { unsigned x,line; } Place;
typedef enum { SELECT_CHAR, SELECT_WORD, SELECT_LINE } SelectBy;
typedef enum { MARKS_NONE, MARKS_READY, MARKS_STALE } Marks;
typedef enum { JUMP_NONE, JUMP_TO, JUMP_BACK_TO, JUMP_BEFORE, JUMP_BACK_AFTER } Jump;
typedef enum { NUMBERS_OFF, NUMBERS_DEFAULT, NUMBERS_ABSOLUTE, NUMBERS_RELATIVE, NUMBERS_HYBRID } Numbers;

typedef struct {
    KmPane *pane; bool view;     /* view mode */
    uint32_t source;             /* the pane the text comes from: another one for copy-mode -s */
    KmScreen *screen;            /* what is shown; also pane->mode_screen while this mode is on top */
    KmScreen *text; KmGridCounters since; /* of the source, when the text was copied */
    KmImages *images;           /* in it */
    KmVt *vt; bool written;      /* view mode: writes the text */
    unsigned oy,cx,cy;
    unsigned last_cx,last_length; /* the column that moving up and down tries to keep, and the length of the line it is from */
    unsigned repeat; bool vi;    /* send-keys -N; and mode-keys when the mode was opened */

    /* The selection. follows says which end goes with the cursor. */
    bool selected;               /* there is one, though it may be out of view */
    Place start,end; enum { FOLLOWS_NOTHING, FOLLOWS_END, FOLLOWS_START } follows;
    enum { LINES_NONE, LINES_DOWN, LINES_UP } lines; /* by lines with select-line, and in which direction */
    bool rectangle; SelectBy by; char *separators;   /* of words; NULL until a word was selected */
    Place origin,first_start,first_end;  /* by words and lines: where it began, and what was selected first */
    struct { bool hidden,rectangle; unsigned sx,sy,ex,ey,clip; } shown; /* the same in cells of the screen */

    /* The last search. marks has a number for each cell of the view: 0, or which match it is part of. */
    char *search; bool search_regex; enum { SEARCH_NONE, SEARCH_UP, SEARCH_DOWN } search_type;
    bool searched_down,search_all,timed_out; uint8_t *marks; Marks marks_state;
    int count; bool more;        /* number of matches, -1 if unknown; more: there are more than that */
    bool has_search_start; unsigned search_x,search_y,search_oy; /* incremental: where it began */

    Place mark; bool show_mark; Jump jump; KmCell jump_to;
    bool leave_at_end,hide_position,refreshing; int numbers; /* 0 off, 1 as the option says, 2 on in any case */
    enum { RECENTRE_TOP, RECENTRE_MIDDLE, RECENTRE_BOTTOM } recentre; unsigned recentre_line;
    KmTimer drag_timer,refresh_timer,draw_timer;
} Copy;

enum { COPY_TICK_MS=50, COPY_TIME_LIMIT_MS=10000 };

static inline const KmGrid *copy_grid(const Copy *c) { return c->text->grid; }
static inline unsigned copy_history(const Copy *c) { return km_grid_history(c->text->grid); }
static inline unsigned copy_top(const Copy *c) { return copy_history(c)-c->oy; }
static inline unsigned copy_line(const Copy *c) { return copy_top(c)+c->cy; } /* of the cursor */
static inline unsigned copy_length(const Copy *c, unsigned line) { return km_grid_line_length(c->text->grid,line); }
static inline bool copy_wrapped(const KmGrid *g, unsigned line) { return km_grid_line_flags(g,line)&KM_LINE_WRAPPED; }

/* copy.c */
Copy *copy_of(const KmPane *);                 /* NULL if the pane is not in one of the two modes */
bool copy_vi_keys(const Copy *);               /* mode-keys now */
void copy_refresh(Copy *);                     /* takes the text from the pane again */
bool copy_can_refresh(const Copy *);
void copy_set_refresh(Copy *, bool on);

/* copy_reader.c: a cursor that walks over a grid. Positions can be one past the end of a line. */
typedef struct { const KmGrid *grid; unsigned x,line; } Reader;
unsigned copy_line_limit(const KmGrid *, unsigned line); /* the last character, for vi keys */
unsigned copy_in_set(const KmGrid *, unsigned x, unsigned line, const char *set); /* 0, or columns up to its end */
unsigned reader_length(const Reader *);
bool reader_on_space(const Reader *);
void reader_right(Reader *, bool wrap, bool all, bool one_more);
void reader_left(Reader *, bool wrap);
void reader_start_of_line(Reader *, bool wrap);
void reader_end_of_line(Reader *, bool wrap, bool all);
void reader_next_word(Reader *, const char *separators);
void reader_next_word_end(Reader *, const char *separators);
void reader_previous_word(Reader *, const char *separators, bool already, bool stop_at_end);
bool reader_jump(Reader *, const KmCell *to);
bool reader_jump_back(Reader *, const KmCell *to);
void reader_indentation(Reader *);

/* copy_move.c */
unsigned copy_limit(const Copy *, unsigned line, bool one_more); /* the last column the cursor can have */
void copy_set_cursor(Copy *, unsigned x, unsigned y);
void copy_stay_inside(Copy *);                 /* after the view went down or the text changed */
void copy_go_to(Copy *, unsigned x, unsigned line, bool quiet);  /* scrolls if needed; quiet: leaves the marks */
void copy_go_line(Copy *, const char *number);
void copy_up(Copy *, bool scroll);
void copy_down(Copy *, bool scroll);
void copy_scroll_up(Copy *, unsigned lines);   /* towards the end of the text */
void copy_scroll_down(Copy *, unsigned lines);
void copy_page_up(Copy *, bool half);
bool copy_page_down(Copy *, bool half, bool leave); /* true if the mode shall end */
void copy_slide(Copy *, int64_t lines);        /* the scroll bar: moves the view by this much towards the start */
void copy_left(Copy *);
void copy_right(Copy *, bool all);
void copy_start_of_line(Copy *);
void copy_end_of_line(Copy *);
void copy_indentation(Copy *);
void copy_next_word(Copy *, const char *separators);
void copy_next_word_end(Copy *, const char *separators, bool no_reset);
void copy_previous_word(Copy *, const char *separators, bool already);
Place copy_word_end(const Copy *, const char *separators);
Place copy_word_start(const Copy *, const char *separators);
void copy_paragraph_up(Copy *);
void copy_paragraph_down(Copy *);
void copy_do_jump(Copy *, Jump);
void copy_prompt(Copy *, bool down, bool output);
void copy_bracket_back(Copy *);
bool copy_bracket_forward(Copy *);             /* false: do not repeat it */
void copy_to_mark(Copy *);

/* copy_select.c */
void copy_select_start(Copy *);
bool copy_select_set(Copy *, bool no_reset);   /* the selection follows the cursor. True if it is in view */
bool copy_select_update(Copy *, bool no_reset); /* the same if there is a selection */
void copy_select_update_view(Copy *);          /* after scrolling: keeps what is selected unless it follows */
void copy_select_clear(Copy *);
void copy_other_end(Copy *);
void copy_select_mode(Copy *, SelectBy, const char *separators);
void copy_select_word(Copy *, const char *separators);
void copy_select_line(Copy *);
void copy_set_rectangle(Copy *, bool);
bool copy_is_selected(const Copy *, unsigned x, unsigned y); /* cells of the screen */
/* The selected text, or without a selection the match under the cursor. False if there is none. */
bool copy_selection(Copy *, KmBuf *);
void copy_to_buffer(Copy *, const char *prefix, const KmBuf *, bool buffer, bool clipboard);
void copy_append(Copy *);

/* copy_search.c */
bool copy_search(Copy *, bool down, bool regex);
void copy_marks_scrolled(Copy *);              /* the view has moved: find the matches in it again, when needed */
void copy_marks_all(Copy *);                   /* now, in all of the text, and count them */
void copy_marks_clear(Copy *);
uint8_t *copy_marks(Copy *);                   /* NULL if there are none */
bool copy_match_around(Copy *, unsigned at, unsigned *start, unsigned *end); /* cells of the view with the same number */
bool copy_match_text(Copy *, KmBuf *);         /* the match under the cursor */

/* copy_draw.c */
void copy_draw(Copy *);
Numbers copy_numbers(const Copy *);
bool copy_numbers_absolute(const Copy *);
unsigned copy_numbers_width(const Copy *);
void copy_set_numbers(Copy *, bool on, bool force);
unsigned copy_to_screen_x(const Copy *, unsigned x);   /* line numbers are left of the text */
unsigned copy_from_screen_x(const Copy *, unsigned x);

/* copy_mouse.c */
void copy_mouse_move(const KmMouse *);         /* the cursor to where the mouse is */
void copy_drag_stop(Copy *);

/* copy_commands.c */
void copy_command(KmPane *, const KmScope *, KmArgs *, const KmMouse *);
#endif
