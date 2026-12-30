/* SPDX-License-Identifier: MIT */
/* Which part of each image a client sees. */
#include "compose_internal.h"
#include "graphics.h"
#include "sixel.h"
#include "utf8.h"
#include <stdlib.h>
#include <string.h>

enum { BOXES_MAX=512, PARTS_MAX=2048 };
typedef struct { unsigned x,y,cols,rows; } Box; /* cells of the client, all of one pane */

/* The place of the client where the pane's first cell would be. */
static int64_t left_of(const Map *m, const KmScenePane *p) { return (int64_t)p->x-(int)m->scene->view_x; }
static int64_t top_of(const Map *m, const KmScenePane *p) { return (int64_t)p->y-(int)m->scene->view_y+m->top; }

/* What is seen of a pane, as few boxes: equal runs in rows that follow each other are one. */
static size_t find_boxes(const Map *m, unsigned pane, Box *boxes) {
    size_t count=0,open=0; /* boxes[open..count) reach down to the row above */
    for(unsigned y=0;y<m->rows;++y) {
        const MapCell *row=&m->cells[(size_t)y*m->cols]; size_t first=count,at=open;
        for(unsigned x=0,end;x<m->cols;x=end) {
            bool mine=row[x].kind==MAP_PANE && row[x].owner==pane;
            for(end=x+1;end<m->cols && (row[end].kind==MAP_PANE && row[end].owner==pane)==mine;) ++end;
            if(!mine) continue;
            if(count==BOXES_MAX) return count;
            boxes[count++]=(Box){x,y,end-x,1};
        }
        bool same=count-first==first-open && count>first;
        for(size_t i=first;i<count && same;++i,++at) same=boxes[i].x==boxes[at].x && boxes[i].cols==boxes[at].cols;
        if(same) { for(size_t i=open;i<first;++i) ++boxes[i].rows; count=first; }
        else open=first;
    }
    return count;
}
/* Adds what the boxes show of a rectangle of the pane, whose first cell is at x,y of the client. */
static void add_parts(KmFrame *f, const Box *boxes, size_t count, KmFrameImage part, int64_t x, int64_t y, unsigned cut_top, unsigned cut_bottom) {
    int64_t top=y+cut_top,bottom=y+part.how.rows-cut_bottom,right=x+part.how.cols;
    for(size_t i=0;i<count && f->image_count<PARTS_MAX;++i) {
        const Box *b=&boxes[i]; int64_t x0=x>b->x?x:b->x,y0=top>b->y?top:b->y,x1=right,y1=bottom;
        if(x1>(int64_t)b->x+b->cols) x1=(int64_t)b->x+b->cols;
        if(y1>(int64_t)b->y+b->rows) y1=(int64_t)b->y+b->rows;
        if(x0>=x1 || y0>=y1) continue;
        KmFrameImage *to=km_frame_add_image(f); *to=part;
        to->x=(unsigned)x0; to->y=(unsigned)y0; to->cols=(unsigned)(x1-x0); to->rows=(unsigned)(y1-y0);
        to->from_x=(unsigned)(x0-x); to->from_y=(unsigned)(y0-y);
    }
}

/* A terminal without images gets a box of text, as from tmux: only its first line starts where the image does. tmux writes
 * the others from the left side of the terminal, even over other panes; here they stay in the pane. */
static void draw_box(const Map *m, unsigned pane, const KmSixelPlace *p, KmFrame *f, bool *overlaid, int64_t left, int64_t y) {
    char *text=km_images_sixel_text(p->cols,p->rows),*line=text;
    for(unsigned row=0;row<p->rows;++row) {
        size_t n=strcspn(line,"\n"); int64_t at=y+row,x=row?left:left+p->x;
        for(size_t i=0;i<n;++i) {
            int64_t to=x+(int64_t)i; if(at<0 || at>=f->rows || to<0 || to>=f->cols) continue;
            const MapCell *c=&m->cells[(size_t)at*m->cols+(size_t)to]; if(c->kind!=MAP_PANE || c->owner!=pane) continue;
            f->changed[at]=overlaid[at]=true;
            KmCell cell=KM_CELL_DEFAULT,*old=km_frame_cell(f,(unsigned)to,(unsigned)at); cell.text[0]=line[i];
            /* Half of a wide character cannot stay. */
            if(old->flags&KM_CELL_PADDING && to) for(int64_t k=to-1;k>=0;--k) {
                KmCell *before=km_frame_cell(f,(unsigned)k,(unsigned)at); if(before->width<2) break;
                bool half=!(before->flags&KM_CELL_PADDING); before->text[0]=' '; before->size=before->width=1; before->flags=0; if(half) break;
            }
            *old=cell;
            if(to+1<f->cols) { KmCell *next=km_frame_cell(f,(unsigned)to+1,(unsigned)at); if(next->flags&KM_CELL_PADDING) { next->text[0]=' '; next->size=next->width=1; next->flags=0; } }
        }
        line+=n+(line[n]!=0);
    }
    km_free(text);
}
static void add_sixels(const Map *m, unsigned pane, const KmImages *images, KmFrame *f, bool *overlaid, const Box *boxes, size_t count, int64_t x, int64_t y) {
    for(size_t i=0;i<images->sixels.count;++i) {
        const KmSixelPlace *p=images->sixels.items[i];
        if(!m->scene->shows) { draw_box(m,pane,p,f,overlaid,x,y+p->y); continue; }
        KmFrameImage part={.image=p->image,.place=p->place,.pane=pane,.how={.cols=p->cols,.rows=p->rows,.width=p->image->width,.height=p->image->height}};
        km_sixel_cell_size(p->image->sixel,&part.how.cell_width,&part.how.cell_height);
        add_parts(f,boxes,count,part,x+p->x,y+p->y,0,0);
    }
}

/* Placeholders. A cell says which image, placement, row and column it shows; what it leaves out follows from the
 * one before it. */
typedef struct { bool on; int32_t fg,us; unsigned row,col,high; } Holder;
static uint32_t colour_number(int32_t c) {
    if(c<0) return 0;
    if(c&KM_COLOUR_RGB) return (uint32_t)c&0xffffff;
    if(c&KM_COLOUR_256) return (uint32_t)c&0xff;
    return c>=90 && c<=97?(uint32_t)c-82:c<8?(uint32_t)c:0;
}
static Holder read_holder(const KmCell *c, const Holder *before) {
    Holder h={.fg=c->fg,.us=c->us}; uint32_t code; size_t at=0; int given[3]={-1,-1,-1};
    int n=c->size && !(c->flags&KM_CELL_PADDING)?km_utf8_decode(c->text,c->size,&code):0; if(n<1 || code!=KM_HOLDER) return h;
    h.on=true; at=(size_t)n;
    for(unsigned i=0;i<3 && at<c->size;++i) { n=km_utf8_decode(c->text+at,c->size-at,&code); if(n<1) break; given[i]=km_holder_number(code); at+=(size_t)n; }
    bool next=before->on && before->fg==h.fg && before->us==h.us && (given[0]<0 || (unsigned)given[0]==before->row) &&
        (given[1]<0 || (unsigned)given[1]==before->col+1) && (given[2]<0 || (unsigned)given[2]==before->high);
    h.row=given[0]>=0?(unsigned)given[0]:next?before->row:0; h.col=given[1]>=0?(unsigned)given[1]:next?before->col+1:0;
    h.high=given[2]>=0?(unsigned)given[2]:next?before->high:0; return h;
}
/* The frame's image for a placeholder, plus 1. */
static size_t holder_image(KmFrame *f, const KmImages *images, unsigned pane, const Holder *h, size_t first) {
    uint32_t id=colour_number(h->fg)|(h->high&0xff)<<24,place=colour_number(h->us);
    for(size_t i=0;id && i<images->placement_count;++i) {
        const KmPlacement *p=&images->placements[i];
        if(!p->holders || p->image->id!=id || p->image->gone || (place && p->id!=place)) continue;
        for(size_t n=first;n<f->image_count;++n) if(f->images[n].holders && f->images[n].place==p->place) return n+1;
        if(f->image_count>=PARTS_MAX) return 0;
        *km_frame_add_image(f)=(KmFrameImage){.image=p->image,.place=p->place,.how=p->how,.holders=true,.pane=pane}; return f->image_count;
    }
    return 0;
}
static void mark_holders(const Map *m, unsigned pane, const KmImages *images, KmFrame *f, bool *overlaid, const Box *boxes, size_t count, int64_t left, int64_t top) {
    const KmScreen *s=m->scene->panes[pane].screen; unsigned history=km_grid_history(s->grid); size_t first=f->image_count; bool any=false;
    for(size_t i=0;i<images->placement_count && !any;++i) any=images->placements[i].holders;
    for(size_t i=0;i<count && any;++i) for(unsigned y=boxes[i].y;y<boxes[i].y+boxes[i].rows;++y) {
        int64_t row=(int64_t)y-top,from=(int64_t)boxes[i].x-left; Holder before={0}; size_t image=0; Holder known={0};
        if(row<0 || row>=s->rows || from<0) continue;
        for(int64_t x=0;x<from+boxes[i].cols && x<s->cols;++x) {
            KmCell c; km_grid_get(s->grid,(unsigned)x,history+(unsigned)row,&c); Holder h=read_holder(&c,&before); before=h;
            if(!h.on || x<from || h.row>=KM_HOLDER_MARKS || h.col>=KM_HOLDER_MARKS) continue;
            if(!known.on || known.fg!=h.fg || known.us!=h.us || known.high!=h.high) { known=h; image=holder_image(f,images,pane,&h,first); }
            if(!image) continue; /* it may belong to an image that went to the terminal without us */
            f->changed[y]=overlaid[y]=true;
            KmCell *to=km_frame_cell(f,(unsigned)(x+left),y); char *text=to->text; size_t n=km_utf8_encode(KM_HOLDER,text);
            n+=km_utf8_encode(km_holder_mark(h.row),text+n); n+=km_utf8_encode(km_holder_mark(h.col),text+n);
            to->size=(uint8_t)n; to->width=1; to->flags=KM_CELL_IMAGE; to->fg=(int32_t)image; to->us=KM_COLOUR_DEFAULT; to->attr=0; to->link=0;
        }
    }
}

/* An image can hang on another that placeholders show: then it is where the first of their rows and columns would be. */
static bool find_holders(const KmScreen *s, const KmPlacement *p, int64_t *x, int64_t *y) {
    unsigned history=km_grid_history(s->grid); bool found=false;
    for(unsigned row=0;row<s->rows;++row) {
        Holder before={0};
        for(unsigned col=0;col<s->cols;++col) {
            KmCell c; km_grid_get(s->grid,col,history+row,&c); Holder h=read_holder(&c,&before); before=h; if(!h.on) continue;
            uint32_t place=colour_number(h.us); if((colour_number(h.fg)|(h.high&0xff)<<24)!=p->image->id || (place && place!=p->id)) continue;
            int64_t left=(int64_t)col-h.col,top=(int64_t)row-h.row;
            if(!found || left<*x) *x=left;
            if(!found || top<*y) *y=top;
            found=true;
        }
    }
    return found;
}
/* Where such a parent was found. Each search looks at the whole screen, so there are only so many in a frame. */
enum { SEARCHES_MAX=16 };
typedef struct { size_t count; struct { const KmPlacement *of; bool found; int64_t x,y; } known[SEARCHES_MAX]; } Searches;
static bool find_position(const KmImages *images, const KmScreen *s, const KmPlacement *p, Searches *searches, int64_t *x, int64_t *y) {
    int64_t dx,dy; const KmPlacement *root=p->parent?km_placement_root(images,p,&dx,&dy):NULL;
    if(!root || !root->holders) return km_placement_position(images,p,x,y);
    size_t i=0; while(i<searches->count && searches->known[i].of!=root) ++i;
    if(i==SEARCHES_MAX) return false;
    if(i==searches->count) { searches->known[i].of=root; searches->known[i].found=find_holders(s,root,&searches->known[i].x,&searches->known[i].y); ++searches->count; }
    *x=searches->known[i].x+dx; *y=searches->known[i].y+dy; return searches->known[i].found;
}
/* At the same height the later image is on top. The specification says the one with the higher id, but Kitty does it this
 * way; and in the terminal, too, what is sent later is on top. */
static int by_height(const void *a, const void *b) {
    const KmFrameImage *x=a,*y=b;
    if(x->how.z!=y->how.z) return x->how.z<y->how.z?-1:1;
    if(x->image!=y->image) return x->image->order<y->image->order?-1:1;
    if(x->place!=y->place) return x->place<y->place?-1:1;
    return x->y!=y->y?(x->y<y->y?-1:1):x->x<y->x?-1:x->x>y->x;
}
/* Rows of the frame it writes to are noted in overlaid: their text has to come back before the next time. */
void compose_images(const Map *m, KmFrame *f, bool *overlaid) {
    const KmScene *s=m->scene; Box *boxes=NULL; size_t panes=s->pane_count<MAP_NOBODY?s->pane_count:MAP_NOBODY-1;
    f->image_count=0;
    for(unsigned i=0;i<panes;++i) {
        const KmScenePane *p=&s->panes[i]; const KmImages *images=p->images;
        if(!images || (!images->sixels.count && !images->placement_count)) continue;
        if(!boxes) boxes=km_realloc(NULL,BOXES_MAX,sizeof(*boxes));
        int64_t left=left_of(m,p),top=top_of(m,p); size_t count=find_boxes(m,i,boxes),first=f->image_count;
        if(s->shows&KM_SHOWS_KITTY) {
            mark_holders(m,i,images,f,overlaid,boxes,count,left,top); first=f->image_count; /* cells have their numbers */ Searches searches={0};
            for(size_t n=0;n<images->placement_count;++n) {
                const KmPlacement *place=&images->placements[n]; int64_t x,y;
                if(place->image->gone || !place->how.width || !place->how.height || !find_position(images,p->screen,place,&searches,&x,&y)) continue;
                const KmFrameImage part={.image=place->image,.place=place->place,.how=place->how,.pane=i};
                add_parts(f,boxes,count,part,left+x+p->images_x,top+y+p->images_y,place->cut_top,place->cut_bottom);
            }
            if(f->image_count>first+1) qsort(f->images+first,f->image_count-first,sizeof(*f->images),by_height);
        }
        add_sixels(m,i,images,f,overlaid,boxes,count,left+p->images_x,top+p->images_y);
    }
    km_free(boxes);
}
