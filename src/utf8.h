/* SPDX-License-Identifier: MIT */
#ifndef KMUX_UTF8_H
#define KMUX_UTF8_H
#include "base.h"
#include "cell.h"
/* UTF-8 and character widths. Widths are our own tables, not the C library's, so every
 * machine agrees. They must match tmux 3.8a in a UTF-8 locale. */
/* The length of a character that starts with this byte, 2 to 4, or 0 if none does. */
static inline unsigned km_utf8_length(uint8_t first) {
    return first>=0xC2 && first<=0xDF?2:first>=0xE0 && first<=0xEF?3:first>=0xF0 && first<=0xF4?4:0;
}
int km_utf8_decode(const char *, size_t, uint32_t *codepoint); /* bytes used, 0 if short, -1 if bad */
size_t km_utf8_encode(uint32_t, char out[4]);  /* 0 if it has no encoding */
int km_utf8_width(uint32_t codepoint);         /* -1 for controls, else 0, 1 or 2 */
void km_utf8_set_width(uint32_t first, uint32_t last, int width); /* codepoint-widths; -1 clears all */
bool km_utf8_valid(const char *);              /* also false for control characters */
unsigned km_utf8_string_width(const char *);   /* columns */
/* Next user-visible character: base plus combining marks, joiners and variation
 * selectors, following tmux's rules. Returns bytes used, 0 at the end. A byte that is
 * not UTF-8 is returned alone, one column wide. */
size_t km_utf8_next(const char *, size_t, KmCell *out);
/* The same for one code point, for code that must count as tmux does (prompts, formats). */
size_t km_utf8_next_codepoint(const char *, size_t, KmCell *out);

/* What to do with a character written after another one. Only text, size and width of the
 * cells matter. last is NULL if there is nothing to combine with. */
typedef enum {
    KM_COMBINE_NONE,  /* an ordinary character of its own */
    KM_COMBINE_DROP,  /* makes no sense alone: ignore it */
    KM_COMBINE_ADDED, /* now part of last */
    KM_COMBINE_WIDER  /* the same, and last grew from one column to two */
} KmCombine;
KmCombine km_utf8_combine(KmCell *last, const KmCell *add);
void km_utf8_set_selector_wide(bool);          /* variation-selector-always-wide, on by default */
bool km_utf8_is_space(const char *, size_t);   /* any Unicode white space in it */

/* Copies that are safe to print. Valid UTF-8 is kept, controls and bad bytes are encoded
 * like vis(3). */
enum { KM_VIS_OCTAL=1,    /* \ooo instead of \^X and \M-x */
       KM_VIS_CSTYLE=2,   /* \n, \t and so on */
       KM_VIS_TAB=4, KM_VIS_NL=8, /* encode these too */
       KM_VIS_DQ=16,      /* for use inside double quotes: escape " and $ */
       KM_VIS_SAFE=32,    /* keep backspace, bell and carriage return */
       KM_VIS_NOSLASH=64  /* do not double backslashes */ };
char *km_utf8_vis(const char *, size_t, unsigned flags);
char *km_utf8_sanitise(const char *);          /* OCTAL|CSTYLE|TAB|NL: names and titles */
char *km_utf8_visible(const char *, size_t);   /* OCTAL|CSTYLE: hyperlinks and messages */
char *km_utf8_underscores(const char *);       /* ASCII only, each other column as _ */
char *km_utf8_trim(const char *, unsigned width);  /* first columns */
char *km_utf8_rtrim(const char *, unsigned width); /* last columns */
char *km_utf8_pad(const char *, unsigned width);   /* spaces after */
char *km_utf8_rpad(const char *, unsigned width);  /* spaces before */
#endif
