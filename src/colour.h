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
int32_t km_colour_256_to_16(int32_t);          /* 0 to 15 */
static inline bool km_colour_is_default(int32_t c) { return c==KM_COLOUR_DEFAULT || c==KM_COLOUR_TERMINAL; }
int32_t km_colour_dim(int32_t, unsigned percent);
int km_colour_is_light(int32_t);               /* 1 or 0, -1 if unknown: which theme a background means */
/* SGR parameters that select a colour. base is 30 for foreground, 40 for background and 50
 * for underline colour. Returns how many, 0 if there are none. */
unsigned km_colour_sgr(int32_t, int base, int out[5]);

/* Theme colours, KM_COLOUR_THEME|n. Each has a server option for a dark and a light theme. */
enum { KM_THEME_COLOURS=10 };
const char *km_colour_theme_option(unsigned n, bool light); /* NULL if there is no such colour */
int32_t km_colour_theme_terminal(unsigned n);  /* the plain colour without a client */

/* A pane's own colours, changed with OSC 4, 10 and 11. */
typedef struct { int32_t fg,bg; int32_t *entries,*defaults; /* 256 each, or NULL */
                 uint64_t revision; /* of the entries: no two different palettes share one, but 0 for none */ } KmPalette;
#define KM_PALETTE_DEFAULT ((KmPalette){.fg=KM_COLOUR_DEFAULT,.bg=KM_COLOUR_DEFAULT})
int32_t km_palette_get(const KmPalette *, int32_t colour);
bool km_palette_set(KmPalette *, unsigned index, int32_t colour);
void km_palette_set_defaults(KmPalette *, const int32_t *colours); /* pane-colours: 256, or NULL */
void km_palette_clear(KmPalette *);            /* what the program changed; keeps the defaults */
void km_palette_free(KmPalette *);

const char *km_attributes_name(unsigned attr);  /* static buffer, "none" for 0 */
int km_attributes_parse(const char *);          /* -1 if bad */
#endif
