/* SPDX-License-Identifier: MIT */
#ifndef KMUX_FORMAT_H
#define KMUX_FORMAT_H
#include "types.h"
#include "base.h"

/* The #{...} language. This module knows the syntax and every modifier, options and environments.
 * What a variable means comes from the host, which knows the server's objects. A name is looked
 * for among the options first, then the host's variables, the format's own and the environment. */
typedef struct KmFormat KmFormat;
typedef struct {
    const char *command;     /* as it is written; with kind and client this names the job */
    const char *expanded;    /* what to run; run it again if this has changed */
    char kind;               /* 'P' or 'W' if each pane or window of the scope has its own, else 0 */
    KmClient *client;        /* who asks, for the directory */
    bool now;                /* run it even if it has run in this second */
    bool status;             /* redraw the status line when it is done */
} KmFormatJob;
/* Any of these may be NULL. Strings are freed by the caller. */
typedef struct {
    /* NULL if there is no such variable. Times are given as decimal seconds and *is_time set, so that
     * #{t:x} and #{T:x} can print them. */
    char *(*variable)(const KmScope *, const char *name, bool *is_time);
    /* True for a variable that has no value now, such as pane_id without a pane. It then hides an
     * environment variable with this name. */
    bool (*known)(const char *name);
    /* 'v' server, 'S' global session, 'W' global window options; 's', 'w', 'p' those of the scope. */
    KmOptions *(*options)(const KmScope *, char kind);
    /* 'g' global, 's' of the scope's session, 'c' of its client. */
    KmEnviron *(*environment)(const KmScope *, char kind);
    /* #{S:}, #{W:}, #{P:} and #{L:}: call each for every item, in the order asked for.
     * flags are the letters after the loop name, as in #{W/r:}. active: the session of the scope's
     * client, the current window or the active pane. */
    void (*loop)(const KmScope *, char kind, const char *flags,
                 void (*each)(void *data, const KmScope *, bool active), void *data);
    char *(*job)(const KmScope *, const KmFormatJob *); /* #(command): the last line it has printed */
    bool (*name_exists)(const KmScope *, char kind, const char *name); /* #{N/w:} and #{N/s:} */
    unsigned (*search)(const KmScope *, const char *text, bool regex, bool ignore_case); /* #{C:}, a line or 0 */
    /* #{I/c:}, #{I/f:}: does the client's terminal have this capability or feature? */
    bool (*terminal)(const KmScope *, char kind, const char *name);
    bool (*attached)(const KmScope *);                  /* the client has a terminal, for all of #{I:} */
    int32_t (*client_colour)(const KmScope *, int32_t); /* #{c/f:}: the nearest one that the client can show; NULL: any */
    void (*animate)(KmClient *);                        /* redraw the status line in 100 ms, for #{A:} */
} KmFormatHost;
void km_format_host(const KmFormatHost *);

enum { KM_FORMAT_STATUS=1,   /* for the status line: #{A:} works, jobs redraw it */
       KM_FORMAT_NOW=2,      /* run jobs again */
       KM_FORMAT_NO_JOBS=4 };
KmFormat *km_format_new(const KmScope *); /* the client in the scope is also who asks */
void km_format_free(KmFormat *);
void km_format_set_flags(KmFormat *, unsigned flags); /* added to what is set */
void km_format_no_jobs(KmFormat *);
void km_format_set_kind(KmFormat *, char kind);       /* see KmFormatJob */
void km_format_set_client(KmFormat *, KmClient *);    /* who asks, if it is not the client in the scope */
void km_format_set_buffer(KmFormat *, const struct KmBuffer *); /* the one buffer_name and the like are about */
/* Extra variables for one use, such as hook_pane or buffer_name. Loops inside do not have them. */
void km_format_add(KmFormat *, const char *name, const char *value, ...) KM_PRINTF(3,4);
/* A format that is only asked for one variable: from now on others are not added. The name has to stay. */
void km_format_only(KmFormat *, const char *name);
bool km_format_wants(const KmFormat *, const char *name); /* so what takes long need not be worked out */
const char *km_format_added(const KmFormat *, const char *name); /* the text that was added with this name, or NULL */
void km_format_add_time(KmFormat *, const char *name, int64_t seconds);
/* Copies all variables of from, which may be NULL. Loops have these too: a hook's or a mouse event's. */
void km_format_merge(KmFormat *, const KmFormat *from);
void km_format_each(const KmFormat *, void (*)(void *, const char *name, const char *value), void *); /* by name */
/* Says what it does, for display-message -v. */
void km_format_on_log(KmFormat *, void (*print)(void *, const char *), void *data);
char *km_format_expand(KmFormat *, const char *text);
char *km_format_expand_time(KmFormat *, const char *text); /* strftime first */
char *km_format_text(const KmScope *, const char *text);   /* new, expand, free */
bool km_format_true(const char *);                         /* not NULL, not empty and not "0" */
/* The first of these characters that is not inside #{} or escaped; NULL if there is none. */
const char *km_format_skip(const char *text, const char *end);
#endif
