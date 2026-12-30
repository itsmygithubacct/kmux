/* SPDX-License-Identifier: MIT */
/* Random frames, one after the other, drawn on a model of a terminal. After each the model has to
 * show the frame, whatever was sent. The same frames every time: a failure prints its seed.
 * With two arguments, the first seed and how many, it tries others: run that in a VM as well. */
#include "graphics.h"
#include "sixel.h"
#include "tty_internal.h"
#include "terminal.h"
#include "tty_terms.h"
#include "test.h"
#include <sys/wait.h>
#include <unistd.h>

static uint64_t state;
static unsigned any(unsigned n) { state=state*6364136223846793005ull+1442695040888963407ull; return (unsigned)(state>>33)%n; }

typedef struct {
    const char *name; const char *const *caps; const char *features; bool utf8,am,xenl,bce; int narrow_emoji,wide_emoji;
} Type;
static const Type types[]={
    {"xterm",xterm_caps,NULL,true,true,true,true,0,0},
    {"xterm all",xterm_caps,"256,RGB,hyperlinks,usstyle,sync,strikethrough,overline",true,true,true,true,0,0},
    {"kitty",kitty_caps,"hyperlinks,sync",true,true,true,false,0,0},
    {"xterm, narrow emoji",xterm_caps,"hyperlinks",true,true,true,true,1,0},
    {"kitty, wide symbols",kitty_caps,"sync",true,true,true,false,0,1},
    {"xterm without UTF-8",xterm_caps,NULL,false,true,true,true,0,0},
    {"linux",linux_caps,NULL,true,true,true,true,0,0},
    {"vt100",vt100_caps,NULL,false,true,true,false,0,0},
    {"no am",no_am_caps,NULL,true,false,false,true,0,0},
    {"am@ on a terminal that wraps",no_am_caps,NULL,true,true,true,true,0,0},
    {"no xenl",no_xenl_caps,NULL,true,true,false,false,0,0},
    {"kitty, images",kitty_caps,"hyperlinks,sync,kitty",true,true,true,false,0,0},
    {"xterm, images",xterm_caps,"kitty",true,true,true,true,0,0},
    {"xterm, Sixel",xterm_caps,"hyperlinks,sync,sixel",true,true,true,true,0,0},
    {"bare",bare_caps,NULL,true,true,false,false,0,0},
};

static void put(KmFrame *f, unsigned x, unsigned y, const char *text, unsigned width, const KmCell *style) {
    KmCell c=*style; c.size=(uint8_t)strlen(text); memcpy(c.text,text,c.size); c.width=(uint8_t)width; c.flags=0;
    if(x+width>f->cols && any(8)) return; /* a wide character that sticks out, sometimes */
    *km_frame_cell(f,x,y)=c;
    for(unsigned i=1;i<width && x+i<f->cols;++i) { c.flags=KM_CELL_PADDING; c.size=c.width=0; *km_frame_cell(f,x+i,y)=c; }
}
static KmCell random_style(KmFrame *f) {
    static const char *const uris[]={"http://a.example/","http://b.example/x?y=1"};
    KmCell c=KM_CELL_DEFAULT;
    if(any(2)) return c;
    if(any(2)) c.fg=any(3)?(int32_t)any(8):any(2)?90+(int32_t)any(8):any(2)?KM_COLOUR_256|(int32_t)any(256):KM_RGB(any(256),any(256),any(256));
    if(any(3)==0) c.bg=any(3)?(int32_t)any(8):any(2)?100-10+(int32_t)any(8):any(2)?KM_COLOUR_256|(int32_t)any(256):KM_RGB(any(256),any(256),any(256));
    if(any(3)==0) c.attr=(uint16_t)(1u<<any(15)&~(unsigned)KM_ATTR_CHARSET);
    if(any(6)==0) c.attr|=KM_ATTR_UNDERSCORE_3;
    if(any(6)==0) c.us=any(2)?(int32_t)any(8):KM_RGB(any(256),any(256),any(256));
    if(any(8)==0) c.link=km_frame_link(f,uris[any(2)],any(2)?"tmux1":"");
    return c;
}
static void random_text(KmFrame *f, unsigned x, unsigned y, unsigned count) {
    static const struct { const char *text; unsigned width; } words[]={{"é",1},{"─",1},{"│",1},{"漢",2},{"字",2},{"한",2},{"e\314\201",1},
        {"😀",2},{"👍🏽",2},{"❤️",2},{"✔",1},{"👩‍🚀",2},{"\001",1},{"~",1}};
    KmCell style=random_style(f);
    while(count-- && x<f->cols) {
        char one[2]={(char)('a'+any(26)),0};
        if(any(12)==0) style=random_style(f);
        if(any(10)==0) { size_t i=any(KM_COUNT(words)); put(f,x,y,words[i].text,words[i].width,&style); x+=words[i].width; continue; }
        if(any(40)==0) { KmCell acs=style; acs.attr|=KM_ATTR_CHARSET; put(f,x,y,"q",1,&acs); ++x; continue; }
        if(any(60)==0) { put(f,x,y,"\t",1+any(7),&style); km_frame_cell(f,x,y)->flags=KM_CELL_TAB; x+=km_frame_cell(f,x,y)->width; continue; }
        if(any(30)==0) { one[0]="=- "[any(3)]; for(unsigned n=any(30);n-- && x<f->cols;++x) put(f,x,y,one,1,&style); continue; }
        if(any(6)==0) one[0]=' ';
        put(f,x++,y,one,1,&style);
    }
}
static void random_frame(KmFrame *f) {
    km_frame_clear(f);
    for(unsigned y=0;y<f->rows;++y) if(any(5)) random_text(f,any(3)?0:any(f->cols),y,any(2)?f->cols:any(f->cols));
}
/* What the frame was when it was drawn last, to know which rows changed. It has numbers of its own, so that the frames
 * stay the same ones. */
static KmFrame *drawn; static uint64_t other_state;
static unsigned other(unsigned n) { other_state=other_state*6364136223846793005ull+1442695040888963407ull; return (unsigned)(other_state>>33)%n; }
static void remember(const KmFrame *f) {
    if(!drawn) drawn=km_frame_new(f->cols,f->rows);
    km_frame_resize(drawn,f->cols,f->rows);
    for(unsigned y=0;y<f->rows;++y) memcpy(drawn->row[y],f->row[y],f->cols*sizeof(KmCell));
}
static void mark(KmFrame *f) {
    bool all=drawn->cols!=f->cols || drawn->rows!=f->rows;
    for(unsigned y=0;y<f->rows;++y) if(all || memcmp(drawn->row[y],f->row[y],f->cols*sizeof(KmCell)) || !other(20)) f->changed[y]=true;
}
static void scroll_cells(KmFrame *f, unsigned top, unsigned bottom, unsigned n, bool up) {
    size_t row=f->cols*sizeof(KmCell); unsigned height=bottom-top+1;
    if(up && drawn && drawn->cols==f->cols && drawn->rows==f->rows && other(3)) {
        bool first=!f->moved; km_frame_scroll(f,top,bottom,n);
        if(first) km_rotate_rows(drawn->row+top,height,n);
    } else for(unsigned i=0;i<height-n;++i) {
        unsigned y=up?top+i:bottom-i; memcpy(f->row[y],f->row[up?y+n:y-n],row);
    }
    for(unsigned i=0;i<n;++i) {
        unsigned y=up?bottom-i:top+i;
        for(unsigned x=0;x<f->cols;++x) { KmCell blank=KM_CELL_DEFAULT; *km_frame_cell(f,x,y)=blank; }
        if(any(4)) random_text(f,0,y,any(f->cols));
    }
}
static void change_frame(KmFrame *f) {
    if(!f->moved) f->scroll_lines=0;
    switch(any(8)) {
        case 0: random_frame(f); break;
        case 1: case 2: {
            unsigned top=any(2)?0:any(f->rows-1),bottom=any(2)?f->rows-1:top+1+any(f->rows-top-1),n=1+any(bottom-top); bool up=any(3);
            scroll_cells(f,top,bottom,n,up);
            if(any(2) && !f->moved) { f->scroll_top=top; f->scroll_bottom=bottom; f->scroll_lines=any(8)?n:any(f->rows+3); }
            break;
        }
        case 3: { unsigned y=any(f->rows); for(;y<f->rows;++y) for(unsigned x=0;x<f->cols;++x) { KmCell blank=KM_CELL_DEFAULT; if(any(2)) blank.bg=(int32_t)any(8); *km_frame_cell(f,x,y)=blank; } break; }
        case 4: { KmCell c=random_style(f); unsigned y=any(f->rows); c.attr=0; for(unsigned x=any(f->cols);x<f->cols;++x) put(f,x,y," ",1,&c); break; }
        default: for(unsigned n=1+any(4);n--;) random_text(f,any(f->cols),any(f->rows),1+any(12)); break;
    }
    for(unsigned y=0;y<f->rows;++y) if(any(6)==0) f->wrapped[y]=!f->wrapped[y];
    f->cx=any(f->cols+1); f->cy=any(f->rows); f->cursor_visible=any(3);
}

/* Images. A few of them, in changing places, some shown by placeholders. */
enum { IMAGES=5, CELL_WIDTH=4, CELL_HEIGHT=6 };
static KmImage *images[IMAGES]; static bool sixels,pictures; static unsigned colours,holder_rows; static uint64_t places;
static KmImage *random_image(void) {
    unsigned cols=1+any(12),rows=1+any(5),width=cols*CELL_WIDTH,height=rows*CELL_HEIGHT; KmImage *i=km_image_new(width,height);
    if(sixels) {
        char text[128]; unsigned colour=colours++%100; int n=snprintf(text,sizeof(text),"q\"1;1;%u;%u#1;2;%u;0;0#1",width,height,colour);
        for(unsigned y=0;y<rows;++y) n+=snprintf(text+n,sizeof(text)-(size_t)n,"!%u~-",width);
        i->sixel=km_sixel_parse(text,(size_t)n,CELL_WIDTH,CELL_HEIGHT); i->id=colour; if(!i->sixel) abort();
    } else {
        size_t size=(size_t)width*height*3; void *data=km_alloc(size); KmImageStep *s=km_image_add_step(i); s->kind=KM_STEP_ROOT; s->data=km_blob_new(data,size); km_free(data);
        s->format=KM_PIXELS_RGB; s->width=width; s->height=height; s->serial=s->created=km_image_next_serial();
    }
    return i;
}
static bool part_fits(const KmFrame *f, const KmFrameImage *p, const KmFrameImage *but) {
    if(p->x+p->cols>f->cols || p->y+p->rows>f->rows) return false;
    for(size_t i=0;i<f->image_count && sixels;++i) {
        const KmFrameImage *o=&f->images[i]; if(o!=but && p->x<o->x+o->cols && o->x<p->x+p->cols && p->y<o->y+o->rows && o->y<p->y+p->rows) return false;
    }
    return true;
}
static void random_part(KmFrame *f) {
    unsigned n=any(IMAGES); if(!images[n]) images[n]=random_image();
    KmImage *i=images[n]; KmFrameImage p={.image=i,.place=++places,.pane=any(3)};
    p.how=(KmImagePlace){.cols=i->width/CELL_WIDTH,.rows=i->height/CELL_HEIGHT,.width=i->width,.height=i->height,.cell_width=CELL_WIDTH,.cell_height=CELL_HEIGHT,.z=(int32_t)any(5)-2};
    if(any(2)) { p.from_x=any(p.how.cols); p.from_y=any(p.how.rows); }
    p.cols=p.how.cols-p.from_x; p.rows=p.how.rows-p.from_y; if(any(2)) { p.cols=1+any(p.cols); p.rows=1+any(p.rows); }
    p.x=any(f->cols); p.y=any(f->rows); p.holders=!sixels && !any(4); if(part_fits(f,&p,NULL)) *km_frame_add_image(f)=p;
}
static void drop_image(KmFrame *f, unsigned n) {
    size_t kept=0; if(!images[n]) return;
    for(size_t i=0;i<f->image_count;++i) if(f->images[i].image!=images[n]) f->images[kept++]=f->images[i];
    f->image_count=kept; images[n]->gone=true; km_image_unref(images[n]); images[n]=NULL;
}
/* As the compositor does: by pane, and in it from the lowest to the highest. */
static int by_height(const void *a, const void *b) {
    const KmFrameImage *x=a,*y=b;
    if(x->pane!=y->pane) return x->pane<y->pane?-1:1;
    if(x->how.z!=y->how.z) return x->how.z<y->how.z?-1:1;
    if(x->image!=y->image) return x->image->order<y->image->order?-1:1;
    return x->place<y->place?-1:x->place>y->place;
}
/* The cells of images shown by placeholders, one row of each. */
static void put_holders(KmFrame *f) {
    if(f->image_count) qsort(f->images,f->image_count,sizeof(*f->images),by_height);
    const KmCell blank=KM_CELL_DEFAULT; unsigned y=0; holder_rows=0;
    for(unsigned row=0;row<f->rows;++row) for(unsigned x=0;x<f->cols;++x) if(km_frame_cell(f,x,row)->flags&KM_CELL_IMAGE) *km_frame_cell(f,x,row)=blank;
    for(size_t i=0;i<f->image_count && y<f->rows;++i) {
        const KmFrameImage *p=&f->images[i]; unsigned x=0; if(!p->holders) continue;
        for(;x<p->how.cols && x<f->cols;++x) {
            KmCell c=blank; size_t n=km_utf8_encode(KM_HOLDER,c.text); n+=km_utf8_encode(km_holder_mark(0),c.text+n); n+=km_utf8_encode(km_holder_mark(x),c.text+n);
            c.size=(uint8_t)n; c.flags=KM_CELL_IMAGE; c.fg=(int32_t)i+1; *km_frame_cell(f,x,y)=c;
        }
        if(x<f->cols && km_frame_cell(f,x,y)->flags&KM_CELL_PADDING) *km_frame_cell(f,x,y)=blank;
        holder_rows=++y;
    }
}
static void change_images(KmFrame *f) {
    for(unsigned n=any(3);n--;) switch(any(6)) {
        case 0: case 1: random_part(f); break;
        case 2: if(f->image_count) { f->images[any((unsigned)f->image_count)]=f->images[f->image_count-1]; --f->image_count; } break;
        case 3: drop_image(f,any(IMAGES)); break;
        case 4: if(f->image_count) { KmFrameImage *p=&f->images[any((unsigned)f->image_count)],to=*p; to.x=any(f->cols); to.y=any(f->rows); if(part_fits(f,&to,p)) *p=to; } break;
        default: for(size_t i=0;i<f->image_count;++i) { KmFrameImage *p=&f->images[i],to=*p; if(to.y) --to.y; if(part_fits(f,&to,p)) *p=to; } break; /* as after a new line */
    }
    put_holders(f);
}
static void draw(KmTty *t, KmFrame *f) {
    /* The compositor writes such rows every time. */
    if(holder_rows) memset(f->changed,true,holder_rows);
    km_tty_draw(t,f);
}
/* Every part at its place, and nothing else. */
static bool check_images(const KmTty *t, const Terminal *m, const Type *type, const KmFrame *f, unsigned long seed, int step) {
    const TermImages *there=&m->images; unsigned count=0; const char *wrong=NULL;
    if(!pictures) return true;
    if(sixels) for(unsigned y=0;y<t->rows && !wrong;++y) for(unsigned x=0;x<t->cols;++x) {
        unsigned want=0; for(size_t i=0;i<f->image_count;++i) { const KmFrameImage *p=&f->images[i]; if(x>=p->x && x<p->x+p->cols && y>=p->y && y<p->y+p->rows) want=p->image->id+1; }
        if(there->pixels[y*t->cols+x]!=want) wrong=want?"a Sixel image is damaged":"a Sixel image is still there";
    }
    else { bool used[256]={false}; const TermPlace *below=NULL; for(size_t i=0;i<f->image_count && !wrong;++i) {
        const KmFrameImage *p=&f->images[i]; int32_t image=0,place=0; bool found=false; const TermPlace *best=NULL; if(i && p->pane!=f->images[i-1].pane) below=NULL;
        if(p->holders && !km_tty_holder(t,(unsigned)i+1,&image,&place)) { wrong="no numbers for placeholders"; break; }
        for(unsigned k=0;k<there->place_count && !found;++k) {
            const TermPlace *g=&there->places[k]; if(p->holders!=g->holders) continue;
            if(p->holders) { found=g->image==((uint32_t)image&0xffffff) && g->id==((uint32_t)place&0xffffff) && g->cols_asked==p->how.cols && g->rows_asked==p->how.rows; continue; }
            /* It can be higher than the program said, but above what is below it, and on the same side of the text. */
            bool here=g->x==(int)p->x && g->y==(int)p->y && g->from_x==p->from_x*CELL_WIDTH && g->from_y==p->from_y*CELL_HEIGHT && g->width==p->cols*CELL_WIDTH &&
                g->height==p->rows*CELL_HEIGHT && g->z>=p->how.z && (g->z<0)==(p->how.z<0) && !g->left && !g->top && !g->cols_asked && !g->rows_asked;
            if(!here || k>=KM_COUNT(used) || used[k] || (below && g->z!=-1 && (g->z<below->z || (g->z==below->z && g->image<below->image)))) continue;
            if(!best || g->z<best->z || (g->z==best->z && g->image<best->image)) best=g;
        }
        if(best) { used[best-there->places]=found=true; below=best; }
        if(!found) wrong="an image is not where it should be"; else ++count;
    } }
    if(!wrong && !sixels && count!=there->place_count) wrong="images that nobody wants";
    if(wrong) fprintf(stderr,"%s, seed %lu, step %d: %s\n",type->name,seed,step,wrong);
    return !wrong;
}

static int32_t plain_colour(int32_t c) {
    if(c&KM_COLOUR_256 && !(c&KM_COLOUR_RGB)) { int n=c&0xff; return n<8?n:n<16?90+n-8:c; }
    return c;
}
static bool symbol(const KmCell *c) { return c->size>1 && ((uint8_t)c->text[0]>=0xf0 || !memcmp(c->text,"\342\234\224",3) || !memcmp(c->text,"\342\235\244",3)); }
/* Whether the terminal shows wanted cell x. */
static bool shows(const KmTty *t, const Terminal *m, const Type *type, unsigned x, unsigned y) {
    const KmCell *want=&t->wanted[y][x],*got=term_cell(m,x,y),*before=x?want-1:want;
    if(want->flags&KM_CELL_PADDING) {
        if(type->narrow_emoji && (uint8_t)before->text[0]>=0xf0) return got->size==1 && got->text[0]==' ';
        return got->flags&KM_CELL_PADDING && got->bg==plain_colour(want->bg);
    }
    /* A symbol that the terminal thinks is wider loses to its neighbour. */
    if(type->wide_emoji && symbol(want)) return true;
    if(type->wide_emoji && x && symbol(before) && got->flags&KM_CELL_PADDING) return false;
    if(got->size!=want->size || memcmp(got->text,want->text,want->size) || got->attr!=want->attr || got->bg!=plain_colour(want->bg)) return false;
    if(got->fg!=plain_colour(want->fg) || plain_colour(got->us)!=plain_colour(want->us)) return false;
    if(!want->link!=!got->link) return false;
    if(want->link) {
        const KmTtyLink *l=&t->links[want->link-1]; char text[256];
        snprintf(text,sizeof(text),"8;%s%s;%s",*l->id?"id=":"",l->id,l->uri);
        if(strcmp(text,m->seen[got->link-1])) return false;
    }
    return true;
}
static bool check(const KmTty *t, const Terminal *m, const Type *type, const KmFrame *f, unsigned long seed, int step) {
    for(unsigned y=0;y<t->rows;++y) for(unsigned x=0;x<t->cols;++x) {
        if(shows(t,m,type,x,y)) continue;
        const KmCell *want=&t->wanted[y][x],*got=term_cell(m,x,y);
        fprintf(stderr,"%s, seed %lu, step %d: cell %u,%u of %ux%u is \"%.*s\" %x %x/%x/%x %u, not \"%.*s\" %x %x/%x/%x %u\n",type->name,seed,step,x,y,t->cols,t->rows,
            got->size,got->text,got->attr,(unsigned)got->fg,(unsigned)got->bg,(unsigned)got->us,got->link,
            want->size,want->text,want->attr,(unsigned)want->fg,(unsigned)want->bg,(unsigned)want->us,want->link);
        return false;
    }
    /* What the writer thinks to be blank for the rest of a row, and does not look at. */
    for(unsigned y=0;y<t->rows;++y) for(unsigned x=0;x<t->cols;++x) {
        const KmCell blank=KM_CELL_DEFAULT,*a=&t->shown[y][x],*b=&t->wanted[y][x];
        if((x<t->shown_ends[(size_t)(t->shown[y]-t->shown_cells)/t->cols] || !memcmp(a,&blank,sizeof(blank))) &&
           (x<t->wanted_ends[(size_t)(t->wanted[y]-t->wanted_cells)/t->cols] || !memcmp(b,&blank,sizeof(blank)))) continue;
        fprintf(stderr,"%s, seed %lu, step %d: row %u does not end before %u\n",type->name,seed,step,y,x); return false;
    }
    unsigned cx=f->cx<t->cols?f->cx:t->cols-1;
    if(m->x!=cx || m->y!=f->cy || m->pending) { fprintf(stderr,"%s, seed %lu, step %d: cursor %u,%u not %u,%u\n",type->name,seed,step,m->x,m->y,cx,f->cy); return false; }
    const KmCell plain=KM_CELL_DEFAULT;
    if(m->pen.attr || m->pen.fg!=plain.fg || m->pen.bg!=plain.bg || m->pen.link || m->charset || m->sync || !m->wrap || m->top || m->bottom!=t->rows-1) {
        fprintf(stderr,"%s, seed %lu, step %d: left in a strange state\n",type->name,seed,step); return false;
    }
    if(m->mistakes) { fprintf(stderr,"%s, seed %lu, step %d: %s\n",type->name,seed,step,m->mistake); return false; }
    return true;
}
static const char *visible(const KmBuf *b) {
    static char text[400]; size_t n=0;
    for(size_t i=0;i<km_buf_length(b) && n<sizeof(text)-5;++i) {
        uint8_t c=km_buf_data(b)[i]; n+=(size_t)snprintf(text+n,sizeof(text)-n,c<' ' || c>126?"\\%03o":"%c",c);
    }
    return text;
}
static size_t total,full;
static bool run(const Type *type, unsigned long seed, int steps) {
    state=seed*7919+1; any(1); other_state=seed*31+7;
    unsigned cols=1+any(any(6)?any(3)?60:200:4),rows=1+any(any(3)?20:60); if(rows<2) rows=2;
    KmBuf out={0}; Terminal m={.am=type->am,.xenl=type->xenl,.bce=type->bce,.narrow_emoji=type->narrow_emoji,.wide_emoji=type->wide_emoji};
    KmTtyConfig config={.term="test",.capabilities=type->caps,.features=type->features,.utf8=type->utf8,.escape_time_ms=10};
    KmTty *t=km_tty_new(&config,NULL,NULL,&out,NULL); KmFrame *f=km_frame_new(cols,rows); bool good=true;
    sixels=type->features && strstr(type->features,"sixel"); pictures=sixels || (type->features && strstr(type->features,",kitty")) || !strcmp(type->name,"xterm, images"); holder_rows=0;
    if(pictures) { m.images.cell_width=CELL_WIDTH; m.images.cell_height=CELL_HEIGHT; km_tty_cell_size(t,CELL_WIDTH,CELL_HEIGHT); }
    term_init(&m,cols,rows);
    km_tty_resize(t,cols,rows); km_tty_start(t); random_frame(f);
    for(int step=0;step<steps && good;++step) {
        if(step) change_frame(f);
        if(pictures) change_images(f);
        if(any(40)==0) { km_tty_invalidate(t); term_garbage(&m,step+1u); }
        if(any(60)==0 && km_tty_has(t,KM_TTYC_SGR0)) { static const char raw[]="\033[3;3H\033[31mx"; km_tty_raw(t,raw,sizeof(raw)-1); km_tty_invalidate(t); }
        if(any(80)==0) {
            cols=1+any(any(6)?80:4); rows=2+any(24); term_free(&m); term_init(&m,cols,rows);
            km_frame_resize(f,cols,rows); random_frame(f); km_tty_resize(t,cols,rows); holder_rows=0;
        }
        if(drawn) mark(f);
        remember(f); draw(t,f);
        for(int more=0;more<200 && km_tty_sending(t);++more) if(km_tty_send(t)) draw(t,f);
        term_write(&m,(const char *)km_buf_data(&out),km_buf_length(&out)); total+=km_buf_length(&out); full+=(size_t)cols*rows;
        km_buf_clear(&out);
        good=check(t,&m,type,f,seed,step) && check_images(t,&m,type,f,seed,step);
        if(good) { if(other(2)) memset(f->changed,true,f->rows); draw(t,f); if(km_buf_length(&out)) { fprintf(stderr,"%s, seed %lu, step %d: the same frame again sent \"%s\"\n",type->name,seed,step,visible(&out)); good=false; } }
    }
    km_tty_stop(t); term_write(&m,(const char *)km_buf_data(&out),km_buf_length(&out));
    if(good && pictures && (m.images.image_count || m.images.place_count)) { fprintf(stderr,"%s, seed %lu: images are left at the end\n",type->name,seed); good=false; }
    for(unsigned i=0;i<IMAGES;++i) drop_image(f,i);
    km_tty_free(t); km_frame_free(f); km_buf_free(&out); term_free(&m);
    return good;
}
int main(int argc, char **argv) {
    unsigned long first=argc>1?strtoul(argv[1],NULL,10):1,count=argc>2?strtoul(argv[2],NULL,10):150;
    /* One process for each type, to use every processor. */
    for(size_t i=0;i<KM_COUNT(types);++i) if(!fork()) {
        unsigned failed=0;
        for(unsigned long seed=first;seed<first+count && failed<2;++seed) if(!run(&types[i],seed,40)) ++failed;
        /* These once left half a character in front of a symbol in the last column. */
        if(argc<2) for(unsigned long seed=5316;seed<=5331;seed+=15) failed+=!run(&types[i],seed,40);
        fprintf(stderr,"# %s: %.2f bytes per cell\n",types[i].name,(double)total/(double)full);
        exit(failed!=0);
    }
    for(size_t i=0;i<KM_COUNT(types);++i) { int status=1; wait(&status); CHECK_INT(status,0); }
    return test_result();
}
