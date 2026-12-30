/* SPDX-License-Identifier: MIT */
#ifndef KMUX_ARGS_H
#define KMUX_ARGS_H
#include "base.h"
/* Flags and values of one command. */
typedef struct KmArgs KmArgs;
typedef struct KmCommandList KmCommandList;
typedef enum { KM_ARG_STRING, KM_ARG_COMMANDS, KM_ARG_EITHER } KmArgKind;
typedef struct {
    const char *flags;  /* as in getopt: "ab:c::" has a, b with a value, c with an optional value */
    int least,most;     /* number of values, -1 for no limit */
    /* What the value at this position must be. NULL means every value is a string. */
    KmArgKind (*kind)(const KmArgs *, unsigned index);
} KmArgSpec;
typedef struct { char *string; KmCommandList *commands; } KmArg; /* one of the two */

/* values[0] is the command name. Takes ownership of what is inside values.
 * *error is what tmux prints, without the command name. */
KmArgs *km_args_parse(const KmArgSpec *, KmArg *values, unsigned count, char **error);
KmArgs *km_args_copy(const KmArgs *);
/* A copy with %1 to %9 and %% in every string replaced, see km_template_replace(). */
KmArgs *km_args_copy_with(const KmArgs *, char *const *with, unsigned count);
void km_args_free(KmArgs *);
unsigned km_args_has(const KmArgs *, char flag);          /* times given */
const char *km_args_get(const KmArgs *, char flag);       /* the last value, or NULL */
unsigned km_args_values(const KmArgs *, char flag);
const char *km_args_value(const KmArgs *, char flag, unsigned index); /* for -e A=1 -e B=2 */
unsigned km_args_count(const KmArgs *);
const char *km_args_string(const KmArgs *, unsigned index);        /* NULL past the end; commands as text */
KmCommandList *km_args_commands(const KmArgs *, unsigned index);    /* still owned by the args */
/* Numbers. Errors are the words tmux uses. A percentage is of full, less any borders. To allow a
 * format in the value, expand km_args_get() and use km_number() or km_size_parse(). */
bool km_args_number(const KmArgs *, char flag, int64_t low, int64_t high, int64_t *out, char **error);
bool km_args_size(const KmArgs *, char flag, int64_t low, int64_t high, int64_t full, int64_t *out, char **error);
bool km_size_parse(const char *, int64_t low, int64_t high, int64_t full, int64_t *out, char **error);
char *km_args_print(const KmArgs *);   /* as list-keys prints it, quoted so it parses again */
char *km_quote(const char *);          /* one word, quoted if needed */
/* Puts text in place of %index, and of the first %% as well. %% is for use inside single quotes, %%%
 * and %index% inside double quotes; text is escaped to suit. */
char *km_template_replace(const char *format, const char *text, unsigned index);
#endif
