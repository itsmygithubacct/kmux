/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
/* The images a terminal shows. Those of the Kitty protocol stay where they are put, so only what differs is sent.
 * Their data goes out in pieces. Until all of an image is there, what was at its place before stays. */
#include "tty_internal.h"
#include "colour.h"
#include "sixel.h"
#include "utf8.h"
#include <string.h>

enum { QUESTION=0xfffff, FIRST_IMAGE=0x100000, IMAGE_NUMBERS=0xe00000, PLACE_NUMBERS=0xffffff,
       PIECE=24*1024,          /* bytes that go out at once; what other panes show waits for them in a slow terminal */
       CHUNK=3072,             /* bytes in one escape sequence, before base64 */
       KEPT_MAX=256, KEPT_BYTES=192*1024*1024, /* pixels of images that are not shown now */
       TRIES=3, STOPS=2, PANES=64 };

/* An image of ours in the terminal. */
typedef struct {
    KmImage *image; uint32_t id; uint64_t sent,controlled; /* the last step and state it has */
    bool ready,failed,wanted; unsigned tries,stops; size_t bytes; uint64_t used;
    int64_t x,y; KmImagePlace how; unsigned pane; /* where it was wanted last */
} Sent;
typedef struct { KmFrameImage part; Sent *sent; uint32_t id; bool lost,seen; } Put;   /* a placement there */
typedef struct { uint64_t image; KmFrameImage part; bool draw,seen,lost; } Drawn;          /* a Sixel image there */
struct KmTtyImages {
    KmList sent; Put *puts; size_t put_count,put_capacity; Drawn *drawn; size_t drawn_count,drawn_capacity;
    KmFrameImage *wanted; size_t wanted_count; bool still; /* of the frame being drawn; still: leave all as it is */
    struct { int32_t image,place; } *holders; size_t holder_count;
    uint32_t next_image,next_place; uint64_t tick,served[PANES];
    /* What goes out now. */
    Sent *sending; KmImageStep step; bool whole; size_t at; uint64_t serial;
    bool news; /* all of an image went out since the last frame, so the next one shows it */
};
typedef struct KmTtyImages Images;

static Images *images_of(KmTty *t) {
    if(!t->images) { t->images=km_alloc(sizeof(*t->images)); t->images->next_place=1; }
    return t->images;
}
static bool takes_kitty(const KmTty *t) { return km_tty_has_feature(t,"kitty"); }
static bool takes_sixel(const KmTty *t) { return t->cell_width && t->cell_height && (km_tty_has(t,KM_TTYC_SXL) || km_tty_has_feature(t,"sixel")); }
void km_tty_cell_size(KmTty *t, unsigned width, unsigned height) { t->cell_width=width; t->cell_height=height; }
unsigned km_tty_shows(const KmTty *t) { return (takes_sixel(t)?1u:0u)|(takes_kitty(t)?2u:0u); }

/* ---- data */
static Sent *find_sent(const Images *s, const KmImage *image) {
    for(size_t i=0;i<s->sent.count;++i) { Sent *n=s->sent.items[i]; if(n->image==image) return n; }
    return NULL;
}
static uint32_t new_image_id(Images *s) {
    for(;;) {
        uint32_t id=FIRST_IMAGE+s->next_image++%IMAGE_NUMBERS; bool used=false;
        for(size_t i=0;i<s->sent.count && !used;++i) used=((Sent *)s->sent.items[i])->id==id;
        if(!used) return id;
    }
}
static Sent *add_sent(Images *s, KmImage *image) {
    Sent *n=km_alloc(sizeof(*n)); n->image=km_image_ref(image); n->id=new_image_id(s); km_list_add(&s->sent,n); return n;
}
static uint64_t last_serial(const KmImage *image) {
    if(image->sixel) return image->serial;
    uint64_t last=0; for(size_t i=0;i<image->step_count;++i) if(image->steps[i].serial>last) last=image->steps[i].serial;
    return last;
}
static bool is_behind(const Sent *n) { return !n->failed && !n->image->gone && (!n->ready || last_serial(n->image)>n->sent); }

static void end_sending(Images *s) { if(s->sending) km_blob_unref(s->step.data); s->sending=NULL; s->step.data=NULL; }
/* The next step of an image that the terminal does not have. */
static bool begin_step(Images *s, Sent *n) {
    const KmImage *image=n->image; const KmImageStep *next=NULL;
    if(image->sixel) {
        uint8_t *pixels=km_sixel_rgba(image->sixel); s->step=(KmImageStep){.kind=KM_STEP_ROOT,.data=km_blob_new(pixels,(size_t)image->width*image->height*4),
            .format=KM_PIXELS_RGBA,.width=image->width,.height=image->height};
        km_free(pixels); s->serial=image->serial; s->whole=true;
    } else {
        for(size_t i=0;i<image->step_count;++i) { /* they are in the order in which they were made */
            const KmImageStep *step=&image->steps[i];
            if((n->ready?step->serial>n->sent:step->kind==KM_STEP_ROOT) && !next) next=step;
        }
        if(!next) return false;
        /* Whole: it is new to the terminal. Otherwise its data replaces what the frame had there. */
        s->step=*next; km_blob_ref(s->step.data); s->serial=next->serial; s->whole=!n->ready || next->created>n->sent;
    }
    s->sending=n; s->at=0; return true;
}
static void put_number(KmTty *t, const char *key, unsigned value) { if(value) km_buf_printf(t->out,",%s=%u",key,value); }
static void step_header(KmTty *t, const Images *s) {
    const KmImageStep *step=&s->step; const Sent *n=s->sending; KmBuf *out=t->out;
    if(step->kind==KM_STEP_ROOT && s->whole) km_buf_printf(out,"\033_Ga=t,q=1,i=%u,f=%u",n->id,step->format);
    else {
        km_buf_printf(out,"\033_Ga=f,q=1,i=%u,f=%u",n->id,step->format);
        if(!(s->whole && step->fresh)) put_number(t,"r",step->frame); else put_number(t,"c",step->base);
        if(!s->whole || step->replace) km_buf_add_string(out,",X=1");
        put_number(t,"x",step->x); put_number(t,"y",step->y); put_number(t,"Y",step->background);
        if(step->gap) km_buf_printf(out,",z=%d",step->gap);
    }
    if(step->format!=KM_PIXELS_PNG) km_buf_printf(out,",s=%u,v=%u",step->width,step->height);
    if(step->compressed) { km_buf_add_string(out,",o=z"); if(step->size) km_buf_printf(out,",S=%zu",step->size); }
}
static void add_base64(KmBuf *out, const uint8_t *p, size_t n) {
    static const char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint8_t *to=km_buf_reserve(out,(n+2)/3*4);
    for(size_t i=0;i<n;i+=3) {
        size_t left=n-i; uint32_t v=(uint32_t)p[i]<<16|(left>1?(uint32_t)p[i+1]<<8:0)|(left>2?p[i+2]:0);
        *to++=(uint8_t)digits[v>>18]; *to++=(uint8_t)digits[v>>12&63];
        *to++=(uint8_t)(left>1?digits[v>>6&63]:'='); *to++=(uint8_t)(left>2?digits[v&63]:'=');
    }
    out->end+=(n+2)/3*4;
}
/* Sends up to most bytes of the current step. True if that was the last of it. */
static bool send_piece(KmTty *t, size_t most) {
    Images *s=t->images; const KmImageStep *step=&s->step; Sent *n=s->sending; size_t start=km_buf_length(t->out);
    if(step->kind==KM_STEP_COMPOSE)
        km_buf_printf(t->out,"\033_Ga=c,q=1,i=%u,r=%u,c=%u,x=%u,y=%u,X=%u,Y=%u,w=%u,h=%u,C=%d\033\\",n->id,step->base,step->frame,
                      step->x,step->y,step->from_x,step->from_y,step->width,step->height,step->replace);
    else if(step->kind==KM_STEP_REMOVE) km_buf_printf(t->out,"\033_Ga=d,d=f,q=1,i=%u,r=%u\033\\",n->id,step->frame);
    else {
        size_t size=step->data->size;
        do {
            size_t part=size-s->at<CHUNK?size-s->at:CHUNK; bool more=s->at+part<size;
            if(!s->at) step_header(t,s); else km_buf_add_string(t->out,step->kind==KM_STEP_ROOT && s->whole?"\033_Gq=1":"\033_Ga=f,q=1");
            km_buf_printf(t->out,",m=%d;",more); add_base64(t->out,step->data->bytes+s->at,part); km_buf_add_string(t->out,"\033\\");
            s->at+=part;
        } while(s->at<size && km_buf_length(t->out)-start<most);
        if(s->at<size) return false;
    }
    n->ready=true; n->sent=s->serial; n->bytes=(size_t)n->image->width*n->image->height*4*(n->image->frames+1);
    s->served[n->pane%PANES]=++s->tick; end_sending(s); return true;
}

/* The image that comes next: of the pane that has waited longest. */
static Sent *choose_next(Images *s) {
    Sent *best=NULL;
    for(size_t i=0;i<s->sent.count;++i) {
        Sent *n=s->sent.items[i]; if(!n->wanted || !is_behind(n)) continue;
        if(!best || s->served[n->pane%PANES]<s->served[best->pane%PANES]) best=n;
    }
    return best;
}
bool km_tty_sending(const KmTty *t) { return t->started && t->images && (t->images->sending || t->images->news); }
bool km_tty_send(KmTty *t) {
    if(!km_tty_sending(t)) return false;
    if(t->images->sending && send_piece(t,PIECE)) t->images->news=true;
    return t->images->news;
}

/* ---- removing */
static void forget_puts(Images *s, const Sent *n) {
    size_t kept=0;
    for(size_t i=0;i<s->put_count;++i) if(s->puts[i].sent!=n) s->puts[kept++]=s->puts[i];
    s->put_count=kept;
}
static void drop_sent(Images *s, Sent *n) {
    if(s->sending==n) end_sending(s);
    forget_puts(s,n); km_list_remove(&s->sent,n); km_image_unref(n->image); km_free(n);
}
/* Any deletion ends an upload in the terminal. So let it finish if that is quick; or stop it, but not every time. */
static bool may_delete(KmTty *t) {
    Images *s=t->images; Sent *n=s->sending; if(!n) return true;
    if(!s->step.data || s->step.data->size-s->at<=PIECE/2) { send_piece(t,SIZE_MAX); return true; }
    if(n->stops>=STOPS) return false; /* also if there is a newer one, or a film would never be seen */
    ++n->stops; end_sending(s); return true;
}
static void delete_image(KmTty *t, Sent *n) { km_buf_printf(t->out,"\033_Ga=d,d=I,q=2,i=%u\033\\",n->id); drop_sent(t->images,n); }

/* ---- where things go */
/* One dimension of the part of a picture in some cells. All in pixels of the pane that placed it. */
typedef struct { double shown,at; } Span; /* length and start of the whole picture there */
static void spans(const KmImagePlace *p, Span *x, Span *y) {
    double w=p->width,h=p->height; *x=(Span){w,p->left}; *y=(Span){h,p->top}; if(!p->width || !p->height) return;
    double box_w=(double)p->asked_cols*p->cell_width,box_h=(double)p->asked_rows*p->cell_height;
    if(p->asked_cols && p->asked_rows) { /* it keeps its shape in the middle of the box */
        double scale=box_w/w<box_h/h?box_w/w:box_h/h; *x=(Span){w*scale,p->left+(box_w-w*scale)/2}; *y=(Span){h*scale,p->top+(box_h-h*scale)/2};
    } else if(p->asked_cols) { x->shown=box_w; y->shown=h*box_w/w; }
    else if(p->asked_rows) { y->shown=box_h; x->shown=w*box_h/h; }
}
typedef struct { unsigned from,size,cells,skip,offset; double shown,room; } Cut; /* in the image; cells, and where they start; pixels, and how many there may be */
static bool cut_span(Span s, unsigned from, unsigned size, unsigned cell, unsigned first, unsigned count, bool natural, Cut *out) {
    double start=(double)first*cell,end=start+(double)count*cell,a=s.at>start?s.at:start,b=s.at+s.shown<end?s.at+s.shown:end;
    if(b<=a || s.shown<=0 || !cell) return false;
    double scale=size/s.shown; unsigned left=(unsigned)((a-s.at)*scale+0.5),right=(unsigned)((b-s.at)*scale+0.5);
    if(right>size) right=size;
    if(left>=right) { if(left) left=right-1; else right=1; }
    out->from=from+left; out->size=right-left;
    double skip=(a-start)/cell; out->skip=(unsigned)skip; out->offset=natural?(unsigned)(a-start)%cell:0;
    if(!natural) { out->skip=(unsigned)(skip+0.5); if(out->skip>=count) out->skip=count-1; }
    unsigned cells=(unsigned)((b-a)/cell+0.5); if(!cells) cells=1;
    out->cells=cells>count-out->skip?count-out->skip:cells; out->shown=b-a; out->room=(double)(count-out->skip)*cell; return true;
}
static double distance(double a, double b) { return a<b?b-a:a-b; }
/* If the program gave only one dimension, the other one need not be whole cells. True if leaving it to the terminal, which
 * keeps the shape of the part, comes closer to the right size. */
static bool leave_out(const Cut *given, unsigned given_cell, const Cut *other, unsigned cell) {
    double size=(double)other->size*given->cells*given_cell/given->size; return size<=other->room && distance(size,other->shown)<distance((double)other->cells*cell,other->shown);
}
static void send_put(KmTty *t, Put *put) {
    const KmFrameImage *f=&put->part; const KmImagePlace *p=&f->how; KmBuf *out=t->out; put->lost=false;
    if(f->holders) {
        km_buf_printf(out,"\033_Ga=p,U=1,q=1,i=%u,p=%u",put->sent->id,put->id);
        put_number(t,"c",p->cols); put_number(t,"r",p->rows); put_number(t,"x",p->x); put_number(t,"y",p->y);
        put_number(t,"w",p->width); put_number(t,"h",p->height); km_buf_add_string(out,"\033\\"); return;
    }
    unsigned width=t->cell_width?t->cell_width:p->cell_width,height=t->cell_height?t->cell_height:p->cell_height,x=f->x,y=f->y;
    bool same=width==p->cell_width && height==p->cell_height,whole=!f->from_x && !f->from_y && f->cols==p->cols && f->rows==p->rows;
    unsigned from_x=p->x,from_y=p->y,w=p->width,h=p->height,left=p->left,top=p->top,cols=p->asked_cols,rows=p->asked_rows;
    if(!same || !whole) {
        bool natural=same && !cols && !rows; Span across,down; Cut a,b; spans(p,&across,&down);
        if(!cut_span(across,p->x,p->width,p->cell_width,f->from_x,f->cols,natural,&a) ||
           !cut_span(down,p->y,p->height,p->cell_height,f->from_y,f->rows,natural,&b)) return; /* only its empty border is seen */
        x+=a.skip; y+=b.skip; from_x=a.from; from_y=b.from; w=a.size; h=b.size; left=a.offset; top=b.offset;
        bool no_rows=same && cols && !rows && leave_out(&a,width,&b,height),no_cols=same && rows && !cols && leave_out(&b,height,&a,width);
        cols=natural || no_cols?0:a.cells; rows=natural || no_rows?0:b.cells;
    }
    if(x>=t->cols || y>=t->rows) return;
    km_tty_move(t,x,y);
    km_buf_printf(out,"\033_Ga=p,C=1,q=1,i=%u,p=%u",put->sent->id,put->id);
    put_number(t,"x",from_x); put_number(t,"y",from_y); put_number(t,"w",w); put_number(t,"h",h);
    put_number(t,"X",left); put_number(t,"Y",top); put_number(t,"c",cols); put_number(t,"r",rows);
    if(p->z) km_buf_printf(out,",z=%d",p->z);
    km_buf_add_string(out,"\033\\");
}
static void send_state(KmTty *t, Sent *n) {
    const KmImage *image=n->image; if(image->gone || n->controlled==image->controlled || !n->ready || n->sent!=last_serial(image)) return;
    for(unsigned i=0;i<image->frames;++i) if(image->gaps[i]) km_buf_printf(t->out,"\033_Ga=a,q=1,i=%u,r=%u,z=%d\033\\",n->id,i+1,image->gaps[i]);
    if(image->state || image->loops || image->current) {
        km_buf_printf(t->out,"\033_Ga=a,q=1,i=%u",n->id); put_number(t,"s",image->state); put_number(t,"v",image->loops);
        put_number(t,"c",image->current); km_buf_add_string(t->out,"\033\\");
    }
    n->controlled=image->controlled;
}

/* ---- a frame */
static bool same_place(const KmImagePlace *a, const KmImagePlace *b) {
    return a->cols==b->cols && a->rows==b->rows && a->x==b->x && a->y==b->y && a->width==b->width && a->height==b->height && a->left==b->left &&
        a->top==b->top && a->asked_cols==b->asked_cols && a->asked_rows==b->asked_rows && a->cell_width==b->cell_width && a->cell_height==b->cell_height && a->z==b->z;
}
static bool same_part(const KmFrameImage *a, const KmFrameImage *b) {
    return a->x==b->x && a->y==b->y && a->cols==b->cols && a->rows==b->rows && a->from_x==b->from_x && a->from_y==b->from_y &&
        a->holders==b->holders && same_place(&a->how,&b->how);
}
/* The newest image that is there and was wanted at the place of one that is not there yet. */
static Sent *stand_in(const Images *s, const KmFrameImage *part) {
    int64_t x=(int64_t)part->x-part->from_x,y=(int64_t)part->y-part->from_y; Sent *best=NULL;
    for(size_t i=0;i<s->sent.count;++i) {
        Sent *n=s->sent.items[i]; if(!n->ready || n->failed || n->image==part->image || n->pane!=part->pane || n->x!=x || n->y!=y) continue;
        if(n->how.cols!=part->how.cols || n->how.rows!=part->how.rows || n->how.z!=part->how.z || n->image->serial>part->image->serial) continue;
        if(!best || n->image->serial>best->image->serial) best=n;
    }
    return best;
}
/* stands_in: the image stands in for a newer one, whose placement is new as well. It must stay the same one here, because
 * to delete the old one would end the upload of the newer image. */
static Put *find_put(Images *s, const Sent *n, const KmFrameImage *part, bool stands_in) {
    Put *other=NULL;
    for(size_t i=0;i<s->put_count;++i) {
        Put *p=&s->puts[i]; if(p->sent!=n || p->seen || (!stands_in && p->part.place!=part->place) || p->part.holders!=part->holders) continue;
        if(p->part.from_x==part->from_x && p->part.from_y==part->from_y) return p;
        if(!other) other=p;
    }
    return other;
}
/* The images of a pane come from the lowest to the highest. At the same z a terminal has what came later on top, but new
 * data for the lower one of two images comes later, too. Then the upper one, and what would be level with it, goes one
 * higher; but not to the other side of the text or of the backgrounds. */
typedef struct { bool on; unsigned pane; int64_t z; uint32_t id; } Height;
static int32_t find_height(Height *below, const KmFrameImage *part, uint32_t id) {
    int64_t z=part->how.z; const int64_t most=z<INT32_MIN/2?INT32_MIN/2-1:z<0?-1:INT32_MAX;
    if(below->on && below->pane==part->pane && below->z>=z) z=below->z+(id<below->id);
    if(z>most) z=most;
    *below=(Height){true,part->pane,z,id}; return (int32_t)z;
}
static bool want_kitty(KmTty *t, KmFrameImage part, size_t index, Height *below) {
    Images *s=t->images; Sent *n=find_sent(s,part.image); if(!n) n=add_sent(s,part.image);
    if(!part.holders || !n->wanted) { n->x=(int64_t)part.x-part.from_x; n->y=(int64_t)part.y-part.from_y; n->how=part.how; n->pane=part.pane; }
    bool stands_in=!n->ready; n->wanted=true; n->used=++s->tick;
    if(!n->ready) {
        if(part.holders) return false;
        n=stand_in(s,&part); if(!n) return false;
        n->used=++s->tick; part.how=n->how;
    }
    if(!part.holders) part.how.z=find_height(below,&part,n->id);
    Put *p=find_put(s,n,&part,stands_in); bool changed=!p || p->lost || !same_part(&p->part,&part);
    if(!p) {
        if(s->put_count==s->put_capacity) { s->put_capacity=s->put_capacity?s->put_capacity*2:16; s->puts=km_realloc(s->puts,s->put_capacity,sizeof(*s->puts)); }
        p=&s->puts[s->put_count++]; *p=(Put){.sent=n,.id=s->next_place}; s->next_place=s->next_place%PLACE_NUMBERS+1;
    }
    p->part=part; p->seen=true; p->lost=changed;
    if(part.holders) { s->holders[index].image=(int32_t)n->id; s->holders[index].place=(int32_t)p->id; }
    return changed || n->controlled!=n->image->controlled;
}
static bool want_sixel(KmTty *t, const KmFrameImage *part) {
    Images *s=t->images;
    for(size_t i=0;i<s->drawn_count;++i) {
        Drawn *d=&s->drawn[i]; if(d->image==part->image->serial && !d->seen && same_part(&d->part,part)) { d->part=*part; d->seen=true; return false; }
    }
    if(s->drawn_count==s->drawn_capacity) { s->drawn_capacity=s->drawn_capacity?s->drawn_capacity*2:16; s->drawn=km_realloc(s->drawn,s->drawn_capacity,sizeof(*s->drawn)); }
    s->drawn[s->drawn_count++]=(Drawn){part->image->serial,*part,true,true,false}; return true;
}
bool km_tty_images_begin(KmTty *t, const KmFrame *f) {
    Images *s=t->images; bool changed=false,sixel=takes_sixel(t),kitty=takes_kitty(t); if(!s && !f->image_count) return false;
    s=images_of(t); s->still=false;
    for(unsigned y=0;y<f->rows && y<t->rows;++y) if(f->kept[y]) s->still=true;
    if(s->still) return false;
    s->news=false;
    for(size_t i=0;i<s->sent.count;++i) ((Sent *)s->sent.items[i])->wanted=false;
    for(size_t i=0;i<s->put_count;++i) s->puts[i].seen=false;
    for(size_t i=0;i<s->drawn_count;++i) { s->drawn[i].seen=false; s->drawn[i].draw=s->drawn[i].lost; s->drawn[i].lost=false; }
    km_free(s->holders); s->holder_count=f->image_count; s->holders=km_alloc((f->image_count+1)*sizeof(*s->holders));
    Height below={0};
    for(size_t i=0;i<f->image_count;++i) {
        const KmFrameImage *part=&f->images[i];
        if(part->image->sixel && sixel) changed|=want_sixel(t,part); else if(kitty) changed|=want_kitty(t,*part,i,&below);
    }
    for(size_t i=0;i<s->put_count;++i) changed|=!s->puts[i].seen;
    size_t kept=0;
    for(size_t i=0;i<s->drawn_count;++i) {
        Drawn *d=&s->drawn[i]; if(d->seen) { s->drawn[kept++]=*d; continue; }
        /* Text is all that removes a Sixel image. */
        km_tty_mark(t,d->part.x,d->part.y,d->part.cols,d->part.rows); changed=true;
    }
    s->drawn_count=kept; return changed;
}
bool km_tty_images_in_text(const KmTty *t) { return t->images && t->images->drawn_count; }
void km_tty_images_wrote(KmTty *t, unsigned y) {
    Images *s=t->images; if(!s || s->still) return;
    for(size_t i=0;i<s->drawn_count;++i) { Drawn *d=&s->drawn[i]; if(y>=d->part.y && y<d->part.y+d->part.rows) d->draw=true; }
}
static void draw_sixel(KmTty *t, const KmFrameImage *part) {
    KmSixel *own=km_sixel_scale(part->image->sixel,t->cell_width,t->cell_height,part->from_x,part->from_y,part->cols,part->rows,false); if(!own) return;
    km_tty_reset_pen(t); km_tty_move(t,part->x,part->y);
    if(km_sixel_print(own,part->image->sixel,t->out)) t->cx=t->cy=KM_TTY_UNKNOWN;
    km_sixel_free(own);
}
/* What the terminal need not keep any longer. */
static void tidy(KmTty *t) {
    Images *s=t->images; size_t bytes=0,count=0;
    for(size_t i=s->sent.count;i-->0;) {
        Sent *n=s->sent.items[i]; bool used=n->wanted;
        for(size_t k=0;k<s->put_count && !used;++k) used=s->puts[k].sent==n;
        if(!used && !n->sent && s->sending!=n) { drop_sent(s,n); continue; }
        /* One that goes out now is finished, and then shown, even if there is a newer one already. */
        if(!used && n->image->gone && s->sending!=n && may_delete(t)) { delete_image(t,n); if(i>s->sent.count) i=s->sent.count; continue; }
        if(!used) { bytes+=n->bytes; ++count; }
    }
    while(bytes>KEPT_BYTES || count>KEPT_MAX) {
        Sent *old=NULL;
        for(size_t i=0;i<s->sent.count;++i) {
            Sent *n=s->sent.items[i]; bool used=n->wanted || n==s->sending;
            for(size_t k=0;k<s->put_count && !used;++k) used=s->puts[k].sent==n;
            if(!used && (!old || n->used<old->used)) old=n;
        }
        if(!old || !may_delete(t)) break;
        bytes-=old->bytes<bytes?old->bytes:bytes; --count; delete_image(t,old);
    }
}
void km_tty_images_end(KmTty *t) {
    Images *s=t->images; if(!s || s->still) return;
    for(size_t i=0;i<s->drawn_count;++i) if(s->drawn[i].draw) draw_sixel(t,&s->drawn[i].part);
    bool remove=false; for(size_t i=0;i<s->put_count;++i) if(!s->puts[i].seen) remove=true;
    for(size_t i=0;i<s->put_count;++i) if(s->puts[i].seen && s->puts[i].lost) send_put(t,&s->puts[i]);
    if(remove && may_delete(t)) {
        size_t kept=0;
        for(size_t i=0;i<s->put_count;++i) {
            Put *p=&s->puts[i]; if(p->seen) { s->puts[kept++]=*p; continue; }
            km_buf_printf(t->out,"\033_Ga=d,d=i,q=2,i=%u,p=%u\033\\",p->sent->id,p->id);
        }
        s->put_count=kept;
    }
    for(size_t i=0;i<s->sent.count;++i) { Sent *n=s->sent.items[i]; if(n->wanted) send_state(t,n); }
    tidy(t);
    if(!s->sending) { Sent *n=choose_next(s); if(n) begin_step(s,n); }
}
bool km_tty_holder(const KmTty *t, unsigned number, int32_t *image, int32_t *place) {
    const Images *s=t->images; if(!s || !number || number>s->holder_count || !s->holders[number-1].image) return false;
    *image=s->holders[number-1].image|KM_COLOUR_RGB; *place=s->holders[number-1].place|KM_COLOUR_RGB; return true;
}

/* ---- the terminal itself */
void km_tty_images_moved(KmTty *t, unsigned top, unsigned bottom) {
    if(t->images) for(size_t i=0;i<t->images->put_count;++i) {
        Put *p=&t->images->puts[i]; if(!p->part.holders && p->part.y<=bottom && p->part.y+p->part.rows>top) p->lost=true;
    }
}
void km_tty_images_unknown(KmTty *t) {
    Images *s=t->images; if(!s) return;
    for(size_t i=0;i<s->put_count;++i) s->puts[i].lost=true;
    for(size_t i=0;i<s->drawn_count;++i) s->drawn[i].lost=true;
}
void km_tty_forget_images(KmTty *t) {
    Images *s=t->images; if(!s) return;
    end_sending(s); s->drawn_count=0;
    if(t->started) for(size_t i=0;i<s->sent.count;++i) km_buf_printf(t->out,"\033_Ga=d,d=I,q=2,i=%u\033\\",((Sent *)s->sent.items[i])->id);
    while(s->sent.count) drop_sent(s,km_list_last(&s->sent));
}
void km_tty_images_stop(KmTty *t) { t->started=true; km_tty_forget_images(t); t->started=false; }
void km_tty_images_free(KmTty *t) {
    Images *s=t->images; if(!s) return;
    t->started=false; km_tty_forget_images(t); km_list_free(&s->sent); km_free(s->puts); km_free(s->drawn); km_free(s->holders); km_free(s); t->images=NULL;
}
void km_tty_images_ask(KmTty *t) {
    /* tmux and screen take this for a title. */
    if(!strncmp(t->term,"tmux",4) || !strncmp(t->term,"screen",6)) return;
    km_buf_printf(t->out,"\033_Gi=%u,s=1,v=1,a=q,t=d,f=24;AAAA\033\\",(unsigned)QUESTION);
}
int km_tty_images_reply(KmTty *t, const char *p, size_t n, size_t *size) {
    enum { ANSWER_MAX=1024 }; unsigned id=0; size_t i=5; int match=km_tty_match(p,n,"\033_Gi=");
    if(match) return match;
    for(;i<n && p[i]>='0' && p[i]<='9' && i<13;++i) id=id*10+(unsigned)(p[i]-'0');
    if(i==n) return 1;
    Images *s=t->images; Sent *sent=NULL;
    for(size_t k=0;s && k<s->sent.count;++k) if(((Sent *)s->sent.items[k])->id==id) sent=s->sent.items[k];
    if(id!=QUESTION && !(id>=FIRST_IMAGE && id<FIRST_IMAGE+IMAGE_NUMBERS)) return -1; /* a program's own, past us */
    const char *end=memmem(p+i,n-i,"\033\\",2); if(!end) return n>ANSWER_MAX?-1:1;
    *size=(size_t)(end-p)+2; const char *text=memchr(p+i,';',(size_t)(end-p)-i); bool good=text && end-text==3 && !memcmp(text,";OK",3);
    if(id==QUESTION) { if(good) km_tty_add_features(t,"RGB,usstyle,kitty"); return 0; }
    if(!sent || good || s->sending==sent) return 0;
    /* It may have dropped the image to make room. Send it again, but not for ever. */
    bool gone=text && end-text>7 && !memcmp(text,";ENOENT",7);
    forget_puts(s,sent); sent->ready=false; sent->sent=sent->controlled=0;
    if(!gone || ++sent->tries>=TRIES) sent->failed=true;
    if(t->host.features) t->host.features(t->data);
    return 0;
}
