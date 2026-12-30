/* SPDX-License-Identifier: MIT */
/* The commands of the Kitty graphics protocol, written from its specification. docs/images.md says what is different.
 * Everything here comes from a program and can be nonsense: numbers are checked before they are used, and sizes
 * are limited. */
#include "graphics.h"
#include "screen_draw.h"
#include <string.h>

typedef struct { KmScreen *screen; KmImages *images; const KmGraphicsPane *pane; KmBuf *out; KmGraphicsKeys k;
    bool other; uint32_t i,I; unsigned frame; /* the answer names these, not those of k; the frame it is about */ } Command;

/* ---- reading */
static bool read_number(const char *p, size_t n, bool sign, int64_t *out) {
    int64_t v=0; bool minus=sign && n && *p=='-'; size_t i=minus;
    if(i==n || n-i>10) return false;
    for(;i<n;++i) { if(p[i]<'0' || p[i]>'9') return false; v=v*10+(p[i]-'0'); }
    *out=minus?-v:v; return *out<=UINT32_MAX;
}
static bool read_key(KmGraphicsKeys *k, char key, const char *p, size_t n) {
    char *letter=key=='a'?&k->a:key=='t'?&k->t:key=='o'?&k->o:key=='d'?&k->d:NULL; int64_t v;
    if(letter) {
        static const char *const allowed[]={"tTqpdfac","dfts","z","aAiInNcCfFpPqQrRxXyYzZ"};
        if(n!=1 || !*p || !strchr(allowed[key=='a'?0:key=='t'?1:key=='o'?2:3],*p)) return false;
        *letter=*p; return true;
    }
    if(!read_number(p,n,key=='z' || key=='H' || key=='V',&v)) return false;
    uint32_t u=(uint32_t)v; int32_t s=v>INT32_MAX?INT32_MAX:v<INT32_MIN?INT32_MIN:(int32_t)v;
    if((key=='H' || key=='V') && s!=v) return false; /* z is cut */
    switch(key) {
    case 'q': k->q=u; break; case 'f': k->f=u; break; case 'm': k->m=u!=0; break; case 'i': k->i=u; break; case 'I': k->I=u; break; case 'p': k->p=u; break;
    case 's': k->s=u; break; case 'v': k->v=u; break; case 'S': k->S=u; break; case 'O': k->O=u; break; case 'x': k->x=u; break; case 'y': k->y=u; break;
    case 'w': k->w=u; break; case 'h': k->h=u; break; case 'X': k->X=u; break; case 'Y': k->Y=u; break; case 'c': k->c=u; break; case 'r': k->r=u; break;
    case 'C': k->C=u; break; case 'U': k->U=u; break; case 'P': k->P=u; break; case 'Q': k->Q=u; break;
    case 'z': k->z=s; break; case 'H': k->H=s; break; case 'V': k->V=s; break; case 'N': break;
    default: return false;
    }
    return true;
}
/* The keys up to the semicolon. *payload is what comes after it. */
static bool read_keys(KmGraphicsKeys *k, const char *text, size_t n, const char **payload, size_t *size) {
    const char *end=memchr(text,';',n); size_t head=end?(size_t)(end-text):n,at=0;
    *payload=end?end+1:text+n; *size=n-head-(end!=NULL); *k=(KmGraphicsKeys){.a='t',.t='d',.d='a'};
    if(!head) return false;
    while(at<head) {
        const char *comma=memchr(text+at,',',head-at); size_t stop=comma?(size_t)(comma-text):head;
        if(stop-at<3 || text[at+1]!='=' || !read_key(k,text[at],text+at+2,stop-at-2)) return false;
        at=stop+1; if(at==head) return false; /* a comma at the end */
    }
    return true;
}

/* ---- answers */
static void answer(const Command *c, const char *text) {
    const KmGraphicsKeys *k=&c->k; bool good=!strcmp(text,"OK"); uint32_t i=c->other?c->i:k->i,I=c->other?c->I:k->I;
    if((!i && !I) || k->q>=(good?1u:2u)) return;
    km_buf_add_string(c->out,"\033_G");
    if(i) km_buf_printf(c->out,"i=%u",i);
    if(I) km_buf_printf(c->out,",I=%u",I);
    if(k->p) km_buf_printf(c->out,",p=%u",k->p);
    if(c->frame) km_buf_printf(c->out,",r=%u",c->frame);
    km_buf_printf(c->out,";%s\033\\",text);
}
static void fail(const Command *c, char *text) { answer(c,text); km_free(text); }
static char *no_image(const KmGraphicsKeys *k, const char *what) {
    return km_printf("ENOENT:%s command refers to non-existent image with id: %u and number: %u",what,k->i,k->I);
}

/* ---- data */
static size_t pixel_bytes(const KmGraphicsKeys *k) { return (size_t)k->s*k->v*(k->f==24?3:4); }
/* What can be wrong before there is any data. Sets how much of it there may be. */
static char *check_head(KmGraphicsKeys *k, size_t *most) {
    if(!k->f) k->f=32;
    if(k->f!=24 && k->f!=32 && k->f!=100) return km_printf("EINVAL:Unknown image format: %u",k->f);
    *most=km_graphics_limit; if(k->f==100) return NULL;
    if(!k->s || !k->v) return km_strdup("EINVAL:Zero width/height not allowed");
    if(k->s>KM_IMAGE_SIDE || k->v>KM_IMAGE_SIDE) return km_strdup("EINVAL:Image too large");
    size_t size=pixel_bytes(k); *most=k->o?size+size/8+4096:size; return NULL;
}
/* Makes a step from the data that came. */
static char *check_data(const KmGraphicsKeys *k, const KmBuf *data, KmImageStep *out) {
    const uint8_t *p=km_buf_data(data); size_t n=km_buf_length(data),size=pixel_bytes(k); unsigned width=k->s,height=k->v;
    if(k->o && !km_zlib_starts(p,n)) return km_strdup("EINVAL:Failed to inflate image data with error: Z_DATA_ERROR");
    if(k->o && k->f==100 && !k->S) return km_strdup("EINVAL:Image data size post inflation does not match expected size");
    if(k->f==100) {
        if(!km_png_size(p,n,k->o!=0,&width,&height)) return km_strdup("EBADPNG:Not a PNG file");
        if(!width || !height) return km_strdup("EBADPNG:Zero width/height not allowed");
        if(width>KM_IMAGE_SIDE || height>KM_IMAGE_SIDE) return km_strdup("EINVAL:Image too large");
    } else if(!k->o) {
        if(n<size) return km_printf("ENODATA:Insufficient image data: %zu < %zu",n,size);
        n=size;
    }
    *out=(KmImageStep){.kind=KM_STEP_ROOT,.data=km_blob_new(p,n),.format=(KmPixels)k->f,.compressed=k->o!=0,.size=k->S,.width=width,.height=height}; return NULL;
}

/* ---- placing */
static uint32_t cells(double pixels, unsigned cell) {
    double n=pixels/cell; uint32_t whole=n>=KM_IMAGE_SIDE?KM_IMAGE_SIDE:(uint32_t)n; return whole<n && whole<KM_IMAGE_SIDE?whole+1:whole;
}
static KmImagePlace how_placed(const Command *c, const KmImage *image) {
    const KmGraphicsKeys *k=&c->k; unsigned cw=c->pane->cell_width,ch=c->pane->cell_height; KmImagePlace p={.x=k->x,.y=k->y,.z=k->z,.cell_width=cw,.cell_height=ch};
    if(p.x<image->width) p.width=k->w && k->w<image->width-p.x?k->w:image->width-p.x; else p.x=0;
    if(p.y<image->height) p.height=k->h && k->h<image->height-p.y?k->h:image->height-p.y; else p.y=0;
    p.left=k->X<cw?k->X:cw-1; p.top=k->Y<ch?k->Y:ch-1; p.asked_cols=k->c<KM_IMAGE_SIDE?k->c:KM_IMAGE_SIDE; p.asked_rows=k->r<KM_IMAGE_SIDE?k->r:KM_IMAGE_SIDE;
    p.cols=p.asked_cols; p.rows=p.asked_rows;
    if(!p.cols) p.cols=cells((p.rows && p.height?(double)p.width*((double)p.rows*ch+p.top)/p.height:p.width)+p.left,cw);
    if(!p.rows) p.rows=cells((p.asked_cols && p.width?(double)p.height*((double)p.cols*cw+p.left)/p.width:p.height)+p.top,ch);
    return p;
}
/* How far the cursor goes is not what the image covers. In Kitty the offsets make a difference only for the dimension that
 * follows from the other one, and the rows always follow from the columns. Also if there is nothing to see. */
static void cursor_cells(const KmImagePlace *p, uint32_t *cols, uint32_t *rows) {
    unsigned cw=p->cell_width,ch=p->cell_height; double w=p->width,h=p->height; *cols=p->asked_cols; *rows=p->asked_rows;
    if(!*cols) *cols=*rows && p->height?cells(w*((double)*rows*ch+p->top)/h,cw):cells(w+p->left,cw);
    if(!*rows) *rows=p->width?cells(h*((double)*cols*cw+p->left)/w,ch):cells(h,ch);
}
/* Few bytes can ask for 10000 rows. This is as far as an image of the largest size goes with usual cells. */
enum { SCROLL_MAX=500 };
static void move_cursor(const Command *c, const KmImagePlace *p) {
    KmScreen *s=c->screen; uint32_t cols,rows; cursor_cells(p,&cols,&rows); uint64_t x=(uint64_t)s->cx+cols,y=(uint64_t)s->cy+(rows?rows-1:0);
    if(x>=s->cols) { x=0; ++y; }
    bool full=!s->top && s->bottom==s->rows-1; uint64_t over=y>s->rows-1?y-(s->rows-1):0; y-=over;
    km_draw_move(s,(int)x,(int)y,false);
    if(over>SCROLL_MAX) over=SCROLL_MAX;
    if(full) for(;over;--over) km_draw_line_feed(s,false,c->pane->bg);
}
static char *find_parent(const Command *c, const KmPlacement *old, uint64_t *out) {
    const KmGraphicsKeys *k=&c->k; const KmImage *of=km_images_find(c->images,k->P,0); const KmPlacement *p;
    if(!of) return km_printf("ENOPARENT:Put command refers to a parent image with id: %u that does not exist",k->P);
    p=km_images_find_place(c->images,of,k->Q);
    if(!p) return km_printf("ENOPARENT:Put command refers to a parent image placement with id: %u and placement id: %u that does not exist",k->P,k->Q);
    if(old && p==old) return km_strdup("EINVAL:Put command refers to itself as its own parent");
    *out=p->place;
    for(unsigned n=1;p;++n) {
        if(old && p==old) return km_strdup("ECYCLE:This parent reference creates a cycle");
        if(n>KM_PARENTS_MAX) return km_strdup("ETOODEEP:Too many levels of parent references");
        p=p->parent?km_images_place(c->images,p->parent):NULL;
    }
    return NULL;
}
/* The caller holds a reference: the text can scroll the image away at once, and that may be the end of it. */
static char *put(const Command *c, KmImage *image) {
    const KmGraphicsKeys *k=&c->k; KmScreen *s=c->screen; KmPlacement *old=k->p?km_images_find_place(c->images,image,k->p):NULL;
    KmPlacement p={.image=image,.id=k->p,.how=how_placed(c,image),.holders=k->U==1}; unsigned x=s->cx<s->cols?s->cx:s->cols-1;
    if(k->P) {
        if(p.holders) return km_strdup("EINVAL:Put command creating a virtual placement cannot refer to a parent");
        char *wrong=find_parent(c,old,&p.parent); if(wrong) return wrong;
        p.dx=k->H; p.dy=k->V;
    } else if(!p.holders) { p.x=x; p.line=km_grid_counters(s->grid).added+s->cy; }
    if(old) { p.place=old->place; *old=p; ++s->revision; } else km_images_add_place(c->images,&p);
    if(!p.holders && !p.parent && k->C!=1) move_cursor(c,&p.how);
    return NULL;
}

/* ---- the actions */
static uint32_t free_id(const KmImages *images) {
    bool *used=km_alloc(KM_IMAGES_MAX+2); uint32_t id=1;
    for(size_t i=0;i<images->images.count;++i) { uint32_t n=((KmImage *)images->images.items[i])->id; if(n<=KM_IMAGES_MAX) used[n]=true; }
    while(id<=KM_IMAGES_MAX && used[id]) ++id;
    km_free(used); return id;
}
static void add_image(Command *c, KmImageStep *data) {
    KmGraphicsKeys *k=&c->k; KmImages *images=c->images; char *wrong=NULL; KmImage *old=k->i?km_images_find(images,k->i,0):NULL; uint64_t order=0;
    if(old) { order=old->order; km_images_drop(images,old); }
    if(!km_images_make_room(images,data->data->size,false,NULL)) { fail(c,km_strdup("ENOSPC:Not enough room for the image")); return; }
    KmImage *image=km_image_new(data->width,data->height); if(order) image->order=order;
    image->number=k->I; image->id=k->i=k->i?k->i:k->I?free_id(images):0;
    KmImageStep *s=km_image_add_step(image); uint64_t created=s->created; *s=*data; s->created=s->serial=created; km_blob_ref(s->data);
    km_images_count(images,image,s->data->size,false,true); km_images_add(images,image); km_image_ref(image);
    if(k->a=='T') wrong=put(c,image);
    if(!image->placed && !image->id) km_images_drop(images,image); /* nobody can ever name it */
    km_image_unref(image);
    if(wrong) fail(c,wrong); else answer(c,"OK");
}
static void add_frame(Command *c, KmImageStep *data) {
    KmImage *image=km_images_find(c->images,c->k.i,c->k.I);
    if(!image) { fail(c,no_image(&c->k,"Animation")); return; }
    char *wrong=km_frames_add(c->images,image,&c->k,data); if(wrong) fail(c,wrong); else answer(c,"OK");
}
/* All of the data is there. */
static void complete(Command *c, const KmBuf *data) {
    KmImageStep step={0}; char *wrong=check_data(&c->k,data,&step);
    if(wrong) { fail(c,wrong); return; }
    if(c->k.a=='q') answer(c,"OK"); else if(c->k.a=='f') add_frame(c,&step); else add_image(c,&step);
    km_blob_unref(step.data);
}
/* A few bytes can ask for a large file again and again, and nobody else is served while it is read. */
static bool may_read(KmImages *images) {
    enum { SECOND=1000 }; const size_t most=(size_t)1<<30; uint64_t now=km_now_ms();
    if(now-images->read_since>=SECOND) { images->read_since=now; images->read_bytes=0; }
    return images->read_bytes<most;
}
static void read_named(Command *c, const char *payload, size_t size, size_t most) {
    enum { PATH_BYTES=4096 }; KmBuf name={0},data={0}; const KmGraphicsKeys *k=&c->k; bool good=size<=PATH_BYTES*2 && km_base64_add(&name,payload,size);
    km_buf_add_byte(&name,0);
    if(!may_read(c->images)) { km_buf_free(&name); fail(c,km_strdup("EAGAIN:Too much read from files in a second")); return; }
    if(k->f!=100 && !k->o && !k->S) good=good && km_graphics_read_file(k->t,(const char *)km_buf_data(&name),k->O,most,most,&data);
    else good=good && k->S<=km_graphics_limit && km_graphics_read_file(k->t,(const char *)km_buf_data(&name),k->O,k->S,k->S>most?k->S:most,&data);
    c->images->read_bytes+=km_buf_length(&data);
    if(good) complete(c,&data); else fail(c,km_strdup("EBADF:Failed to read image file"));
    km_buf_free(&name); km_buf_free(&data);
}
static void find_frame(Command *c) {
    const KmImage *image=c->k.a=='f'?km_images_find(c->images,c->k.i,c->k.I):NULL;
    if(image && !(c->k.i && c->k.I)) c->frame=c->k.r && c->k.r<=image->frames?c->k.r:image->frames+1;
}
static void receive(Command *c, const char *payload, size_t size) {
    enum { EXTRA=4096 }; KmImages *images=c->images; KmUpload *u=&images->upload; bool more=c->k.m;
    if(u->on) { /* more of it, whatever else it says */
        const KmGraphicsKeys k=c->k; c->k=u->keys; if(k.q>c->k.q) c->k.q=u->keys.q=k.q;
        if(k.a=='f' || k.a=='q') { c->other=true; c->i=k.i; c->I=k.I; }
    }
    find_frame(c);
    if(!u->on) {
        if(c->k.a=='q' && !c->k.i) return;
        size_t most=0; char *wrong=c->k.i && c->k.I?km_strdup("EINVAL:Must not specify both image id and image number"):check_head(&c->k,&most);
        if(wrong) { fail(c,wrong); return; }
        if(c->k.t!='d') { read_named(c,payload,size,most); return; }
        *u=(KmUpload){.on=true,.keys=c->k,.most=most};
    }
    size_t before=km_buf_length(&u->data); bool full=before+size/4*3>u->most+EXTRA;
    /* The limit counts what is on its way as well, or many panes could fill the memory without an image. */
    if(!full && !km_images_make_room(images,size/4*3+3,false,NULL)) { km_images_end_upload(images); fail(c,km_strdup("ENOSPC:Not enough room for the image")); return; }
    if(!full) km_base64_add(&u->data,payload,size);
    km_images_count(images,NULL,km_buf_length(&u->data)-before,false,true);
    if(full) { km_images_end_upload(images); fail(c,km_strdup("EFBIG:Too much data")); return; }
    if(more) return;
    KmBuf data=u->data; km_images_count(images,NULL,km_buf_length(&data),false,false); u->data=(KmBuf){0}; *u=(KmUpload){0};
    complete(c,&data); km_buf_free(&data);
}

/* ---- deleting */
static bool is_chosen(const KmImages *images, const KmPlacement *p, const void *data) {
    const Command *c=data; const KmGraphicsKeys *k=&c->k; int64_t x,y; char d=(char)(k->d|32); const KmImage *i=p->image;
    if(d=='i') return k->i && i->id==k->i && (!k->p || p->id==k->p);
    if(d=='n') return i==km_images_find(images,0,k->I) && (!k->p || p->id==k->p);
    if(d=='r') return i->id && i->id>=k->x && i->id<=k->y;
    if(p->holders || !km_placement_position(images,p,&x,&y)) return false;
    int64_t top=y+p->cut_top,end=y+p->how.rows-p->cut_bottom,right=x+p->how.cols,cx=(int64_t)k->x-1,cy=(int64_t)k->y-1;
    bool visible=end>0 && top<c->screen->rows;
    if(d=='c') { cx=c->screen->cx<c->screen->cols?c->screen->cx:c->screen->cols-1; cy=c->screen->cy; }
    bool in_col=cx>=x && cx<right,in_row=cy>=top && cy<end;
    switch(d) {
    case 'a': return visible;
    case 'c': case 'p': return in_col && in_row;
    case 'q': return in_col && in_row && p->how.z==k->z;
    case 'x': return in_col;
    case 'y': return in_row;
    case 'z': return p->how.z==k->z;
    }
    return false;
}
static void erase(Command *c) {
    KmImages *images=c->images; const KmGraphicsKeys *k=&c->k; bool data=k->d>='A' && k->d<='Z'; char d=(char)(k->d|32);
    km_images_end_upload(images);
    if(d=='f') {
        KmImage *image=km_images_find(images,k->i,k->I); if(!image) { fail(c,no_image(k,"Animation")); return; }
        if(!km_frames_remove(images,image,k->r) && data) km_images_drop(images,image);
        return;
    }
    KmImage *named=d=='n'?km_images_find(images,0,k->I):d=='i'?km_images_find(images,k->i,0):NULL;
    if((d=='n' || d=='i') && !named) return;
    if(d=='n') { /* the newest one, also when it goes */
        Command by_id=*c; by_id.k.d='i'; by_id.k.i=named->id; km_images_drop_places(images,is_chosen,&by_id,data);
    } else km_images_drop_places(images,is_chosen,c,data);
    if(!data || k->p) return;
    if(d=='r') for(size_t i=images->images.count;i-->0;) { KmImage *n=images->images.items[i]; if(!n->placed && n->id>=k->x && n->id<=k->y && n->id) km_images_drop(images,n); }
    if(named) for(size_t i=0;i<images->images.count;++i) if(images->images.items[i]==named) { if(!named->placed) km_images_drop(images,named); break; }
}

void km_graphics_command(KmScreen *s, const KmGraphicsPane *pane, const char *text, size_t n, KmBuf *out) {
    Command c={.screen=s,.images=km_images_of(s),.pane=pane,.out=out}; const char *payload; size_t size; KmGraphicsKeys *k=&c.k; char *wrong=NULL;
    if(!read_keys(k,text,n,&payload,&size)) return;
    if(k->a=='d') { erase(&c); return; }
    if(strchr("tTqf",k->a)) { receive(&c,payload,size); return; }
    if(!k->i && !k->I) return;
    KmImage *image=k->i && k->I?NULL:km_images_find(c.images,k->i,k->I);
    if(image) km_image_ref(image);
    if(k->i && k->I) wrong=km_strdup("EINVAL:Must not specify both image id and image number");
    else if(!image) wrong=no_image(k,k->a=='p'?"Put":"Animation");
    else if(k->a=='p') wrong=put(&c,image);
    else if(k->a=='c') wrong=km_frames_compose(c.images,image,k);
    else wrong=km_frames_control(c.images,image,k);
    if(image) { if(!wrong) k->i=image->id; km_image_unref(image); }
    if(wrong) fail(&c,wrong); else if(k->a!='a') answer(&c,"OK");
}
