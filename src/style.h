/* SPDX-License-Identifier: MIT */
#ifndef KMUX_STYLE_H
#define KMUX_STYLE_H
#include "cell.h"
#include "screen.h"
typedef enum { KM_ALIGN_DEFAULT, KM_ALIGN_LEFT, KM_ALIGN_CENTRE, KM_ALIGN_RIGHT, KM_ALIGN_ABSOLUTE_CENTRE } KmAlign;
typedef enum { KM_LIST_OFF, KM_LIST_ON, KM_LIST_FOCUS, KM_LIST_LEFT_MARKER, KM_LIST_RIGHT_MARKER } KmListPart;
typedef enum { KM_RANGE_NONE, KM_RANGE_LEFT, KM_RANGE_RIGHT, KM_RANGE_PANE, KM_RANGE_WINDOW,
               KM_RANGE_SESSION, KM_RANGE_USER, KM_RANGE_CONTROL } KmRangeType;
typedef struct {
    KmCell cell; bool ignore;
    int32_t fill; KmAlign align; KmListPart list;
    KmRangeType range; unsigned range_argument; char range_string[16];
    int width,pad; bool width_percent;
    enum { KM_STYLE_DEFAULT_BASE, KM_STYLE_DEFAULT_PUSH, KM_STYLE_DEFAULT_POP, KM_STYLE_DEFAULT_SET } default_type;
} KmStyle;
void km_style_from_cell(KmStyle *, const KmCell *);
/* Applies text such as "fg=red,bold" on top of what the style has. base is what "default"
 * means. Returns false and leaves the style alone if the text is wrong. */
bool km_style_parse(KmStyle *, const KmCell *base, const char *text);
const char *km_style_print(const KmStyle *); /* static buffer */

/* Text with #[...] styles in it: the status line, menus, pane borders, choose-tree. */
typedef struct { KmRangeType type; unsigned argument; char string[16]; unsigned start,end; } KmStyleRange;
typedef struct { KmStyleRange *items; size_t count; } KmStyleRanges;
void km_styled_draw(KmScreen *, const KmCell *base, unsigned width, const char *text,
                    KmStyleRanges *ranges /* may be NULL */, bool default_colours);
unsigned km_styled_width(const char *text);
char *km_styled_trim_left(const char *text, unsigned width);
char *km_styled_trim_right(const char *text, unsigned width);
#endif
