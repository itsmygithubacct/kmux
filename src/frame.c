/* SPDX-License-Identifier: MIT */
#include "frame.h"
#include <string.h>

void km_frame_clear(KmFrame *f) {
    const KmCell blank=KM_CELL_DEFAULT; size_t count=(size_t)f->cols*f->rows;
    void *links=f->links; KmFrameImage *images=f->images; size_t capacity=f->image_capacity;
    *f=(KmFrame){.cols=f->cols,.rows=f->rows,.cells=f->cells,.wrapped=f->wrapped,.kept=f->kept,.cursor_colour=KM_COLOUR_NONE};
    f->links=links; f->images=images; f->image_capacity=capacity;
    for(size_t i=0;i<count;++i) f->cells[i]=blank;
    if(f->rows) { memset(f->wrapped,0,f->rows*sizeof(*f->wrapped)); memset(f->kept,0,f->rows*sizeof(*f->kept)); }
}
void km_frame_resize(KmFrame *f, unsigned cols, unsigned rows) {
    if(cols!=f->cols || rows!=f->rows || !f->cells) {
        size_t row; /* km_realloc checks the other multiplication */
        if(__builtin_mul_overflow((size_t)cols,sizeof(*f->cells),&row)) km_fatal("frame of %u columns",cols);
        f->cells=km_realloc(f->cells,rows,row);
        f->wrapped=km_realloc(f->wrapped,rows,sizeof(*f->wrapped)); f->kept=km_realloc(f->kept,rows,sizeof(*f->kept));
        f->cols=cols; f->rows=rows;
    }
    km_frame_clear(f);
}
KmFrame *km_frame_new(unsigned cols, unsigned rows) {
    KmFrame *f=km_alloc(sizeof(*f));
    km_frame_resize(f,cols,rows); return f;
}
void km_frame_free(KmFrame *f) {
    if(!f) return;
    km_free(f->cells); km_free(f->wrapped); km_free(f->kept); km_free(f->links); km_free(f->images); km_free(f);
}
KmFrameImage *km_frame_add_image(KmFrame *f) {
    if(f->image_count==f->image_capacity) {
        f->image_capacity=f->image_capacity?f->image_capacity*2:16; f->images=km_realloc(f->images,f->image_capacity,sizeof(*f->images));
    }
    KmFrameImage *i=&f->images[f->image_count++]; *i=(KmFrameImage){0}; return i;
}
uint32_t km_frame_link(KmFrame *f, const char *uri, const char *id) {
    /* Neighbouring cells usually share a link. */
    if(f->link_count && !strcmp(f->links[f->link_count-1].uri,uri) && !strcmp(f->links[f->link_count-1].id,id))
        return (uint32_t)f->link_count;
    /* Room for a power of two, so the array grows only when the count reaches one. */
    if(!(f->link_count&(f->link_count-1))) f->links=km_realloc(f->links,f->link_count?f->link_count*2:1,sizeof(*f->links));
    f->links[f->link_count].uri=uri; f->links[f->link_count].id=id;
    return (uint32_t)++f->link_count;
}
