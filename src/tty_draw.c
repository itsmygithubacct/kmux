/* SPDX-License-Identifier: MIT */
#include "tty_internal.h"
#include "utf8.h"
#include <string.h>

/* Makes the terminal show a frame by sending what differs from what it shows. t->shown is
 * what we know to be on the terminal, cell by cell; a cell we are not sure about is marked
 * unknown and is always sent. That is the rule that keeps the terminal right: whatever is
 * sent, everything it may have touched is updated in t->shown or marked. */

enum { UNKNOWN=KM_TTY_BLANK_ANY, LINKS_MAX=16384, LINK_BYTES_MAX=8*1024*1024 };
static const KmCell plain=KM_CELL_DEFAULT;

static KmCell *shown_at(const KmTty *t, unsigned x, unsigned y) { return &t->shown[y][x]; }
static KmCell *wanted_at(const KmTty *t, unsigned x, unsigned y) { return &t->wanted[y][x]; }
static unsigned *shown_end(const KmTty *t, unsigned y) { return &t->shown_ends[(size_t)(t->shown[y]-t->shown_cells)/t->cols]; }
static unsigned *wanted_end(const KmTty *t, unsigned y) { return &t->wanted_ends[(size_t)(t->wanted[y]-t->wanted_cells)/t->cols]; }
static unsigned larger(unsigned a, unsigned b) { return a>b?a:b; }
/* Resolved cells have zeros after their text. */
static inline bool same(const KmCell *a, const KmCell *b) {
    uint64_t x,y; memcpy(&x,a->text,sizeof(x)); memcpy(&y,b->text,sizeof(y));
    return x==y && a->size==b->size && a->attr==b->attr && a->fg==b->fg && a->bg==b->bg && a->us==b->us && a->link==b->link &&
        a->flags==b->flags && a->width==b->width && (a->size<=sizeof(x) || a->size>KM_CELL_BYTES || !memcmp(a->text,b->text,a->size));
}
static bool is_padding(const KmCell *c) { return c->flags&KM_CELL_PADDING; }
/* Erasing leaves the current background only on some terminals. */
static bool can_erase(const KmTty *t, const KmCell *c) {
    return c->size==1 && c->text[0]==' ' && !c->attr && !c->link &&
        c->fg==KM_COLOUR_DEFAULT && !c->flags && (c->bg==KM_COLOUR_DEFAULT || km_tty_number(t,KM_TTYC_BCE));
}

bool km_tty_erases_colour(const KmTty *t) { return km_tty_number(t,KM_TTYC_BCE)!=0; }

/* The size and what is known about the screen. */
void km_tty_invalidate(KmTty *t) {
    for(size_t i=0;i<(size_t)t->cols*t->rows;++i) { t->shown_cells[i]=plain; t->shown_cells[i].size=UNKNOWN; }
    for(unsigned y=0;y<t->rows;++y) { t->joined[y]=0; t->stale[y]=true; t->shown_ends[y]=t->cols; }
    t->cx=t->cy=KM_TTY_UNKNOWN; t->pen_known=false; t->resolve_all=t->lost=true; km_tty_images_unknown(t);
}
void km_tty_resize(KmTty *t, unsigned cols, unsigned rows) {
    size_t row;
    if(__builtin_mul_overflow((size_t)cols,sizeof(KmCell),&row)) km_fatal("terminal of %u columns",cols);
    t->shown_cells=km_realloc(t->shown_cells,rows,row); t->wanted_cells=km_realloc(t->wanted_cells,rows,row);
    t->shown=km_realloc(t->shown,rows,sizeof(*t->shown)); t->wanted=km_realloc(t->wanted,rows,sizeof(*t->wanted));
    t->shown_ends=km_realloc(t->shown_ends,rows,sizeof(*t->shown_ends)); t->wanted_ends=km_realloc(t->wanted_ends,rows,sizeof(*t->wanted_ends));
    t->stale=km_realloc(t->stale,rows,sizeof(*t->stale)); t->matches=km_realloc(t->matches,rows,sizeof(*t->matches));
    t->joined=km_realloc(t->joined,rows,1); t->hashes=km_realloc(t->hashes,rows,2*sizeof(*t->hashes));
    t->cols=cols; t->rows=rows;
    for(size_t i=0;i<(size_t)cols*rows;++i) t->shown_cells[i]=t->wanted_cells[i]=plain;
    for(unsigned y=0;y<rows;++y) { t->shown[y]=t->shown_cells+(size_t)y*cols; t->wanted[y]=t->wanted_cells+(size_t)y*cols; t->shown_ends[y]=t->wanted_ends[y]=0; }
    km_tty_invalidate(t);
}

/* Links. Cells hold a number, so the same link must keep its number from frame to frame. */
void km_tty_free_links(KmTty *t) {
    for(uint32_t i=0;i<t->link_count;++i) { km_free(t->links[i].uri); km_free(t->links[i].id); }
    km_free(t->links); km_free(t->link_buckets); km_free(t->link_map);
    t->links=NULL; t->link_buckets=t->link_map=NULL;
    t->link_count=t->link_capacity=t->link_bucket_count=0; t->link_bytes=t->link_map_size=0;
}
static void limit_links(KmTty *t) {
    if(t->link_count<LINKS_MAX && t->link_bytes<LINK_BYTES_MAX) return;
    if(t->pen.link) km_tty_reset_pen(t);
    for(size_t i=0;i<(size_t)t->cols*t->rows;++i) if(t->shown_cells[i].link) { t->shown_cells[i]=plain; t->shown_cells[i].size=UNKNOWN; }
    if(t->rows) memset(t->stale,true,t->rows*sizeof(*t->stale));
    t->resolve_all=true; km_tty_free_links(t);
}
static bool safe_text(const char *s, char forbidden) {
    for(;*s;++s) {
        uint8_t b=(uint8_t)*s;
        if(b<' ' || b==0177 || *s==forbidden || (b==0xc2 && (uint8_t)s[1]<0xa0)) return false;
    }
    return true;
}
static uint32_t hash_text(uint32_t h, const char *s) {
    for(;*s;++s) h=(h^(uint8_t)*s)*16777619u;
    return (h^0xff)*16777619u;
}
static uint32_t link_number(KmTty *t, const char *uri, const char *id) {
    if(!uri || !*uri || !id || !safe_text(uri,0x7f) || !safe_text(id,';')) return 0;
    uint32_t hash=hash_text(hash_text(2166136261u,uri),id);
    if(t->link_count>=t->link_capacity) {
        t->link_capacity=t->link_capacity?t->link_capacity*2:16;
        t->links=km_realloc(t->links,t->link_capacity,sizeof(*t->links));
        t->link_bucket_count=t->link_capacity;
        t->link_buckets=km_realloc(t->link_buckets,t->link_bucket_count,sizeof(*t->link_buckets));
        memset(t->link_buckets,0,t->link_bucket_count*sizeof(*t->link_buckets));
        for(uint32_t i=0;i<t->link_count;++i) {
            uint32_t *bucket=&t->link_buckets[t->links[i].hash&(t->link_bucket_count-1)];
            t->links[i].next=*bucket; *bucket=i+1;
        }
    }
    uint32_t *bucket=&t->link_buckets[hash&(t->link_bucket_count-1)];
    for(uint32_t i=*bucket;i;i=t->links[i-1].next)
        if(t->links[i-1].hash==hash && !strcmp(t->links[i-1].uri,uri) && !strcmp(t->links[i-1].id,id)) return i;
    t->links[t->link_count]=(KmTtyLink){km_strdup(uri),km_strdup(id),hash,*bucket};
    t->link_bytes+=strlen(uri)+strlen(id);
    return *bucket=++t->link_count;
}
static uint32_t map_link(KmTty *t, const KmFrame *f, uint32_t link) {
    enum { NOT_YET=UINT32_MAX };
    if(!link || link>f->link_count) return 0;
    if(!t->link_map_size) { /* first link of this frame */
        t->link_map=km_realloc(t->link_map,f->link_count,sizeof(*t->link_map)); t->link_map_size=f->link_count;
        memset(t->link_map,0xff,f->link_count*sizeof(*t->link_map));
    }
    uint32_t *n=&t->link_map[link-1];
    if(*n==NOT_YET) *n=link_number(t,f->links[link-1].uri,f->links[link-1].id);
    return *n;
}

/* What the terminal should show. */

static void make_blank(KmCell *c) {
    c->text[0]=' '; memset(c->text+1,0,sizeof(c->text)-1);
    c->size=c->width=1; c->flags=0;
}
/* A placeholder, with the numbers that its image has in this terminal. */
static void resolve_holder(const KmTty *t, KmCell *in) {
    int32_t image,place; if(!km_tty_holder(t,(unsigned)in->fg,&image,&place)) { make_blank(in); in->fg=KM_COLOUR_DEFAULT; in->flags=0; return; }
    in->fg=image; in->us=place; in->flags=0;
}
static bool is_plain_text(const KmCell *c) {
    return c->size==1 && c->width==1 && !c->flags && c->text[0]>=' ' && c->text[0]<0x7f && !(c->attr&KM_ATTR_CHARSET);
}
static void resolve_row(KmTty *t, const KmFrame *f, unsigned y) {
    const KmCell *from=f->row[y],*like=NULL,*done=NULL; /* the last plain character, and what became of it */
    unsigned cols=f->cols<t->cols?f->cols:t->cols;
    for(unsigned x=0;x<cols;) {
        const KmCell *c=&from[x]; KmCell *out=wanted_at(t,x,y); bool easy=is_plain_text(c);
        if(easy && like && c->attr==like->attr && c->fg==like->fg && c->bg==like->bg && c->us==like->us && c->link==like->link) {
            *out=*done; out->text[0]=c->text[0]; ++x; continue;
        }
        KmCell in=*c; unsigned end=x+1;
        if(in.link) in.link=map_link(t,f,in.link);
        if(in.flags&KM_CELL_IMAGE) {
            resolve_holder(t,&in); km_tty_resolve(t,&in,out);
            out->fg=in.fg; out->us=in.us; x=end; continue;
        }
        if(!is_padding(&in)) {
            unsigned width=in.width>1?in.width:1;
            while(end<cols && end-x<width && is_padding(&from[end])) ++end;
            /* Half of a wide character cannot be shown. */
            if(!(in.flags&KM_CELL_TAB) && end-x<width) in.width=0;
        }
        km_tty_resolve(t,&in,out);
        if(out->width==2) { KmCell rest=*out; make_blank(&rest); rest.flags=KM_CELL_PADDING; rest.size=0; rest.width=0; out[1]=rest; }
        else for(unsigned i=1;i<end-x;++i) out[i]=*out; /* a tab, or a wide character this terminal does not have */
        if(easy) { like=c; done=out; }
        x=end;
    }
    for(unsigned x=cols;x<t->cols;++x) *wanted_at(t,x,y)=plain;
    unsigned end=cols; while(end && same(&t->wanted[y][end-1],&plain)) --end;
    *wanted_end(t,y)=end;
}
/* Wants what the terminal shows. False if that is not known. */
static bool keep_row(KmTty *t, unsigned y) {
    for(unsigned x=0;x<t->cols;++x) if(shown_at(t,x,y)->size==UNKNOWN) return false;
    memcpy(t->wanted[y],t->shown[y],t->cols*sizeof(**t->wanted)); *wanted_end(t,y)=*shown_end(t,y); return true;
}
/* Afterwards rows that are not stale show what is wanted. True if wanted moved with the frame, and matches is set. */
static bool resolve_frame(KmTty *t, KmFrame *f) {
    bool same_size=f->cols==t->cols && f->rows==t->rows,all=t->resolve_all || !same_size;
    if(f->moved && !f->scroll_lines) all=true; /* someone took the hint away */
    for(unsigned y=0;y<f->rows && f->moved;++y) all=all || f->kept[y]; /* they stay where they are, and the others not */
    t->link_map_size=0;
    bool moved=!all && f->moved;
    if(moved) {
        unsigned top=f->scroll_top,count=f->scroll_bottom-top+1,by=f->scroll_lines;
        km_rotate_rows(t->wanted+top,count,by);
        for(unsigned y=0;y<count;++y) { t->matches[top+y]=y+by<count && !t->stale[top+y+by]; }
        memset(t->stale+top,true,count*sizeof(*t->stale));
    }
    for(unsigned y=0;y<t->rows;++y) {
        if(y>=f->rows) { for(unsigned x=0;x<t->cols;++x) *wanted_at(t,x,y)=plain; *wanted_end(t,y)=0; t->stale[y]=true; continue; }
        if(same_size && f->kept[y] && keep_row(t,y)) { t->stale[y]=false; f->changed[y]=true; continue; }
        if(!all && !f->changed[y]) continue;
        resolve_row(t,f,y); t->stale[y]=true; t->matches[y]=false; f->changed[y]=false;
    }
    t->resolve_all=!same_size;
    km_free(t->link_map); t->link_map=NULL; t->link_map_size=0;
    /* Writing the last cell of the screen scrolls it, or may do so, unless the terminal waits
     * for the next character before it wraps. */
    if(!km_tty_number(t,KM_TTYC_AM) || !km_tty_number(t,KM_TTYC_XENL)) {
        KmCell *last=wanted_at(t,t->cols-1,t->rows-1);
        if(is_padding(last)) { make_blank(last-1); last[-1].attr=0; last[-1].link=0; last[-1].fg=last[-1].us=KM_COLOUR_DEFAULT; }
        if(!can_erase(t,last)) { int32_t bg=last->bg; *last=plain; last->bg=bg; if(!can_erase(t,last)) last->bg=KM_COLOUR_DEFAULT; }
        *wanted_end(t,t->rows-1)=t->cols; t->stale[t->rows-1]=t->resolve_all=true;
    }
    return moved;
}

/* Moving the cursor. */

typedef struct { char text[48]; size_t size; } Best;
static void offer(Best *best, const void *text, size_t n) {
    if(n && n<best->size) { memcpy(best->text,text,n); best->size=n; }
}
/* parameter is negative for a capability without one. */
static void offer_code(KmTty *t, Best *best, KmTtyCode code, int parameter, int times) {
    if(!km_tty_has(t,code)) return;
    km_buf_clear(&t->scratch);
    for(int i=0;i<times && km_buf_length(&t->scratch)<best->size;++i) {
        if(parameter<0) km_buf_add_string(&t->scratch,km_tty_string(t,code));
        else if(!km_terminfo_expand(&t->scratch,km_tty_string(t,code),&parameter,1)) return;
    }
    offer(best,km_buf_data(&t->scratch),km_buf_length(&t->scratch));
}
static void offer_relative(KmTty *t, Best *best, int distance, KmTtyCode one_back, KmTtyCode back, KmTtyCode one_on, KmTtyCode on) {
    int n=distance<0?-distance:distance;
    if(n<8) offer_code(t,best,distance<0?one_back:one_on,-1,n);
    offer_code(t,best,distance<0?back:on,n,1);
}
/* To a column that exists, so not to where a wrap is pending. */
static void move(KmTty *t, unsigned x, unsigned y) {
    Best best={.size=sizeof(best.text)+1};
    if(t->cx==x && t->cy==y) return;
    if(t->cy!=KM_TTY_UNKNOWN && t->cx<t->cols) {
        int dx=(int)x-(int)t->cx,dy=(int)y-(int)t->cy;
        if(!x && dy>=0 && dy<4) offer(&best,"\r\n\n\n",(size_t)dy+1);
        if(!dy) {
            offer_relative(t,&best,dx,KM_TTYC_CUB1,KM_TTYC_CUB,KM_TTYC_CUF1,KM_TTYC_CUF);
            offer_code(t,&best,KM_TTYC_HPA,(int)x,1);
        } else if(!dx) {
            offer_relative(t,&best,dy,KM_TTYC_CUU1,KM_TTYC_CUU,KM_TTYC_CUD1,KM_TTYC_CUD);
            offer_code(t,&best,KM_TTYC_VPA,(int)y,1);
        }
    }
    if(!x && !y) offer_code(t,&best,KM_TTYC_HOME,-1,1);
    if(best.size>4) { /* cup is never shorter */
        km_buf_clear(&t->scratch);
        km_terminfo_expand(&t->scratch,km_tty_string(t,KM_TTYC_CUP),(int[]){(int)y,(int)x},2);
        offer(&best,km_buf_data(&t->scratch),km_buf_length(&t->scratch));
    }
    if(best.size<=sizeof(best.text)) km_buf_add(t->out,best.text,best.size);
    t->cx=x; t->cy=y;
}

void km_tty_move(KmTty *t, unsigned x, unsigned y) { move(t,x,y); }

/* Drawing. */

static void mark_unknown(KmTty *t, unsigned x, unsigned y) {
    if(x<t->cols) { *shown_at(t,x,y)=plain; shown_at(t,x,y)->size=UNKNOWN; t->stale[y]=true; *shown_end(t,y)=t->cols; }
}
/* The cells from x to end are about to change. A wide character that is cut loses its other half, and
 * what the terminal puts there is its own business. */
static void cut(KmTty *t, unsigned x, unsigned end, unsigned y) {
    if(x && is_padding(shown_at(t,x,y))) mark_unknown(t,x-1,y);
    if(end<t->cols && is_padding(shown_at(t,end,y))) mark_unknown(t,end,y);
}
static void fill_shown(KmTty *t, unsigned x, unsigned end, unsigned y, int32_t bg) {
    *shown_end(t,y)=!x && end==t->cols && bg==plain.bg?0:t->cols;
    cut(t,x,end,y);
    for(;x<end;++x) { *shown_at(t,x,y)=plain; shown_at(t,x,y)->bg=bg; }
}
static void erase_pen(KmTty *t, int32_t bg) { KmCell c=plain; c.bg=bg; km_tty_set_pen(t,&c); }

/* Whether terminals agree on how many columns the character has. Unicode has changed its mind about
 * symbols and emoji, and sequences of several code points are drawn in many ways. */
static bool width_is_certain(const KmCell *c) {
    uint32_t code; int n; unsigned width=1;
    if(c->size==1) return c->width==1;
    n=km_utf8_decode(c->text,c->size,&code);
    if(n<1) return false;
    if(code==KM_HOLDER) return c->width==1; /* terminals that know it agree */
    if((code>=0x2300 && code<0x2500) || (code>=0x2600 && code<0x2800) || (code>=0x2900 && code<0x2e80)) return false;
    if((code>=0xa4d0 && code<0xac00) || (code>=0xd7a4 && code<0xf900) || (code>=0xfb00 && code<0xff01) || code>=0xff61) return false;
    if(code==0x303d || code==0x303f || code==0x3297 || code==0x3299 || (code>=0x3248 && code<0x3250) || (code>=0x4dc0 && code<0x4e00)) return false;
    if(code>=0x1100 && code<0x1200) return false; /* parts of Hangul syllables join */
    if(code==0xad || (code>=0x600 && code<0x606)) return false; /* a soft hyphen may have no width */
    if(code>=0x2e80) width=2;
    if(c->width!=width) return false;
    for(unsigned i=(unsigned)n;i<c->size;i+=(unsigned)n) {
        n=km_utf8_decode(c->text+i,c->size-i,&code);
        if(n<1 || code<0x300 || code>=0x370) return false;
    }
    return true;
}
static void after_text(KmTty *t, unsigned x, unsigned y) {
    t->cx=x; t->cy=y;
    /* Only terminals that wait with the wrap are the same here. */
    if(x>=t->cols && !(km_tty_number(t,KM_TTYC_AM) && km_tty_number(t,KM_TTYC_XENL))) t->cx=t->cy=KM_TTY_UNKNOWN;
}
/* Writes wanted cell x. joins: the cursor waits at the end of the row above, and the text goes on from there. */
static void write_cell(KmTty *t, unsigned x, unsigned y, bool joins) {
    const KmCell *c=wanted_at(t,x,y); unsigned end=x+c->width; bool certain=width_is_certain(c),edge=!certain && end>=t->cols;
    if(!certain) joins=false;
    if(edge && !t->vt100) {
        /* It could wrap and spoil the next row, and there is no way to prevent that. */
        KmCell blank=*c; make_blank(&blank); km_tty_set_pen(t,&blank); move(t,x,y);
        for(unsigned i=x;i<end;++i) km_buf_add_byte(t->out,' ');
    } else {
        km_tty_set_pen(t,c);
        if(!joins) move(t,x,y);
        if(!certain && c->width==2 && !is_padding(shown_at(t,x+1,y))) {
            /* If it is narrow after all, its second column must not show what was there. */
            km_buf_add_string(t->out,"  "); after_text(t,end,y);
            if(end>=t->cols) t->cx=t->cy=KM_TTY_UNKNOWN;
            move(t,x,y);
        }
        if(edge) km_buf_add_string(t->out,"\033[?7l");
        if(edge && t->cols==1) km_buf_add_string(t->out," \r"); /* if it is wide, there is no room and nothing is drawn */
        /* End what the pane before the border began, and begin anew after it. */
        if(c->flags&KM_CELL_ISOLATE) km_buf_add_string(t->out,"\342\201\251");
        km_buf_add(t->out,c->text,c->size);
        if(c->flags&KM_CELL_ISOLATE) km_buf_add_string(t->out,"\342\201\246");
        if(edge) km_buf_add_string(t->out,"\033[?7h");
    }
    cut(t,x,end,y);
    for(unsigned i=x;i<end;++i) *shown_at(t,i,y)=*wanted_at(t,i,y);
    after_text(t,end,y);
    if(certain) return;
    t->cx=t->cy=KM_TTY_UNKNOWN; mark_unknown(t,end,y);
    if(edge && t->vt100 && x && x==t->cols-1) {
        /* If it is wide after all, it went over the cell before it. */
        unsigned before=x-1-(x>1 && is_padding(wanted_at(t,x-1,y))?1:0);
        write_cell(t,before,y,false);
        *shown_at(t,x,y)=*c; /* as right as it can be: again would change nothing */
    }
}
static bool differs(const KmTty *t, unsigned x, unsigned y) { return !same(shown_at(t,x,y),wanted_at(t,x,y)); }
void km_tty_mark(KmTty *t, unsigned x, unsigned y, unsigned cols, unsigned rows) {
    for(unsigned row=y;row<t->rows && row-y<rows;++row) for(unsigned at=x;at<t->cols && at-x<cols;++at) mark_unknown(t,at,row);
}
/* The first column from x on where two rows are not the same, or n. Cells that are the same mostly are copies of one
 * another, so many of them are compared as memory first. That can only say "different" too often. */
static unsigned next_difference(const KmCell *a, const KmCell *b, unsigned x, unsigned n) {
    enum { MANY=16 };
    while(x<n) {
        unsigned end=n-x>MANY?x+MANY:n;
        if(memcmp(a+x,b+x,(end-x)*sizeof(*a))) for(;x<end;++x) if(!same(a+x,b+x)) return x;
        x=end;
    }
    return n;
}

/* A few unchanged cells can be shorter to write again than to jump over. */
static bool bridge(KmTty *t, unsigned x, unsigned y) {
    if(t->cy!=y || t->cx>=x || x-t->cx>4) return false;
    for(unsigned i=t->cx;i<x;++i) {
        const KmCell *c=shown_at(t,i,y);
        if(c->size!=1 || c->flags || c->attr!=t->pen.attr || c->fg!=t->pen.fg || c->bg!=t->pen.bg || c->us!=t->pen.us || c->link!=t->pen.link) return false;
    }
    for(unsigned i=t->cx;i<x;++i) km_buf_add_byte(t->out,(uint8_t)shown_at(t,i,y)->text[0]);
    t->cx=x; return true;
}
/* Draws x and maybe cells after it. Returns the next column. */
static unsigned draw_at(KmTty *t, unsigned x, unsigned y, unsigned limit, bool joins) {
    enum { REPEAT_MIN=10 };
    const KmCell *c=wanted_at(t,x,y); unsigned run=1,changed=1;
    if(is_padding(c)) { /* only its other half was thought to be right */ --x; c=wanted_at(t,x,y); }
    if(c->size==1) while(x+run<limit && same(c,wanted_at(t,x+run,y))) { changed+=differs(t,x+run,y); ++run; }
    if(run>=REPEAT_MIN && changed>=REPEAT_MIN && !joins && !(c->flags&KM_CELL_ISOLATE)) {
        if(can_erase(t,c) && km_tty_has(t,KM_TTYC_ECH)) {
            move(t,x,y); erase_pen(t,c->bg); km_tty_put_1(t,KM_TTYC_ECH,run);
            fill_shown(t,x,x+run,y,c->bg); return x+run;
        }
        if(km_tty_has(t,KM_TTYC_REP) && !(c->attr&KM_ATTR_CHARSET)) {
            write_cell(t,x,y,false);
            /* Not into the last column: what that does to a pending wrap varies. */
            unsigned n=x+run<t->cols?run-1:run-2;
            km_tty_put_2(t,KM_TTYC_REP,(uint8_t)c->text[0],n);
            cut(t,x+1,x+1+n,y);
            for(unsigned i=1;i<=n;++i) *shown_at(t,x+i,y)=*c;
            after_text(t,x+1+n,y); return x+1+n;
        }
    }
    if(!joins) bridge(t,x,y);
    write_cell(t,x,y,joins); return x+c->width;
}
static void draw_row(KmTty *t, unsigned y, bool joins) {
    unsigned tail=t->cols,first,last; *shown_end(t,y)=t->cols; const KmCell *end=wanted_at(t,t->cols-1,y);
    bool corner=y==t->rows-1 && !(km_tty_number(t,KM_TTYC_AM) && km_tty_number(t,KM_TTYC_XENL));
    if(can_erase(t,end)) while(tail && same(wanted_at(t,tail-1,y),end)) --tail;
    first=next_difference(t->shown[y],t->wanted[y],tail,t->cols);
    for(last=t->cols;last>first && !differs(t,last-1,y);) --last;
    /* Erase to the end of the row if that is shorter than spaces, or if the last cell cannot be written. */
    bool erase=first<last && km_tty_has(t,KM_TTYC_EL) && (last-first>3 || (corner && last==t->cols));
    unsigned limit=erase?first:corner?t->cols-1:t->cols;
    for(unsigned x=0;x<limit;) {
        x=next_difference(t->shown[y],t->wanted[y],x,limit); if(x==limit) break;
        x=draw_at(t,x,y,limit,joins && !x);
    }
    /* Drawing may have cut a wide character at the start of the tail. */
    if(limit<t->cols && !erase) erase=differs(t,limit,y) && km_tty_has(t,KM_TTYC_EL);
    if(!erase) return;
    move(t,limit,y); erase_pen(t,end->bg); km_tty_put(t,KM_TTYC_EL);
    fill_shown(t,limit,t->cols,y,end->bg);
}

/* Scrolling. */

/* Of some cells only: rows with different numbers differ, and that is all it has to tell. 0 is for rows that say
 * nothing about scrolling. */
static uint32_t hash_row(const KmCell *c, unsigned n) {
    enum { ALL=24, STEP=7 };
    uint32_t h=2166136261u; bool blank=true;
    for(unsigned x=0;x<n;x+=x<ALL?1:STEP) {
        uint32_t text; memcpy(&text,c[x].text,sizeof(text));
        if(c[x].size==UNKNOWN) return 0;
        h=(h^text)*16777619u; h=(h^(uint32_t)c[x].fg^(uint32_t)c[x].bg<<7^(uint32_t)c[x].attr<<15^c[x].link<<3)*16777619u; h^=h>>15;
        if(text!=' ' || c[x].attr || c[x].bg!=plain.bg) blank=false;
    }
    return blank?0:h|1;
}
/* About how many bytes it takes to turn one row into another, counted until it is a lot. */
static unsigned row_cost(const KmTty *t, const KmCell *from, unsigned y) {
    enum { MUCH=200 };
    const KmCell *to=t->wanted[y]; unsigned text=0,blanks=0,end=*wanted_end(t,y);
    if(from) end=larger(end,t->shown_ends[(size_t)(from-t->shown_cells)/t->cols]);
    for(unsigned x=0;x<end && text<MUCH;++x) {
        if(from) { x=next_difference(from,to,x,end); if(x==end) break; } else if(same(&plain,&to[x])) continue;
        if(to[x].size==1 && to[x].text[0]==' ') blanks=1; else text+=to[x].size;
    }
    return text+(text?6:0)+blanks*8;
}
typedef struct { unsigned top,bottom; int lines; } Shift; /* lines>0 moves up */
/* Whether it takes fewer bytes to scroll. The rows that come new are counted first, as they speak against it. */
static bool shift_saves(const KmTty *t, Shift s, bool matches) {
    enum { COST=32 }; /* bytes to set the region, move, scroll and set the region back */
    int saves=-COST; unsigned lines=(unsigned)(s.lines<0?-s.lines:s.lines),height=s.bottom-s.top+1;
    for(unsigned i=0;i<height;++i) {
        unsigned y=s.lines>0?s.bottom-i:s.top+i; int from=(int)y+s.lines;
        bool right=matches && t->matches[y];
        if(i>=lines && saves>0 && right) continue; /* it can only save more */
        saves+=(int)row_cost(t,t->shown[y],y)-(right?0:(int)row_cost(t,i<lines?NULL:t->shown[from],y));
    }
    return saves>0;
}
/* The distance that most of the changed rows seem to have moved, and the rows it fits. */
static bool find_shift(KmTty *t, Shift *out) {
    enum { ROWS_MAX=512 };
    uint32_t *shown=t->hashes,*wanted=t->hashes+t->rows; unsigned most=1; int lines=0,rows=(int)t->rows;
    if(t->rows>ROWS_MAX) return false;
    for(unsigned y=0;y<t->rows;++y) { /* rows that stay as they are do not count */
        shown[y]=t->stale[y]?hash_row(t->shown[y],t->cols):0; wanted[y]=t->stale[y]?hash_row(t->wanted[y],t->cols):0;
    }
    for(int d=1-rows;d<rows;++d) {
        unsigned count=0;
        for(int y=d<0?-d:0;d && y<rows && y+d<rows;++y) count+=wanted[y] && wanted[y]==shown[y+d] && wanted[y]!=shown[y];
        if(count>most) { most=count; lines=d; }
    }
    if(!lines) return false;
    int top=rows,bottom=-1;
    for(int y=lines<0?-lines:0;y<rows && y+lines<rows;++y)
        if(wanted[y] && wanted[y]==shown[y+lines] && wanted[y]!=shown[y]) {
            int low=lines<0?y+lines:y,high=lines<0?y:y+lines;
            if(low<top) top=low;
            if(high>bottom) bottom=high;
        }
    *out=(Shift){(unsigned)top,(unsigned)bottom,lines}; return true;
}
static void scroll(KmTty *t, Shift s) {
    bool whole=!s.top && s.bottom==t->rows-1; unsigned n=(unsigned)(s.lines<0?-s.lines:s.lines),height=s.bottom-s.top+1;
    km_tty_reset_pen(t); /* new rows get its background */
    km_tty_images_moved(t,s.top,s.bottom);
    if(!whole) { km_tty_put_2(t,KM_TTYC_CSR,s.top,s.bottom); t->cx=t->cy=KM_TTY_UNKNOWN; }
    if(s.lines>0) {
        move(t,0,s.bottom);
        if(n>1 && km_tty_has(t,KM_TTYC_INDN)) km_tty_put_1(t,KM_TTYC_INDN,n);
        else for(unsigned i=0;i<n;++i) { if(km_tty_has(t,KM_TTYC_IND)) km_tty_put(t,KM_TTYC_IND); else km_buf_add_byte(t->out,'\n'); }
        km_rotate_rows(t->shown+s.top,height,n);
        memmove(t->joined+s.top,t->joined+s.top+n,height-n);
    } else {
        move(t,0,s.top);
        if(n>1 && km_tty_has(t,KM_TTYC_RIN)) km_tty_put_1(t,KM_TTYC_RIN,n);
        else for(unsigned i=0;i<n;++i) km_tty_put(t,KM_TTYC_RI);
        km_rotate_rows(t->shown+s.top,height,height-n);
        memmove(t->joined+s.top+n,t->joined+s.top,height-n);
    }
    for(unsigned i=0;i<n;++i) {
        unsigned y=s.lines>0?s.bottom-i:s.top+i;
        for(unsigned x=0;x<t->cols;++x) *shown_at(t,x,y)=plain;
        *shown_end(t,y)=0; t->joined[y]=0;
    }
    memset(t->stale+s.top,true,height*sizeof(*t->stale));
    /* The rows at the edges are no longer next to what they went on from. */
    t->joined[s.lines>0?s.bottom-n:s.bottom]=0;
    if(s.top) t->joined[s.top-1]=0;
    if(!whole) { km_tty_put_2(t,KM_TTYC_CSR,0,t->rows-1); t->cx=t->cy=KM_TTY_UNKNOWN; }
}
static bool can_shift(const KmTty *t, Shift s) {
    if(!s.lines || s.top>=s.bottom || s.bottom>=t->rows || (unsigned)(s.lines<0?-s.lines:s.lines)>s.bottom-s.top) return false;
    if((s.top || s.bottom!=t->rows-1) && !km_tty_has(t,KM_TTYC_CSR)) return false;
    return s.lines>0 || km_tty_has(t,KM_TTYC_RI);
}
static void scroll_if_shorter(KmTty *t, const KmFrame *f, unsigned changed, bool moved) {
    Shift hint={f->scroll_top,f->scroll_bottom,f->scroll_lines<t->rows?(int)f->scroll_lines:0},found={0};
    if(can_shift(t,hint) && shift_saves(t,hint,moved)) {
        scroll(t,hint);
        if(moved) for(unsigned y=hint.top;y<=hint.bottom;++y) t->stale[y]=!t->matches[y];
        return;
    }
    if(changed>2 && find_shift(t,&found) && can_shift(t,found) && shift_saves(t,found,false)) scroll(t,found);
}

/* The rest of the screen is blank: erase it in one go. */
static void erase_below(KmTty *t, unsigned rows) {
    unsigned y=t->rows,changed=0;
    if(rows<3 || !km_tty_has(t,KM_TTYC_ED)) return;
    for(;y;--y) {
        bool differ=false;
        for(unsigned x=0;x<t->cols;++x) {
            if(!same(wanted_at(t,x,y-1),&plain)) goto found;
            differ|=differs(t,x,y-1);
        }
        changed+=differ;
    }
found:
    if(changed<3) return;
    move(t,0,y); erase_pen(t,KM_COLOUR_DEFAULT); km_tty_put(t,KM_TTYC_ED);
    for(;y<t->rows;++y) { fill_shown(t,0,t->cols,y,KM_COLOUR_DEFAULT); t->joined[y]=0; }
}
/* A row that goes on in the next one: if the terminal wraps by itself between them, it knows that they
 * belong together and copies them as one line. So both ends have to be written, one after the other. */
static void prepare_joins(KmTty *t, const KmFrame *f) {
    if(!km_tty_number(t,KM_TTYC_AM) || !km_tty_number(t,KM_TTYC_XENL)) return;
    for(unsigned y=0;y<t->rows;++y) {
        bool joined=y+1<t->rows && y+1<f->rows && f->cols==t->cols && f->wrapped[y];
        if(joined && (!t->joined[y] || differs(t,0,y+1) || differs(t,t->cols-1,y))) {
            const KmCell *end=wanted_at(t,t->cols-1,y);
            unsigned x=t->cols-1-(is_padding(end)?1:0);
            if(width_is_certain(wanted_at(t,x,y))) { mark_unknown(t,x,y); mark_unknown(t,0,y+1); }
        }
        t->joined[y]=joined;
    }
}

void km_tty_draw(KmTty *t, KmFrame *f) {
    enum { LARGE=40 };
    unsigned changed=0,cells=0;
    if(!t->started || !t->cols || !t->rows) return;
    limit_links(t);
    km_tty_update_modes(t,f);
    if(t->lost && !km_tty_has(t,KM_TTYC_EL)) {
        /* Without a way to erase, the only sure start is an empty screen. */
        km_tty_reset_pen(t); km_tty_put(t,KM_TTYC_CLEAR);
        for(size_t i=0;i<(size_t)t->cols*t->rows;++i) t->shown_cells[i]=plain;
        t->cx=t->cy=KM_TTY_UNKNOWN;
    }
    t->lost=false; bool images=km_tty_images_begin(t,f),moved=resolve_frame(t,f);
    for(unsigned y=0;y<t->rows;++y) {
        if(!t->stale[y]) continue;
        unsigned n=0,end=larger(*shown_end(t,y),*wanted_end(t,y));
        for(unsigned x=0;cells+n<=LARGE || !n;++x,++n) if((x=next_difference(t->shown[y],t->wanted[y],x,end))==end) break;
        cells+=n; changed+=n>0; t->stale[y]=n>0;
    }
    /* Do not let a large change be seen half done. */
    bool large=(changed>1 && cells>LARGE) || images,sync=(large || (f->together && cells)) && km_tty_has(t,KM_TTYC_SYNC);
    if(sync) km_tty_put_1(t,KM_TTYC_SYNC,1); else if(large) km_tty_hide_cursor(t);
    if(changed>1 && !km_tty_images_in_text(t)) { scroll_if_shorter(t,f,changed,moved); erase_below(t,changed); }
    prepare_joins(t,f);
    for(unsigned y=0;y<t->rows;++y) {
        if(!t->stale[y]) continue;
        size_t before=km_buf_length(t->out);
        t->stale[y]=false; draw_row(t,y,y && t->joined[y-1] && t->cx==t->cols && t->cy==y-1);
        if(km_buf_length(t->out)>before) km_tty_images_wrote(t,y);
        if(!t->stale[y]) t->stale[y]=next_difference(t->shown[y],t->wanted[y],0,t->cols)<t->cols;
        if(!t->stale[y]) *shown_end(t,y)=*wanted_end(t,y);
    }
    f->moved=false;
    km_tty_reset_pen(t); km_tty_images_end(t);
    move(t,f->cx<t->cols?f->cx:t->cols-1,f->cy<t->rows?f->cy:t->rows-1);
    km_tty_update_cursor(t,f);
    if(sync) km_tty_put_1(t,KM_TTYC_SYNC,2);
    km_tty_send(t); /* the first piece of a new image */
}
