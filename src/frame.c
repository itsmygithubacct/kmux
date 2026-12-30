/* SPDX-License-Identifier: MIT */
#include "frame.h"
#include <string.h>

void km_frame_clear_links(KmFrame *f) {
    for(size_t i=0;i<f->link_count;++i) { km_free(f->links[i].uri); km_free(f->links[i].id); }
    f->link_count=0;
}
void km_frame_change_all(KmFrame *f) {
    if(f->rows) memset(f->changed,true,f->rows*sizeof(*f->changed));
    f->moved=false; f->scroll_lines=0;
}
void km_frame_clear(KmFrame *f) {
    const KmCell blank=KM_CELL_DEFAULT; size_t count=(size_t)f->cols*f->rows; KmFrame old=*f;
    km_frame_clear_links(f);
    *f=(KmFrame){.cols=old.cols,.rows=old.rows,.cells=old.cells,.row=old.row,.changed=old.changed,.wrapped=old.wrapped,.kept=old.kept,.cursor_colour=KM_COLOUR_NONE};
    f->links=old.links; f->images=old.images; f->image_capacity=old.image_capacity;
    for(size_t i=0;i<count;++i) f->cells[i]=blank;
    for(unsigned y=0;y<f->rows;++y) { f->row[y]=f->cells+(size_t)y*f->cols; f->wrapped[y]=f->kept[y]=false; }
    km_frame_change_all(f);
}
void km_frame_resize(KmFrame *f, unsigned cols, unsigned rows) {
    if(cols!=f->cols || rows!=f->rows || !f->cells) {
        size_t row; /* km_realloc checks the other multiplication */
        if(__builtin_mul_overflow((size_t)cols,sizeof(*f->cells),&row)) km_fatal("frame of %u columns",cols);
        f->cells=km_realloc(f->cells,rows,row); f->row=km_realloc(f->row,rows,sizeof(*f->row)); f->changed=km_realloc(f->changed,rows,sizeof(*f->changed));
        f->wrapped=km_realloc(f->wrapped,rows,sizeof(*f->wrapped)); f->kept=km_realloc(f->kept,rows,sizeof(*f->kept));
        f->cols=cols; f->rows=rows;
    }
    km_frame_clear(f);
}
void km_rotate_rows(KmCell **row, unsigned count, unsigned by) {
    KmCell **old=km_alloc(((size_t)by+1)*sizeof(*old));
    if(by>=count) { km_free(old); return; }
    memcpy(old,row,by*sizeof(*old)); memmove(row,row+by,(count-by)*sizeof(*row)); memcpy(row+count-by,old,by*sizeof(*old)); km_free(old);
}
void km_frame_scroll(KmFrame *f, unsigned top, unsigned bottom, unsigned lines) {
    if(top>=bottom || bottom>=f->rows || !lines || lines>bottom-top) return;
    bool again=f->moved; /* the first one was not drawn, and only one can be told */
    km_rotate_rows(f->row+top,bottom-top+1,lines);
    memmove(f->changed+top,f->changed+top+lines,(bottom-top+1-lines)*sizeof(*f->changed));
    memset(f->changed+bottom+1-lines,true,lines*sizeof(*f->changed));
    f->scroll_top=top; f->scroll_bottom=bottom; f->scroll_lines=lines; f->moved=true;
    if(again) km_frame_change_all(f);
}
KmFrame *km_frame_new(unsigned cols, unsigned rows) {
    KmFrame *f=km_alloc(sizeof(*f));
    km_frame_resize(f,cols,rows); return f;
}
void km_frame_free(KmFrame *f) {
    if(!f) return;
    km_frame_clear_links(f); km_free(f->cells); km_free(f->row); km_free(f->changed); km_free(f->wrapped); km_free(f->kept); km_free(f->links); km_free(f->images); km_free(f);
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
    f->links[f->link_count].uri=km_strdup(uri); f->links[f->link_count].id=km_strdup(id);
    return (uint32_t)++f->link_count;
}
