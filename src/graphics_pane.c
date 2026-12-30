/* SPDX-License-Identifier: MIT */
/* Images from the program in a pane. */
#include "graphics.h"
#include "model.h"

void km_pane_graphics(KmPane *p, char kind, const void *bytes, size_t n) {
    const KmWindow *w=p->window; int32_t bg=km_vt_background(p->vt);
    if(kind=='q') km_images_put_sixel(p->screen,bytes,n,w->cell_width,w->cell_height,bg);
}
