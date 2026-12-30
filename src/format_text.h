/* SPDX-License-Identifier: MIT */
#ifndef KMUX_FORMAT_TEXT_H
#define KMUX_FORMAT_TEXT_H
#include "base.h"
/* What format modifiers do to a text. Results are the caller's to free. */
char *km_format_quote_shell(const char *);          /* q: a backslash before what a shell knows */
char *km_format_quote_single(const char *);         /* q/s: 'text' */
char *km_format_quote_style(const char *);          /* q/h: ## for # */
char *km_format_pretty_time(int64_t, bool seconds); /* t/p: short, less exact for older times */
char *km_format_relative_time(int64_t);             /* t/r: 3h20m; NULL if in the future */
/* m: with flags i (any case), r (regular expression), z (fuzzy), p (fuzzy, columns that match) */
char *km_format_match(const char *flags, const char *pattern, const char *text);
/* s: all matches of the extended regular expression; \1 to \9 and \0 in with. */
char *km_format_substitute(const char *text, const char *pattern, const char *with, bool ignore_case);
/* e: NULL if it is not right. why gets the reason, freed by the caller. digits -1 means not given. */
char *km_format_calculate(const char *operator, const char *left, const char *right, bool real, int digits, char **why);
#endif
