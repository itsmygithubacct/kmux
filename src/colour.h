/* SPDX-License-Identifier: MIT */
#ifndef KMUX_COLOUR_H
#define KMUX_COLOUR_H
#include "base.h"
#include "cell.h"
int32_t km_colour_parse(const char *);         /* name, colourN, #rrggbb; KM_COLOUR_NONE if bad */
int32_t km_colour_parse_x11(const char *);     /* rgb:, cmy:, X11 names, as in OSC 10 */
const char *km_colour_name(int32_t);           /* static buffer */
int32_t km_colour_find_rgb(uint8_t r, uint8_t g, uint8_t b); /* nearest of the 256 */
int32_t km_colour_to_rgb(int32_t);             /* KM_COLOUR_NONE for default */
int32_t km_colour_256_to_16(int32_t);
/* A pane's own colours, changed with OSC 4, 10 and 11. */
typedef struct { int32_t fg,bg; int32_t *entries,*defaults; /* 256 each, or NULL */ } KmPalette;
int32_t km_palette_get(const KmPalette *, int32_t colour);
bool km_palette_set(KmPalette *, unsigned index, int32_t colour);
void km_palette_clear(KmPalette *);
const char *km_attributes_name(unsigned attr);  /* static buffer, "none" for 0 */
int km_attributes_parse(const char *);          /* -1 if bad */
#endif
