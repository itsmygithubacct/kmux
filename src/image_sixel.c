/* SPDX-License-Identifier: ISC */
/* The Sixel images of a screen, following image.c and screen_write_sixelimage() of tmux 3.8a.
 *
 * Copyright (c) 2007 Nicholas Marriott <nicholas.marriott@gmail.com>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF MIND, USE, DATA OR PROFITS, WHETHER
 * IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING
 * OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */
#include "graphics.h"
#include "screen_draw.h"
#include "sixel.h"
#include <string.h>

enum { IMAGES_MAX=20, BYTES_MAX=512*1024*1024 }; /* of the server. The second is not in tmux, where 20 can be 4 GB */
static KmList all; static size_t all_bytes;     /* KmSixelPlace, oldest first */

static void drop(KmSixelPlace *p) {
    all_bytes-=km_sixel_bytes(p->image->sixel); km_list_remove(&all,p); km_list_remove(&p->of->sixels,p);
    p->image->gone=true; km_image_unref(p->image); km_free(p);
}
void km_images_drop_sixels(KmImages *images) { while(images->sixels.count) drop(images->sixels.items[0]); }

char *km_images_sixel_text(unsigned cols, unsigned rows) {
    KmBuf b={0}; char *label=km_printf("SIXEL IMAGE (%ux%u)",cols,rows); size_t n=strlen(label);
    for(unsigned y=0;y<rows;++y) {
        if(!y) km_buf_add_string(&b,label);
        for(size_t x=y?0:n;x<cols;++x) km_buf_add_byte(&b,'+');
        km_buf_add_byte(&b,'\n');
    }
    km_free(label); return km_buf_take(&b);
}

static void store(KmScreen *s, KmSixel *sixel) {
    KmImages *images=km_images_of(s); KmSixelPlace *p=km_alloc(sizeof(*p)); unsigned width,height;
    km_sixel_pixels(sixel,&width,&height); p->image=km_image_new(width,height); p->image->sixel=sixel;
    p->of=images; p->place=km_image_next_serial(); p->x=s->cx; p->y=s->cy; km_sixel_cells(sixel,&p->cols,&p->rows);
    km_list_add(&images->sixels,p); km_list_add(&all,p); all_bytes+=km_sixel_bytes(sixel);
    if(all.count==IMAGES_MAX) drop(all.items[0]);
    while(all.count>1 && all_bytes>BYTES_MAX) drop(all.items[0]);
}
static void touch(KmScreen *s, uint64_t x, uint64_t y, uint64_t cols, uint64_t rows) {
    if(!s->images) return;
    KmList *list=&s->images->sixels;
    for(size_t i=list->count;i-->0;) {
        KmSixelPlace *p=list->items[i];
        if(y<(uint64_t)p->y+p->rows && y+rows>p->y && x<(uint64_t)p->x+p->cols && x+cols>p->x) drop(p);
    }
}
void km_images_touch(KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows) { touch(s,x,y,cols,rows); }
void km_images_touch_lines(KmScreen *s, unsigned y, unsigned rows) {
    if(!s->images) return;
    /* As in tmux, an image without columns counts here. */
    KmList *list=&s->images->sixels;
    for(size_t i=list->count;i-->0;) { KmSixelPlace *p=list->items[i]; if((uint64_t)y+rows>p->y && y<(uint64_t)p->y+p->rows) drop(p); }
}
void km_images_touch_all(KmScreen *s) { if(s->images) km_images_drop_sixels(s->images); }

/* All lines move up; images that leave at the top are cut. */
void km_images_scroll_sixels(KmScreen *s, unsigned lines) {
    if(!s->images) return;
    KmList *list=&s->images->sixels;
    for(size_t i=list->count;i-->0;) {
        KmSixelPlace *p=list->items[i];
        if(p->y>=lines) { p->y-=lines; continue; }
        if((uint64_t)p->y+p->rows<=lines) { drop(p); continue; }
        unsigned lost=lines-p->y; KmSixel *old=p->image->sixel,*rest=km_sixel_scale(old,0,0,0,lost,p->cols,p->rows-lost,true);
        if(!rest) { drop(p); continue; }
        KmImage *image; unsigned width,height; km_sixel_pixels(rest,&width,&height);
        image=km_image_new(width,height); image->sixel=rest; all_bytes+=km_sixel_bytes(rest); all_bytes-=km_sixel_bytes(old);
        p->image->gone=true; km_image_unref(p->image); p->image=image;
        p->y=0; km_sixel_cells(rest,&p->cols,&p->rows);
    }
}

void km_images_put_sixel(KmScreen *s, const char *bytes, size_t n, unsigned cell_width, unsigned cell_height, int32_t bg) {
    if(s->rows==1) return;
    KmSixel *image=km_sixel_parse(bytes,n,cell_width,cell_height); unsigned cols,rows,cy=s->cy; if(!image) return;
    km_sixel_cells(image,&cols,&rows);
    if(cols>s->cols || rows>s->rows-1) {
        unsigned right=s->cols>s->cx?s->cols-s->cx:0,w=cols>right?right:cols,h=rows>s->rows-1?s->rows-1:rows;
        KmSixel *part=km_sixel_scale(image,0,0,0,rows-h,w,h,true); km_sixel_free(image);
        if(!part) return;
        image=part; km_sixel_cells(image,&cols,&rows);
    }
    unsigned below=s->rows-cy;
    if(below<=rows) { /* one more row than it needs, for the cursor */
        unsigned lines=rows-below+1; km_images_scroll_sixels(s,lines); km_images_scroll(s,0,s->rows-1,(int)lines);
        for(unsigned i=0;i<lines;++i) km_grid_scroll_region(s->grid,0,s->rows-1,bg,true);
        km_draw_move(s,-1,lines>cy?0:cy-lines,false);
    }
    store(s,image); km_draw_move(s,0,(int64_t)cy+rows,false); ++s->revision;
}
