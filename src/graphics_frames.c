/* SPDX-License-Identifier: MIT */
/* Animations: what is done to the frames of an image is kept as steps, for terminals that come later. Steps that
 * nobody can see any more go, so that a video may run for ever. */
#include "graphics.h"
#include <string.h>

enum { MANY=64, FEW=32, TOO_MANY=1024 };         /* changes of an image: tidied from here, down to there; the oldest is lost */

static bool is_change(const KmImageStep *s) { return s->kind==KM_STEP_FRAME && !s->fresh; }
/* It leaves nothing of what was under it. */
static bool is_opaque(const KmImageStep *s) { return s->replace || (s->kind!=KM_STEP_COMPOSE && s->format==KM_PIXELS_RGB); }
static bool is_whole(const KmImage *i, const KmImageStep *s) { return is_opaque(s) && !s->x && !s->y && s->width==i->width && s->height==i->height; }
static void remove_step(KmImages *images, KmImage *image, size_t at) {
    KmImageStep *s=&image->steps[at];
    if(s->data) { km_images_count(images,image,s->data->size,at!=0,false); km_blob_unref(s->data); }
    memmove(s,s+1,(image->step_count-at-1)*sizeof(*s)); --image->step_count;
}
/* Backwards: a change of a frame that is written over completely later, and not read before that, does not matter. */
static void drop_hidden(KmImages *images, KmImage *image) {
    bool *hidden=km_alloc(((size_t)image->frames+image->step_count+1)*sizeof(*hidden)); size_t most=(size_t)image->frames+image->step_count;
    for(size_t i=image->step_count;i-->1;) {
        KmImageStep *s=&image->steps[i]; unsigned reads=0;
        if(s->kind==KM_STEP_REMOVE) { memset(hidden,0,(most+1)*sizeof(*hidden)); continue; } /* numbers mean something else before it */
        if(s->frame>most) continue;
        if(s->kind==KM_STEP_COMPOSE || !s->fresh) {
            if(hidden[s->frame]) { remove_step(images,image,i); continue; }
            if(is_whole(image,s)) hidden[s->frame]=true;
        }
        if(s->kind==KM_STEP_COMPOSE || s->fresh) reads=s->base;
        if(reads<=most) hidden[reads]=false;
    }
    km_free(hidden);
}
/* Earlier changes of the same place, as from a program that draws a part again and again. */
static void drop_covered(KmImages *images, KmImage *image) {
    const KmImageStep last=image->steps[image->step_count-1]; if(!is_opaque(&last) || last.kind==KM_STEP_REMOVE) return;
    for(size_t i=image->step_count-1;i-->1;) {
        const KmImageStep *s=&image->steps[i]; if(s->kind==KM_STEP_REMOVE) return;
        if((s->kind==KM_STEP_COMPOSE || s->fresh) && s->base==last.frame) return;
        if(s->frame!=last.frame) continue;
        if(s->fresh) return;
        if(s->x>=last.x && s->y>=last.y && (uint64_t)s->x+s->width<=(uint64_t)last.x+last.width && (uint64_t)s->y+s->height<=(uint64_t)last.y+last.height) remove_step(images,image,i);
    }
}
static bool is_raw(const KmImageStep *s) { return s->data && !s->compressed && s->format!=KM_PIXELS_PNG; }
/* Draws one picture on another, as the terminal does. */
static void paint(KmImageStep *on, uint8_t *to, const KmImageStep *s) {
    size_t a=on->format==KM_PIXELS_RGB?3:4,b=s->format==KM_PIXELS_RGB?3:4; const uint8_t *from=s->data->bytes;
    for(unsigned y=0;y<s->height && s->y<on->height && y<on->height-s->y;++y) for(unsigned x=0;x<s->width && s->x<on->width && x<on->width-s->x;++x) {
        const uint8_t *p=from+((size_t)y*s->width+x)*b; uint8_t *q=to+((size_t)(s->y+y)*on->width+s->x+x)*a; unsigned alpha=b==4?p[3]:255;
        if(s->replace || alpha==255) { memcpy(q,p,3); if(a==4) q[3]=(uint8_t)alpha; continue; }
        if(!alpha) continue;
        unsigned under=a==4?q[3]:255,left=under*(255-alpha)/255,sum=alpha+left;
        for(int k=0;k<3;++k) q[k]=(uint8_t)((p[k]*alpha+q[k]*left+sum/2)/sum);
        if(a==4) q[3]=(uint8_t)sum;
    }
}
/* Draws the oldest changes of the first frame into its data. A terminal that has seen them need not know. */
static void merge(KmImages *images, KmImage *image) {
    KmImageStep *root=&image->steps[0]; size_t count=0;
    while(is_raw(root) && image->step_count-count>FEW) {
        const KmImageStep *s=&image->steps[count+1];
        if(!is_change(s) || s->frame!=1 || !is_raw(s) || (s->replace && s->format==KM_PIXELS_RGBA && root->format==KM_PIXELS_RGB)) break;
        ++count;
    }
    if(!count) return;
    KmBlob *data=root->data; /* a copy only if it is just being sent: it can be large, and the changes many */
    if(data->references>1) { root->data=km_blob_new(data->bytes,data->size); km_blob_unref(data); data=root->data; }
    for(size_t i=1;i<=count;++i) { paint(root,data->bytes,&image->steps[i]); root->serial=image->steps[i].serial; }
    while(count) remove_step(images,image,count--);
}
static void tidy(KmImages *images, KmImage *image) {
    drop_covered(images,image); if(image->step_count>2) drop_hidden(images,image);
    KmImageStep *root=&image->steps[0],*last=&image->steps[image->step_count-1];
    if(image->step_count==2 && is_change(last) && last->frame==1 && is_whole(image,last)) {
        km_images_count(images,image,root->data->size,false,false); km_images_count(images,image,last->data->size,true,false); km_images_count(images,image,last->data->size,false,true);
        km_blob_unref(root->data); root->data=last->data; root->serial=last->serial; root->format=last->format; root->compressed=last->compressed; root->size=last->size;
        image->step_count=1; return;
    }
    if(image->step_count>MANY) merge(images,image);
    /* What cannot be merged without a decoder is lost for terminals that come later. */
    for(size_t i=1;i<image->step_count && image->step_count>TOO_MANY;) if(is_change(&image->steps[i])) remove_step(images,image,i); else ++i;
}

static void more_gaps(KmImage *image, int32_t gap) {
    image->gaps=km_realloc(image->gaps,(size_t)image->frames+1,sizeof(*image->gaps)); image->gaps[image->frames++]=gap;
}
char *km_frames_add(KmImages *images, KmImage *image, const KmGraphicsKeys *k, const KmImageStep *data) {
    enum { GAP=40 }; bool fresh=!k->r || k->r>image->frames; unsigned frame=fresh?image->frames+1:k->r;
    if(data->width>image->width) return km_printf("EINVAL:Frame width %u larger than image width: %u",data->width,image->width);
    if(data->height>image->height) return km_printf("EINVAL:Frame height %u larger than image height: %u",data->height,image->height);
    if(fresh && k->c>image->frames) return km_printf("EINVAL:No frame with number: %u found",k->c);
    if(image->step_count>=KM_STEPS_MAX || !km_images_make_room(images,data->data->size,true,image)) return km_strdup("ENOSPC:No room for more frames");
    KmImageStep *s=km_image_add_step(image); uint64_t created=s->created; *s=*data; s->created=s->serial=created;
    km_blob_ref(s->data); km_images_count(images,image,s->data->size,true,true);
    s->kind=KM_STEP_FRAME; s->fresh=fresh; s->frame=frame; s->base=fresh?k->c:0; s->x=k->x; s->y=k->y; s->replace=k->X==1; s->background=k->Y; s->gap=k->z;
    if(fresh) more_gaps(image,k->z?k->z:GAP); else if(k->z) { image->gaps[frame-1]=k->z; image->controlled=km_image_next_serial(); }
    tidy(images,image); ++images->screen->revision; return NULL;
}
char *km_frames_compose(KmImages *images, KmImage *image, const KmGraphicsKeys *k) {
    unsigned w=k->w?k->w:image->width,h=k->h?k->h:image->height;
    if(!k->r || k->r>image->frames) return km_printf("ENOENT:No source frame number %u exists in image id: %u",k->r,image->id);
    if(!k->c || k->c>image->frames) return km_printf("ENOENT:No destination frame number %u exists in image id: %u",k->c,image->id);
    if((uint64_t)k->X+w>image->width || (uint64_t)k->Y+h>image->height) return km_strdup("EINVAL:The source rectangle is out of bounds");
    if((uint64_t)k->x+w>image->width || (uint64_t)k->y+h>image->height) return km_strdup("EINVAL:The destination rectangle is out of bounds");
    if(k->c==k->r && k->x<k->X+w && k->X<k->x+w && k->y<k->Y+h && k->Y<k->y+h)
        return km_strdup("EINVAL:The source and destination rectangles overlap and the src and destination frames are the same");
    if(image->step_count>=KM_STEPS_MAX) return km_strdup("ENOSPC:No room for more frames");
    KmImageStep *s=km_image_add_step(image); s->kind=KM_STEP_COMPOSE; s->frame=k->c; s->base=k->r;
    s->x=k->x; s->y=k->y; s->from_x=k->X; s->from_y=k->Y; s->width=w; s->height=h; s->replace=k->C==1;
    tidy(images,image); ++images->screen->revision; return NULL;
}
char *km_frames_control(KmImages *images, KmImage *image, const KmGraphicsKeys *k) {
    if(k->r && k->r<=image->frames && k->z) image->gaps[k->r-1]=k->z;
    if(k->c && k->c<=image->frames) image->current=k->c; else if(k->s>1) image->current=0;
    if(k->s && k->s<=3) image->state=k->s;
    if(k->v) image->loops=k->v;
    image->controlled=km_image_next_serial(); ++images->screen->revision; return NULL;
}
bool km_frames_remove(KmImages *images, KmImage *image, unsigned frame) {
    if(!frame) frame=1;
    if(image->frames<2) return false;
    if(frame>image->frames) frame=image->frames;
    if(image->step_count>=KM_STEPS_MAX) return true;
    KmImageStep *s=km_image_add_step(image); s->kind=KM_STEP_REMOVE; s->frame=frame;
    memmove(image->gaps+frame-1,image->gaps+frame,(image->frames-frame)*sizeof(*image->gaps)); --image->frames;
    if(image->current>=frame && image->current>1) --image->current;
    image->controlled=km_image_next_serial(); ++images->screen->revision; return true;
}
