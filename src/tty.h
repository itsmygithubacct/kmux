/* SPDX-License-Identifier: MIT */
#ifndef KMUX_TTY_H
#define KMUX_TTY_H
#include "frame.h"
#include "keys.h"

/* A client's real terminal: what it can do, what it shows, and what its user types.
 * It does no I/O of its own. Bytes to send are added to the output buffer it was given,
 * and bytes that arrive are passed to km_tty_input(). */
typedef struct KmTty KmTty;
typedef struct {
    void (*key)(void *data, KmKey, const KmMouse *);
    /* Pasted text between the bracketed paste marks, or typed faster than a person. */
    void (*paste)(void *data, const void *, size_t);
    void (*size)(void *data, unsigned cell_width, unsigned cell_height); /* reply in pixels */
    void (*colours)(void *data, int32_t fg, int32_t bg);       /* OSC 10 and 11 replies */
    void (*theme)(void *data, bool dark);
    void (*clipboard)(void *data, char target, const void *, size_t); /* OSC 52 reply */
    void (*features)(void *data);                              /* replies added a feature */
} KmTtyHost;
typedef struct {
    const char *term;               /* TERM of the client */
    const char *const *capabilities;/* "name=value" from terminfo, read by the client process */
    const char *features;           /* -T, comma separated; may be NULL */
    bool utf8;
    unsigned escape_time_ms;
} KmTtyConfig;

/* NULL and *error (caller frees) if the terminal cannot be used, with tmux's message. */
KmTty *km_tty_new(const KmTtyConfig *, const KmTtyHost *, void *data, KmBuf *out, char **error);
void km_tty_free(KmTty *);
void km_tty_start(KmTty *);         /* alternate screen, modes, and questions to the terminal */
void km_tty_stop(KmTty *);          /* put everything back, for detach, suspend and exit */
void km_tty_resize(KmTty *, unsigned cols, unsigned rows);
void km_tty_draw(KmTty *, const KmFrame *);
void km_tty_invalidate(KmTty *);    /* the next draw repaints everything */
void km_tty_input(KmTty *, const void *, size_t);
void km_tty_bell(KmTty *);
void km_tty_clipboard(KmTty *, const char *targets, const void *, size_t);
void km_tty_clipboard_query(KmTty *);  /* asks what is in it; the answer goes to the host */
void km_tty_raw(KmTty *, const void *, size_t); /* passthrough; the next draw restores the cursor */
/* For options and formats: user keys, terminal-overrides, terminal-features. */
void km_tty_user_key(KmTty *, unsigned index, const char *sequence); /* NULL removes */
void km_tty_apply(KmTty *, const char *override);   /* "name=value", "name" or "name@" */
void km_tty_add_features(KmTty *, const char *features);
char *km_tty_feature_names(const KmTty *);          /* for #{client_termfeatures} */
unsigned km_tty_colours(const KmTty *);
const char *km_tty_type(const KmTty *);             /* what the terminal said it is */

/* The client process reads terminfo itself, since only it is sure to see the user's files.
 * Looks in TERMINFO, ~/.terminfo, TERMINFO_DIRS and the usual system folders. No library.
 * -1 and *error if the entry is missing. */
int km_terminfo_read(const char *term, KmStrings *capabilities, char **error);
/* Expand a parameterised string (tparm). Returns bytes added. */
size_t km_terminfo_expand(KmBuf *out, const char *format, const int *params, unsigned count);
size_t km_terminfo_expand_strings(KmBuf *out, const char *format, const char *const *params, unsigned count);
#endif
