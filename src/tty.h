/* SPDX-License-Identifier: MIT */
#ifndef KMUX_TTY_H
#define KMUX_TTY_H
#include "frame.h"
#include "keys.h"

/* A client's real terminal: what it can do, what it shows, and what its user types.
 * It does no I/O of its own. Bytes to send are added to the output buffer it was given,
 * and bytes that arrive are passed to km_tty_input(). */
typedef struct KmTty KmTty;
/* Any of these may be NULL. They may stop or free the KmTty. */
typedef struct {
    /* Also FocusIn and FocusOut, and PasteStart and PasteEnd around the calls to paste. */
    void (*key)(void *data, KmKey, const KmMouse *);
    /* Pasted text between the bracketed paste marks, in one or more pieces, or typed faster than a
     * person (assume_paste_ms). If NULL, all of it arrives as keys. */
    void (*paste)(void *data, const void *, size_t);
    void (*size)(void *data, unsigned cell_width, unsigned cell_height); /* reply in pixels */
    void (*colours)(void *data, int32_t fg, int32_t bg);       /* OSC 10 and 11 replies, or KM_COLOUR_NONE */
    void (*palette)(void *data, unsigned index, int32_t colour); /* OSC 4 reply */
    void (*theme)(void *data, bool dark);
    void (*clipboard)(void *data, char target, const void *, size_t); /* OSC 52 reply; target may be 0 */
    void (*features)(void *data);                              /* replies added a feature: draw again */
} KmTtyHost;
typedef struct {
    const char *term;               /* TERM of the client */
    const char *const *capabilities;/* "name=value" from terminfo, read by the client process; ends with NULL */
    const char *features;           /* -T, comma separated; may be NULL */
    const char *colorterm;          /* COLORTERM of the client; may be NULL */
    /* The options of these names, "pattern:item:item" each. End with NULL; may be NULL. */
    const char *const *terminal_features,*const *terminal_overrides;
    bool utf8;
    unsigned escape_time_ms;
} KmTtyConfig;
/* Options that may change at any time. The defaults are tmux's. */
typedef struct {
    unsigned escape_time_ms;
    unsigned assume_paste_ms;       /* 0 is off. Not used if the terminal has bracketed paste */
    uint8_t erase;                  /* the terminal's VERASE character, which is Backspace; 0 for none */
    bool clear_on_attach;           /* use the alternate screen */
    bool standout_italics;          /* default-terminal is screen or screen-*, which has no italics */
} KmTtyOptions;

/* NULL and *error (caller frees) if the terminal cannot be used, with tmux's message. */
KmTty *km_tty_new(const KmTtyConfig *, const KmTtyHost *, void *data, KmBuf *out, char **error);
void km_tty_free(KmTty *);
KmTtyOptions *km_tty_options(KmTty *);
void km_tty_start(KmTty *);         /* alternate screen, modes, and questions to the terminal */
void km_tty_stop(KmTty *);          /* put everything back, for detach, suspend and exit */
void km_tty_resize(KmTty *, unsigned cols, unsigned rows);
void km_tty_draw(KmTty *, KmFrame *);              /* clears the marks of changed rows */
void km_tty_invalidate(KmTty *);    /* the next draw repaints everything */
/* Images. A large one is sent in pieces, with other output in between: while km_tty_sending() call km_tty_send() when
 * the last piece has gone. It returns true if the next draw has something new to show. */
void km_tty_cell_size(KmTty *, unsigned width, unsigned height); /* pixels, 0 if unknown */
unsigned km_tty_shows(const KmTty *); /* KM_SHOWS_* of compose.h */
bool km_tty_sending(const KmTty *);
bool km_tty_send(KmTty *);
void km_tty_forget_images(KmTty *); /* sends them again, for refresh-client */
void km_tty_input(KmTty *, const void *, size_t);
void km_tty_bell(KmTty *);
void km_tty_clipboard(KmTty *, const char *targets, const void *, size_t);
void km_tty_raw(KmTty *, const void *, size_t); /* passthrough; the next draw restores the cursor */
/* Questions. The answers arrive through the host. */
void km_tty_ask_size(KmTty *);      /* if the client does not know its pixel size */
void km_tty_ask_colours(KmTty *, bool now); /* again; at most every 30 seconds unless now */
void km_tty_ask_palette(KmTty *, unsigned index);
void km_tty_ask_clipboard(KmTty *);
/* For options and formats: user keys, terminal-overrides, terminal-features. */
void km_tty_user_key(KmTty *, unsigned index, const char *sequence); /* NULL removes */
void km_tty_apply(KmTty *, const char *override);   /* one "name=value", "name" or "name@"; a : in it is just a colon */
void km_tty_add_features(KmTty *, const char *features); /* comma separated; "name@" turns one off for good */
char *km_tty_feature_names(const KmTty *);          /* for #{client_termfeatures} */
/* Reads an answer to OSC 10 or 11, for control clients that pass one on. What it does not say stays. */
bool km_tty_read_colours(const char *, int32_t *fg, int32_t *bg);
bool km_tty_has_feature(const KmTty *, const char *name);    /* for #{I/f:name} */
bool km_tty_has_capability(const KmTty *, const char *name); /* for #{I/c:name} */
char *km_tty_describe(const KmTty *, unsigned index); /* a line of show-messages -T; NULL after the last */
enum { KM_TTY_BAD_CLIPBOARD=0x80 };                    /* its Ms was of no use and is gone */
unsigned km_tty_flags(const KmTty *);                 /* there too, with the numbers of tmux: TERM_* */
unsigned km_tty_colours(const KmTty *);
bool km_tty_erases_colour(const KmTty *);            /* erased cells get the background colour */
bool km_tty_utf8(const KmTty *);                    /* from the client, or the utf8 feature */
const char *km_acs_utf8(uint8_t letter);           /* a letter with KM_ATTR_CHARSET as text; NULL if there is none */
const char *km_tty_type(const KmTty *);             /* what the terminal said it is, "" if nothing */

/* The client process reads terminfo itself, since only it is sure to see the user's files.
 * Looks in TERMINFO, ~/.terminfo, TERMINFO_DIRS and the usual system folders. No library.
 * -1 and *error if the entry is missing. */
int km_terminfo_read(const char *term, KmStrings *capabilities, char **error);
/* Expand a parameterised string (tparm). Returns bytes added. Strings: 0 if not all of them are used. */
size_t km_terminfo_expand(KmBuf *out, const char *format, const int *params, unsigned count);
size_t km_terminfo_expand_strings(KmBuf *out, const char *format, const char *const *params, unsigned count);
#endif
