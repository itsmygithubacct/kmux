/* SPDX-License-Identifier: MIT */
/* Which images a screen has, where they are, and how that follows its text. */
#include "graphics.h"
#include <stdlib.h>
#include <string.h>

size_t km_graphics_limit=(size_t)320<<20,km_graphics_total_limit=(size_t)1024<<20;
bool km_graphics_evicted;
static KmList all; static size_t total;         /* KmImages with a screen, and the bytes in them */
size_t km_graphics_total(void) { return total; }

KmImages *km_images_of(KmScreen *s) {
    if(!s->images) { s->images=km_alloc(sizeof(*s->images)); s->images->screen=s; km_list_add(&all,s->images); }
    return s->images;
}
static void changed(KmImages *images) { if(images->screen) ++images->screen->revision; }

/* ---- images */
KmImage *km_images_find(const KmImages *images, uint32_t id, uint32_t number) {
    if(images && (id || number)) for(size_t i=images->images.count;i-->0;) {
        KmImage *image=images->images.items[i]; if(id?image->id==id:image->number==number) return image;
    }
    return NULL;
}
void km_images_count(KmImages *images, KmImage *image, size_t bytes, bool frames, bool more) {
    size_t *sum=frames?&images->frame_bytes:&images->bytes;
    if(more) { *sum+=bytes; total+=bytes; if(image) image->bytes+=bytes; }
    else { *sum-=bytes; total-=bytes; if(image) image->bytes-=bytes; }
}
KmImageStep *km_image_add_step(KmImage *image) {
    if(!(image->step_count&(image->step_count-1))) image->steps=km_realloc(image->steps,image->step_count?image->step_count*2:1,sizeof(KmImageStep));
    KmImageStep *step=&image->steps[image->step_count++]; *step=(KmImageStep){0}; step->created=step->serial=km_image_next_serial();
    return step;
}
/* It is in no list any more. */
static void let_go(KmImages *images, KmImage *image) {
    for(size_t i=0;i<image->step_count;++i) {
        if(image->steps[i].data) km_images_count(images,image,image->steps[i].data->size,i!=0,false);
        km_blob_unref(image->steps[i].data);
    }
    km_free(image->steps); image->steps=NULL; image->step_count=0; image->gone=true; km_image_unref(image); changed(images);
}
static bool of_image(const KmImages *images, const KmPlacement *p, const void *data) { (void)images; return p->image==data; }
void km_images_drop(KmImages *images, KmImage *image) {
    if(!km_list_remove(&images->images,image)) return;
    if(image->placed) km_images_drop_places(images,of_image,image,false);
    let_go(images,image);
}
void km_images_add(KmImages *images, KmImage *image) {
    km_images_forget_history(images);
    while(images->images.count>=KM_IMAGES_MAX) km_images_drop(images,images->images.items[0]);
    km_list_add(&images->images,image);
}
static KmImage *oldest(const KmImages *images, const KmImage *keep, bool placed) {
    for(size_t i=0;i<images->images.count;++i) {
        KmImage *image=images->images.items[i]; if(image!=keep && (placed || !image->placed)) return image;
    }
    return NULL;
}
bool km_images_make_room(KmImages *images, size_t bytes, bool frames, const KmImage *keep) {
    enum { FRAMES=5 }; /* as much more there may be for animations */
    if(bytes>km_graphics_total_limit) return false;
    if(frames) { if(images->frame_bytes+bytes>km_graphics_limit*FRAMES) return false; }
    else {
        if(bytes>km_graphics_limit) return false;
        if(images->bytes+bytes>km_graphics_limit) km_images_forget_history(images);
        while(images->bytes+bytes>km_graphics_limit) {
            KmImage *image=oldest(images,keep,false); if(!image) image=oldest(images,keep,true);
            if(!image) return false;
            km_images_drop(images,image);
        }
    }
    while(total+bytes>km_graphics_total_limit) {
        KmImages *from=NULL; KmImage *first=NULL;
        for(size_t i=0;i<all.count;++i) {
            KmImage *image=oldest(all.items[i],keep,true);
            if(image && (!first || image->serial<first->serial)) { first=image; from=all.items[i]; }
        }
        if(!first) return false;
        km_images_drop(from,first); if(from!=images) km_graphics_evicted=true;
    }
    return true;
}
void km_images_end_upload(KmImages *images) {
    if(!images || !images->upload.on) return;
    KmUpload *u=&images->upload; km_images_count(images,NULL,km_buf_length(&u->data),false,false); km_buf_free(&u->data); *u=(KmUpload){0};
}
void km_images_free(KmImages *images) {
    if(!images) return;
    km_images_drop_sixels(images); km_list_free(&images->sixels);
    for(size_t i=0;i<images->placement_count;++i) { if(images->screen) --images->placements[i].image->placed; km_image_unref(images->placements[i].image); }
    images->placement_count=0;
    while(images->images.count) km_images_drop(images,km_list_last(&images->images));
    km_list_free(&images->images); km_free(images->placements);
    if(images->screen) { km_images_end_upload(images); km_list_remove(&all,images); }
    km_free(images);
}
KmImages *km_images_copy(const KmScreen *s) {
    const KmImages *from=s->images; if(!from || !from->placement_count) return NULL;
    KmImages *to=km_alloc(sizeof(*to));
    to->placements=km_realloc(NULL,from->placement_count,sizeof(KmPlacement)); to->placement_capacity=to->placement_count=from->placement_count;
    memcpy(to->placements,from->placements,from->placement_count*sizeof(KmPlacement));
    uint32_t top=km_grid_history(s->grid)-km_grid_counters(s->grid).added;
    for(size_t i=0;i<to->placement_count;++i) { to->placements[i].line+=top; km_image_ref(to->placements[i].image); }
    return to;
}

/* ---- placements */
static unsigned added_of(const KmImages *images) { return images->screen?km_grid_counters(images->screen->grid).added:0; }
KmPlacement *km_images_place(const KmImages *images, uint64_t place) {
    size_t low=0,high=images->placement_count; /* they are in order */
    while(low<high) { size_t mid=low+(high-low)/2; if(images->placements[mid].place<place) low=mid+1; else high=mid; }
    return low<images->placement_count && images->placements[low].place==place?&images->placements[low]:NULL;
}
KmPlacement *km_images_find_place(const KmImages *images, const KmImage *image, uint32_t id) {
    for(size_t i=0;i<images->placement_count;++i) {
        KmPlacement *p=&images->placements[i]; if(p->image==image && (!id || p->id==id)) return p;
    }
    return NULL;
}
const KmPlacement *km_placement_root(const KmImages *images, const KmPlacement *p, int64_t *x, int64_t *y) {
    *x=*y=0;
    for(unsigned n=0;p && n<=KM_PARENTS_MAX;++n) {
        if(!p->parent) return p;
        *x+=p->dx; *y+=p->dy; p=km_images_place(images,p->parent);
    }
    return NULL;
}
bool km_placement_position(const KmImages *images, const KmPlacement *p, int64_t *x, int64_t *y) {
    p=km_placement_root(images,p,x,y); if(!p || p->holders) return false;
    *x+=p->x; *y+=(int32_t)(p->line-added_of(images)); return true;
}
/* Takes the dead ones out, and what hangs on them. */
static void sweep(KmImages *images, bool free_images) {
    KmList empty={0}; bool more=true; size_t n=0;
    while(more) {
        more=false;
        for(size_t i=0;i<images->placement_count;++i) {
            KmPlacement *p=&images->placements[i],*parent; if(p->dead || !p->parent) continue;
            parent=km_images_place(images,p->parent); if(!parent || parent->dead) more=p->dead=p->orphan=true;
        }
    }
    for(size_t i=0;i<images->placement_count;++i) {
        KmPlacement *p=&images->placements[i]; KmImage *image=p->image;
        if(!p->dead) { if(n!=i) images->placements[n]=*p; ++n; continue; }
        if(!--image->placed && ((free_images && !p->orphan) || (!image->id && !image->number))) km_list_add(&empty,image);
        km_image_unref(image);
    }
    if(n==images->placement_count) return;
    images->placement_count=n; changed(images);
    for(size_t i=0;i<empty.count;++i) km_images_drop(images,empty.items[i]);
    km_list_free(&empty);
}
void km_images_drop_places(KmImages *images, bool (*chosen)(const KmImages *, const KmPlacement *, const void *), const void *data, bool free_images) {
    bool any=false;
    for(size_t i=0;i<images->placement_count;++i) if(chosen(images,&images->placements[i],data)) any=images->placements[i].dead=true;
    if(any) sweep(images,free_images);
}
static bool is_old(const KmImages *images, const KmPlacement *p, const void *data) { (void)data; return p-images->placements<KM_PLACEMENTS_MAX/8; }
KmPlacement *km_images_add_place(KmImages *images, const KmPlacement *p) {
    enum { SOMETIMES=64 }; /* these look at all of them */
    if(images->placement_count%SOMETIMES==0) km_images_forget_history(images);
    if(images->placement_count>=KM_PLACEMENTS_MAX) km_images_drop_places(images,is_old,NULL,false);
    if(images->placement_count==images->placement_capacity) {
        images->placement_capacity=images->placement_capacity?images->placement_capacity*2:8;
        images->placements=km_realloc(images->placements,images->placement_capacity,sizeof(KmPlacement));
    }
    KmPlacement *to=&images->placements[images->placement_count++]; *to=*p; to->place=km_image_next_serial(); to->dead=to->orphan=false;
    km_image_ref(to->image); ++to->image->placed; changed(images); return to;
}
static int64_t row_of(const KmImages *images, const KmPlacement *p) { return (int32_t)(p->line-added_of(images)); }
static bool is_forgotten(const KmImages *images, const KmPlacement *p, const void *history) {
    return !p->holders && !p->parent && row_of(images,p)+p->how.rows-p->cut_bottom<=-(int64_t)*(const unsigned *)history && p->how.rows;
}
void km_images_forget_history(KmImages *images) {
    if(!images->screen || !images->placement_count) return;
    unsigned history=km_grid_keeps_history(images->screen->grid)?km_grid_history(images->screen->grid):0;
    km_images_drop_places(images,is_forgotten,&history,false);
}

/* ---- the text moves */
void km_images_scroll(KmScreen *s, unsigned top, unsigned bottom, int lines) {
    KmImages *images=s->images; if(!images || !images->placement_count) return;
    bool whole=!top && bottom==s->rows-1,history=km_grid_keeps_history(s->grid) && lines>0,gone=false;
    if(whole && history) return; /* they stay with their lines */
    uint32_t added=km_grid_counters(s->grid).added;
    for(size_t i=0;i<images->placement_count;++i) {
        KmPlacement *p=&images->placements[i]; if(p->holders || p->parent || !p->how.rows) continue;
        int64_t y=(int32_t)(p->line-added),first=y+p->cut_top,end=y+p->how.rows-p->cut_bottom;
        if(whole) {
            y-=lines;
            if(end-lines<=0 && lines>0) gone=p->dead=true;
            else if(first-lines>=s->rows) gone=p->dead=true;
        } else if(first>=top && end<=(int64_t)bottom+1) { /* only what is inside moves, and is cut there for good */
            y-=lines; first-=lines; end-=lines;
            if(first<top) p->cut_top+=(unsigned)(top-first);
            if(end>(int64_t)bottom+1) p->cut_bottom+=(unsigned)(end-bottom-1);
            if((uint64_t)p->cut_top+p->cut_bottom>=p->how.rows) gone=p->dead=true;
        }
        p->line=(uint32_t)(y+added+(history?(unsigned)lines:0));
    }
    if(gone) sweep(images,false);
    changed(images);
}
static bool is_visible(const KmImages *images, const KmPlacement *p, const void *all_too) {
    int64_t x,y; if(!km_placement_position(images,p,&x,&y)) return false;
    return *(const bool *)all_too || (y+p->how.rows-p->cut_bottom>0 && y<images->screen->rows);
}
void km_images_clear(KmScreen *s, bool history) {
    KmImages *images=s->images; if(!images) return;
    km_images_drop_places(images,is_visible,&history,true);
    for(size_t i=images->images.count;i-->0;) {
        KmImage *image=images->images.items[i]; if(!image->placed) { km_images_drop(images,image); if(i>images->images.count) i=images->images.count; }
    }
}

/* ---- the lines are arranged anew */
void km_images_to_lines(KmImages *images, const KmGrid *g) {
    if(!images) return;
    for(size_t i=0;i<images->placement_count;++i) {
        KmPlacement *p=&images->placements[i]; p->line=p->line-added_of(images)+km_grid_history(g);
    }
}
void km_images_from_lines(KmImages *images, const KmGrid *g, unsigned lost) {
    if(!images) return;
    for(size_t i=0;i<images->placement_count;++i) {
        KmPlacement *p=&images->placements[i]; p->line=p->line-lost-km_grid_history(g)+added_of(images);
    }
}
typedef struct { unsigned row; size_t place; } Start;
static int by_row(const void *a, const void *b) {
    const Start *x=a,*y=b; return x->row<y->row?-1:x->row>y->row;
}
void km_images_reflow(KmImages *images, KmGrid *g, unsigned cols, unsigned *cx, unsigned *row) {
    size_t n=images?images->placement_count:0; if(!n) { km_grid_reflow(g,cols,cx,row); return; }
    Start *starts=km_realloc(NULL,n,sizeof(*starts)); unsigned *rows=km_realloc(NULL,n,sizeof(*rows)),last=km_grid_history(g)+km_grid_rows(g)-1;
    /* A row outside the grid keeps its distance to the edge. */
    for(size_t i=0;i<n;++i) { int32_t at=(int32_t)images->placements[i].line; starts[i]=(Start){at<0?0:(unsigned)at>last?last:(unsigned)at,i}; }
    qsort(starts,n,sizeof(*starts),by_row);
    for(size_t i=0;i<n;++i) rows[i]=starts[i].row;
    km_grid_reflow_rows(g,cols,cx,row,rows,n);
    for(size_t i=0;i<n;++i) images->placements[starts[i].place].line+=rows[i]-starts[i].row;
    km_free(starts); km_free(rows);
}
