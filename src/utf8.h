/* SPDX-License-Identifier: MIT */
#ifndef KMUX_UTF8_H
#define KMUX_UTF8_H
#include "base.h"
#include "cell.h"
/* UTF-8 and character widths. Widths are our own tables, not the C library's, so every
 * machine agrees. They must match tmux 3.8a in a UTF-8 locale. */
int km_utf8_decode(const char *, size_t, uint32_t *codepoint); /* bytes used, 0 if short, -1 if bad */
size_t km_utf8_encode(uint32_t, char out[4]);
int km_utf8_width(uint32_t codepoint);         /* -1 for controls, else 0, 1 or 2 */
void km_utf8_set_width(uint32_t first, uint32_t last, int width); /* codepoint-widths; -1 clears all */
bool km_utf8_valid(const char *);
unsigned km_utf8_string_width(const char *);   /* columns */
/* Next user-visible character: base plus combining marks, joiners and variation
 * selectors, following tmux's rules. Returns bytes used, 0 at the end. */
size_t km_utf8_next(const char *, size_t, KmCell *out);
/* Copy that is safe to print: controls and bad bytes as \ooo or by name, like strvis(3) with
 * the flags tmux uses. */
char *km_utf8_sanitise(const char *);
char *km_utf8_visible(const char *, size_t);   /* for formats and messages (utf8_stravis) */
char *km_utf8_trim(const char *, unsigned width);  /* first columns */
char *km_utf8_rtrim(const char *, unsigned width); /* last columns */
char *km_utf8_pad(const char *, unsigned width);   /* spaces after */
char *km_utf8_rpad(const char *, unsigned width);  /* spaces before */
#endif
