/* SPDX-License-Identifier: MIT */
#ifndef KMUX_STYLED_H
#define KMUX_STYLED_H
#include "base.h"
/* What the modules for text with #[...] in it share. The functions for others are in style.h. */
/* Bytes and columns of the character that is not ASCII at the start of the text, 0 if there is none.
 * *skip (may be NULL) is how much tmux passes over when it is not valid: as much as the first byte says. */
size_t km_styled_character(const char *, unsigned *width, size_t *skip);
/* What is left of the three parts if they have to fit: the centre goes first, then the right. */
typedef struct { unsigned left,centre,right; } KmStyledSizes;
KmStyledSizes km_styled_fit(unsigned left, unsigned centre, unsigned right, unsigned width);
#endif
