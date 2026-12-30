/* SPDX-License-Identifier: MIT */
#ifndef KMUX_SIXEL_H
#define KMUX_SIXEL_H
#include "base.h"
/* Sixel images: parsed, cut and scaled in units of cells, and written again. */
typedef struct KmSixel KmSixel;
/* What is after ESC P: parameters, q and the data. NULL if it is not a valid image, as tmux decides. */
KmSixel *km_sixel_parse(const char *, size_t, unsigned cell_width, unsigned cell_height);
void km_sixel_free(KmSixel *);
size_t km_sixel_bytes(const KmSixel *);
void km_sixel_pixels(const KmSixel *, unsigned *width, unsigned *height);
void km_sixel_cell_size(const KmSixel *, unsigned *width, unsigned *height);
void km_sixel_cells(const KmSixel *, unsigned *cols, unsigned *rows);
/* The cells from x,y on as an image for cells of another size, 0 for the same. With colours it also gets the
 * definitions of the colours; without, print it with the original. NULL if x,y is outside. */
KmSixel *km_sixel_scale(const KmSixel *, unsigned cell_width, unsigned cell_height, unsigned x, unsigned y,
                        unsigned cols, unsigned rows, bool colours);
bool km_sixel_print(const KmSixel *, const KmSixel *colours, KmBuf *out); /* false if it has no colours */
uint8_t *km_sixel_rgba(const KmSixel *);       /* width*height*4 bytes; the caller frees */
#endif
