/* SPDX-License-Identifier: MIT */
#ifndef KMUX_IMAGE_SCREEN_H
#define KMUX_IMAGE_SCREEN_H
#include "image.h"
#include "screen.h"
/* The images of a screen, KmScreen.images, and what happens to them when its text changes. The main and the
 * alternate screen have their own. NULL means none; the functions that take a screen do nothing then. */
typedef struct KmImages KmImages;
void km_images_free(KmImages *);
/* A copy for copy mode. It has the placed images of the Kitty protocol only, and shares their data. */
KmImages *km_images_copy(const KmScreen *);

/* Text was written or erased. Sixel images it touches go away; the others stay, as their protocol wants. */
void km_images_touch(KmScreen *, unsigned x, unsigned y, unsigned cols, unsigned rows);
void km_images_touch_lines(KmScreen *, unsigned y, unsigned rows);
void km_images_touch_all(KmScreen *);
void km_images_clear(KmScreen *);              /* erase display, reset: all of them, with their data */
/* Before rows [top,bottom] of the visible area move up by lines, or down if it is negative. */
void km_images_scroll(KmScreen *, unsigned top, unsigned bottom, int lines);

/* Around a change that moves lines: first their numbers in the grid, history included, then their places again. A
 * reflow in between follows them. lost: lines dropped at the top. */
void km_images_to_lines(KmImages *, const KmGrid *);
void km_images_from_lines(KmImages *, const KmGrid *, unsigned lost);
void km_images_reflow(KmImages *, KmGrid *, unsigned cols, unsigned *cx, unsigned *row); /* km_grid_reflow() */
#endif
