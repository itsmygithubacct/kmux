/* SPDX-License-Identifier: MIT */
#ifndef KMUX_TTY_INTERNAL_H
#define KMUX_TTY_INTERNAL_H
/* Shared by the tty_*.c files only. */
#include "loop.h"
#include "tty.h"
#include "tty_codes.h"

#define KM_TTY_UNKNOWN UINT32_MAX /* a cursor position that has to be set */
enum { KM_TTY_BLANK_ANY=0xff };   /* KmCell.size of a cell whose content is not known */

typedef struct { KmTtyCodeType type; int number; char *string; } KmTtyValue;
typedef struct { char *sequence; size_t length; KmKey key; } KmTtyKey;
typedef struct { char *uri,*id; uint32_t hash,next; } KmTtyLink; /* next: 1-based chain of one bucket */

struct KmTty {
    KmTtyHost host; void *data; KmBuf *out; KmTtyOptions options;
    char *term,*type;
    bool started,utf8; int busy; bool freed;

    /* What the terminal can do. */
    KmTtyValue values[KM_TTYC_COUNT];
    uint32_t features,disabled,applied; /* bits in the order of the feature table */
    KmStrings overrides;                /* the ones that match term, without the pattern */
    bool vt100,rgb,palette_256,bad_clipboard /* its Ms was of no use */;
    char acs[128];                      /* letter to send in the alternate character set, 0 for none */

    /* What the terminal shows. Cells are in the form km_tty_resolve() makes. */
    unsigned cols,rows; KmCell *shown_cells,*wanted_cells,**shown,**wanted; /* the cells, and where the rows are in them */
    /* From this column on the row has only plain blanks. The place of the cells in the array is the number here. For
     * shown it may be too large. */
    unsigned *shown_ends,*wanted_ends;
    bool *stale,*matches;               /* shown may differ from wanted in this row; will do so after the scroll of the frame */
    bool resolve_all;                   /* wanted is not the last frame */
    uint8_t *joined; uint32_t *hashes;  /* row went on in the next one; space for finding scrolled rows */
    bool lost;                          /* nothing is known about the screen */
    uint32_t cx,cy;                     /* cx==cols while a wrap is pending */
    KmCell pen; bool pen_known;
    KmTtyLink *links; uint32_t link_count,link_capacity,*link_buckets,link_bucket_count; size_t link_bytes;
    uint32_t *link_map; size_t link_map_size; /* from numbers of the frame being drawn */
    KmBuf scratch;

    /* Modes that were sent. */
    uint32_t mode; bool focus_on,extended_on,paste_on;
    bool cursor_shown,cursor_blinks,cursor_bright; KmCursorStyle cursor_style; int32_t cursor_colour;
    char *title,*path; KmProgress progress; unsigned progress_value;

    /* Input. */
    KmBuf in; KmTtyKey *keys; size_t key_count; bool keys_changed; KmStrings user_keys; /* "" where not set */
    bool waiting; KmTimer key_timer;    /* for the rest of a sequence */
    bool pasting,assume_paste; uint64_t last_key_ms; size_t scanned;
    unsigned last_x,last_y,last_button;

    /* Questions. */
    bool have_da,have_da2,have_xda,have_sync,wait_fg,wait_bg,wait_size,wait_clipboard; unsigned wait_palette;
    KmTimer question_timer,clipboard_timer; uint64_t asked_ms;
    int32_t fg,bg;
    struct KmTtyImages *images; unsigned cell_width,cell_height;
};

/* tty.c */
static inline bool km_tty_has(const KmTty *t, KmTtyCode c) { return t->values[c].type!=KM_TTY_NONE; }
static inline const char *km_tty_string(const KmTty *t, KmTtyCode c) { return t->values[c].string?t->values[c].string:""; }
static inline int km_tty_number(const KmTty *t, KmTtyCode c) { return t->values[c].type==KM_TTY_NONE?0:t->values[c].number; }
void km_tty_put(KmTty *, KmTtyCode);
void km_tty_put_n(KmTty *, KmTtyCode, const int *params, unsigned count);
void km_tty_put_strings(KmTty *, KmTtyCode, const char *a, const char *b);
#define km_tty_put_1(t,code,a) km_tty_put_n(t,code,(int[]){(int)(a)},1)
#define km_tty_put_2(t,code,a,b) km_tty_put_n(t,code,(int[]){(int)(a),(int)(b)},2)
void km_tty_features_changed(KmTty *);  /* turn on what became possible and tell the host */
/* Around calls to the host, which may free the terminal. False if it did. */
void km_tty_enter(KmTty *);
bool km_tty_leave(KmTty *);
void km_tty_update_modes(KmTty *, const KmFrame *); /* all but the cursor */
bool km_tty_cursor_differs(const KmTty *, const KmFrame *);
void km_tty_update_cursor(KmTty *, const KmFrame *);
void km_tty_hide_cursor(KmTty *);
/* tty_features.c */
void km_tty_load(KmTty *, const char *const *capabilities);
void km_tty_free_values(KmTty *);
bool km_tty_enable_features(KmTty *, const char *list, char separator); /* false if nothing new */
bool km_tty_apply_features(KmTty *);    /* sets the capabilities of new features; true if any */
void km_tty_apply_overrides(KmTty *);
bool km_tty_set_up_features(KmTty *, const KmTtyConfig *, char **error);
void km_tty_identify(KmTty *, const char *program); /* features of a known terminal */
/* tty_acs.c */
bool km_tty_acs_needed(const KmTty *);
int km_acs_letter(const char *utf8, size_t);    /* -1 if there is none */
/* tty_style.c */
void km_tty_resolve(KmTty *, const KmCell *, KmCell *out); /* as this terminal can show it; keeps link */
void km_tty_set_pen(KmTty *, const KmCell *);
void km_tty_reset_pen(KmTty *);
/* tty_draw.c */
void km_tty_free_links(KmTty *);
void km_tty_move(KmTty *, unsigned x, unsigned y);
void km_tty_mark(KmTty *, unsigned x, unsigned y, unsigned cols, unsigned rows); /* not known any more */
/* tty_images.c. Around the text of a frame: begin decides what to show, and end shows it. */
bool km_tty_images_begin(KmTty *, const KmFrame *); /* true if anything changes */
bool km_tty_images_in_text(const KmTty *);      /* Sixel images are there: rows must not be moved */
void km_tty_images_wrote(KmTty *, unsigned y);  /* text went to this row */
void km_tty_images_end(KmTty *);
void km_tty_images_moved(KmTty *, unsigned top, unsigned bottom); /* the terminal has scrolled these rows */
void km_tty_images_unknown(KmTty *);            /* places are lost, but not the data */
void km_tty_images_stop(KmTty *);               /* removes ours from the terminal */
void km_tty_images_free(KmTty *);
/* The colours that name the image of a placeholder in this terminal. False if it cannot show it now. */
bool km_tty_holder(const KmTty *, unsigned number, int32_t *image, int32_t *place);
void km_tty_images_ask(KmTty *);
int km_tty_images_reply(KmTty *, const char *, size_t, size_t *size); /* like km_tty_reply() */
/* tty_input.c */
void km_tty_build_keys(KmTty *);
void km_tty_free_input(KmTty *);
void km_tty_stop_input(KmTty *);
/* tty_replies.c: 0 used size bytes, 1 more bytes are needed, -1 it is something else. */
int km_tty_reply(KmTty *, const char *, size_t, size_t *size);
int km_tty_reply_size(KmTty *, const char *, size_t, size_t *size);
int km_tty_match(const char *, size_t, const char *prefix);
#endif
