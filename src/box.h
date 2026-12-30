/* SPDX-License-Identifier: MIT */
#ifndef KMUX_BOX_H
#define KMUX_BOX_H
#include "options.h"
#include "screen.h"

/* The boxes of menus and popups. The numbers are those of the choices of the options menu-border-lines and
 * popup-border-lines. */
enum { KM_BOX_DEFAULT=-1 /* what the option says */, KM_BOX_SINGLE, KM_BOX_DOUBLE, KM_BOX_HEAVY, KM_BOX_SIMPLE, KM_BOX_ROUNDED,
       KM_BOX_PADDED, KM_BOX_NONE };
/* With NONE the edge is blank. The title may have styles; NULL is none. */
void km_box_draw(KmScreen *, unsigned x, unsigned y, unsigned cols, unsigned rows, int lines, const KmCell *style, const char *title);
void km_box_separator(KmScreen *, unsigned x, unsigned y, unsigned cols, int lines, const KmCell *style); /* from edge to edge */
/* The style of an option. Of own, which may be NULL, only the colours count, but then both of them. */
KmCell km_box_style(KmOptions *, const char *option, const KmScope *, const char *own);
#endif
