/* SPDX-License-Identifier: MIT */
#ifndef KMUX_FUZZY_H
#define KMUX_FUZZY_H
#include "base.h"
/* Fuzzy search with the rules of fzf: words are subsequences and all must match, | separates
 * choices, 'x is exact, ^x at the start, x$ at the end and !x not there. Case counts only if the
 * pattern has a capital letter. text may have #[] styles, which are not searched. */
/* One entry for each column that text takes when drawn this wide, true where a match is. NULL if
 * there is no match. A better match has a higher *score, which may be NULL. */
bool *km_fuzzy_match(const char *pattern, const char *text, unsigned width, unsigned *score);
#endif
