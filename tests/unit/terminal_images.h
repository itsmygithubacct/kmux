/* SPDX-License-Identifier: MIT */
/* The images of the terminal in terminal.h: Kitty placements by number, and for Sixel which image each cell shows. */
#include <stdint.h>
enum { TERM_IMAGES=512, TERM_PLACES=1024 };
typedef struct { unsigned id,width,height; } TermImage;
typedef struct { unsigned image,id; bool holders; int x,y; unsigned rows,from_x,from_y,width,height,left,top,cols_asked,rows_asked; int z; } TermPlace;
typedef struct {
    unsigned cell_width,cell_height; TermImage images[TERM_IMAGES]; unsigned image_count; TermPlace places[TERM_PLACES]; unsigned place_count;
    unsigned upload,format; size_t got; TermImage coming;
    unsigned *pixels; /* a number for each cell */
} TermImages;

static bool term_key(const char *p, size_t n, char key, char *text, size_t size) { /* p: what is after ESC _ G, before the ; */
    for(size_t i=0;i+1<n;++i) if(p[i]==key && p[i+1]=='=' && (!i || p[i-1]==',')) {
        size_t to=0; for(i+=2;i<n && p[i]!=',' && to+1<size;++i) text[to++]=p[i];
        text[to]=0; return true;
    }
    return false;
}
static long term_number(const char *p, size_t n, char key) { char text[32]; return term_key(p,n,key,text,sizeof(text))?strtol(text,NULL,10):0; }
static TermImage *term_image(TermImages *t, unsigned id) {
    for(unsigned i=0;i<t->image_count;++i) if(t->images[i].id==id) return &t->images[i];
    return NULL;
}
static void term_remove_places(TermImages *t, unsigned image, unsigned place) {
    unsigned kept=0;
    for(unsigned i=0;i<t->place_count;++i) if(t->places[i].image!=image || (place && t->places[i].id!=place)) t->places[kept++]=t->places[i];
    t->place_count=kept;
}
static const char *term_put_image(TermImages *t, unsigned x, unsigned y, const char *p, size_t n) {
    TermPlace new={.image=(unsigned)term_number(p,n,'i'),.id=(unsigned)term_number(p,n,'p'),.holders=term_number(p,n,'U')==1,.x=(int)x,.y=(int)y,
        .from_x=(unsigned)term_number(p,n,'x'),.from_y=(unsigned)term_number(p,n,'y'),.width=(unsigned)term_number(p,n,'w'),.height=(unsigned)term_number(p,n,'h'),
        .left=(unsigned)term_number(p,n,'X'),.top=(unsigned)term_number(p,n,'Y'),.cols_asked=(unsigned)term_number(p,n,'c'),.rows_asked=(unsigned)term_number(p,n,'r'),.z=(int)term_number(p,n,'z')};
    const TermImage *image=term_image(t,new.image); if(!image) return "a place for an image that is not there";
    if(!new.id) return "a place without a number";
    if(!new.holders && term_number(p,n,'C')!=1) return "an image moves the cursor";
    if(!new.width) new.width=image->width;
    if(!new.height) new.height=image->height;
    if(new.from_x+new.width>image->width || new.from_y+new.height>image->height) return "outside the image";
    new.rows=new.rows_asked?new.rows_asked:(new.top+new.height+t->cell_height-1)/t->cell_height;
    term_remove_places(t,new.image,new.id);
    if(t->place_count<TERM_PLACES) t->places[t->place_count++]=new;
    return NULL;
}
/* NULL or what is wrong. */
static const char *term_graphics(TermImages *t, unsigned x, unsigned y, const char *p, size_t n) {
    if(!n || *p!='G') return "APC";
    if(!t->cell_width) return NULL; /* only the question at the start */
    const char *data=memchr(p,';',n); size_t head=data?(size_t)(data-p):n,size=0; char action[8]="t"; ++p; --head;
    bool given=term_key(p,head,'a',action,sizeof(action));
    if(data) { size=n-(size_t)(data+1-(p-1)); size=size/4*3-(size && p[n-2]=='=')-(size && p[n-3]=='='); }
    if(*action=='q') return NULL;
    if(*action=='p') return term_put_image(t,x,y,p,head);
    if(*action=='d') {
        char what[8]="a"; term_key(p,head,'d',what,sizeof(what)); unsigned id=(unsigned)term_number(p,head,'i'); t->upload=0;
        if(*what=='I') { term_remove_places(t,id,0); TermImage *i=term_image(t,id); if(i) *i=t->images[--t->image_count]; return NULL; }
        if(*what!='i') return "a deletion of more than one thing";
        term_remove_places(t,id,(unsigned)term_number(p,head,'p')); return NULL;
    }
    if(*action!='t') return "an action";
    if(given) {
        t->upload=(unsigned)term_number(p,head,'i'); t->coming=(TermImage){t->upload,(unsigned)term_number(p,head,'s'),(unsigned)term_number(p,head,'v')};
        t->format=(unsigned)term_number(p,head,'f'); t->got=0; if(!t->upload) return "an image without a number";
    } else if(!t->upload) return "more of an image that is not there";
    t->got+=size; if(term_number(p,head,'m')==1) return NULL;
    t->upload=0; if(t->got!=(size_t)t->coming.width*t->coming.height*t->format/8) return "not all of the image";
    term_remove_places(t,t->coming.id,0); TermImage *i=term_image(t,t->coming.id);
    if(!i) { if(t->image_count==TERM_IMAGES) return "too many images"; i=&t->images[t->image_count++]; }
    *i=t->coming; return NULL;
}
/* Rows [top,bottom] went up by n. */
static void term_scroll_images(TermImages *t, int n, int top, int bottom, bool whole) {
    unsigned kept=0;
    for(unsigned i=0;i<t->place_count;++i) {
        TermPlace p=t->places[i]; int end=p.y+(int)p.rows-1;
        if(!p.holders && (whole || (p.y>=top && end<=bottom))) { p.y-=n; if(p.y+(int)p.rows<=top || p.y>bottom) continue; }
        t->places[kept++]=p;
    }
    t->place_count=kept;
}
static const char *term_sixel(TermImages *t, unsigned x, unsigned y, unsigned cols, unsigned rows, const char *p, size_t n) {
    char text[256]; unsigned width,height,colour,ratio; snprintf(text,sizeof(text),"%.*s",(int)n,p); const char *size=strchr(text,'"'),*first=strstr(text,"#1;2;");
    if(!t->cell_width || !size || !first || sscanf(size,"\"1;%u;%u;%u",&ratio,&width,&height)!=3 || sscanf(first,"#1;2;%u",&colour)!=1) return "Sixel";
    unsigned right=x+(width+t->cell_width-1)/t->cell_width,below=y+(height+t->cell_height-1)/t->cell_height;
    if(right>cols || below>rows) return "Sixel outside the screen";
    for(unsigned row=y;row<below;++row) for(unsigned at=x;at<right;++at) t->pixels[row*cols+at]=colour+1;
    return NULL;
}
