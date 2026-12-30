/* SPDX-License-Identifier: MIT */
#ifndef KMUX_FORMAT_H
#define KMUX_FORMAT_H
#include "types.h"
#include "base.h"

/* The #{...} language. This module knows the syntax and every modifier. What a variable
 * means comes from the host, which knows the server's objects. */
typedef struct KmFormat KmFormat;
typedef struct {
    /* NULL if there is no such variable. Caller frees. Times are given as decimal seconds and
     * *is_time set, so that #{t:x} and #{T:x} can print them. */
    char *(*variable)(const KmScope *, const char *name, bool *is_time);
    char *(*option)(const KmScope *, const char *name);       /* also @user options */
    char *(*environment)(const KmScope *, const char *name);
    /* #{S:}, #{W:}, #{P:} and #{L:}: call each for every item, in the order asked for.
     * flags are the letters after the loop name, as in #{W/r:}. */
    void (*loop)(const KmScope *, char kind, const char *flags,
                 void (*each)(void *data, const KmScope *, bool active, bool last), void *data);
    /* #(command). Returns the last output. */
    char *(*job)(const KmScope *, const char *command, bool now);
    bool (*name_exists)(const KmScope *, char kind, const char *name); /* #{N/w:} and #{N/s:} */
    char *(*search)(const KmScope *, const char *pattern, const char *flags); /* #{C:} */
} KmFormatHost;
void km_format_host(const KmFormatHost *);

KmFormat *km_format_new(const KmScope *);
void km_format_free(KmFormat *);
/* Extra variables for one use, such as hook_pane or buffer_name. They win over the host's. */
void km_format_add(KmFormat *, const char *name, const char *value, ...) KM_PRINTF(3,4);
void km_format_merge(KmFormat *to, const KmFormat *from);  /* copies the extra variables */
void km_format_no_jobs(KmFormat *);
char *km_format_expand(KmFormat *, const char *text);
char *km_format_expand_time(KmFormat *, const char *text); /* strftime first */
char *km_format_text(const KmScope *, const char *text);   /* new, expand, free */
bool km_format_true(const char *);                         /* not empty and not "0" */
#endif
