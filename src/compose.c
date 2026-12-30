/* SPDX-License-Identifier: ISC
 *
 * Follows screen-redraw.c, window-border.c and parts of tty.c and tty-draw.c of tmux 3.8a.
 * Copyright (c) 2026 Nicholas Marriott <nicholas.marriott@gmail.com>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF MIND, USE, DATA OR PROFITS, WHETHER
 * IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING
 * OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */
/* The map in compose_map.c says what is where. Here it gets drawn, one run of the same thing after the
 * other, as cutting a wide character depends on where the run starts and ends. */
#include "compose_internal.h"
#include <string.h>

/* What a pane does to the colours of its cells. */
typedef struct { int32_t fg,bg; unsigned dim; const KmPalette *palette; } Look;
static const Look plain_look={KM_COLOUR_DEFAULT,KM_COLOUR_DEFAULT,0,NULL};

typedef struct { const KmLinks *table; uint32_t link; uint32_t index; } LinkSlot;
/* Which links the frame has: a hash table. */
typedef struct { LinkSlot *slots; size_t count,used; } LinkTable;
/* Neighbouring cells of one thing with a content that can change by itself. */
typedef struct { unsigned x,y,count; uint64_t revision; } Run;
enum { NEVER=0 };
struct KmComposed {
    Map map; SceneCopy *scene; const KmFrame *frame;
    Run *runs; size_t run_count,*first;   /* the runs of row y are those from first[y] to first[y+1] */
    LinkTable links;
    bool *overlaid;                       /* images wrote something over the text of row y */
};
typedef struct { const KmScene *scene; KmFrame *frame; Map map; LinkTable *links; } Drawing;

/* Colours. */

static int32_t themed(const KmScene *s, int32_t c) {
    if(!s->theme || c<0 || !(c&KM_COLOUR_THEME)) return c;
    unsigned n=(unsigned)c&0xffu;
    return n<KM_THEME_COLOURS?s->theme[n]:c;
}
static int32_t from_palette(const KmPalette *p, int32_t c, bool bright) {
    int32_t found=km_palette_get(p,bright && c>=0 && c<8?c+90:c);
    return found==KM_COLOUR_NONE?c:found;
}
static int32_t dimmed(int32_t c, int32_t otherwise, unsigned dim) {
    if(km_colour_is_default(c)) c=otherwise;
    int32_t dark=km_colour_dim(c,dim);
    return dark==KM_COLOUR_NONE?c:dark;
}
static void colour(const KmScene *s, const Look *look, KmCell *c) {
    const KmPalette *palette=c->flags&KM_CELL_NOPALETTE?NULL:look->palette; bool bright=c->attr&KM_ATTR_BRIGHT && !s->plain_bold;
    if(!(c->flags&KM_CELL_NOPALETTE)) {
        if(c->fg==KM_COLOUR_DEFAULT) c->fg=look->fg;
        if(c->bg==KM_COLOUR_DEFAULT) c->bg=look->bg;
    }
    /* tmux looks twice, so an entry that names another entry leads there. */
    for(int pass=0;pass<2;++pass) {
        c->fg=themed(s,from_palette(palette,c->fg,bright)); c->bg=themed(s,from_palette(palette,c->bg,false));
        if(!pass && look->dim) { c->fg=dimmed(c->fg,s->default_fg,look->dim); c->bg=dimmed(c->bg,s->default_bg,look->dim); }
    }
    c->us=themed(s,from_palette(palette,c->us,false));
}

/* The same, for cells in a row: most have the colours of the one before. */
typedef struct { bool known; uint16_t attr; uint8_t flags; int32_t from[3],to[3]; } LastColour;
static void colour_again(const KmScene *s, const Look *look, LastColour *last, KmCell *c) {
    uint16_t attr=c->attr&KM_ATTR_BRIGHT; uint8_t flags=c->flags&KM_CELL_NOPALETTE;
    if(!last->known || last->attr!=attr || last->flags!=flags || last->from[0]!=c->fg || last->from[1]!=c->bg || last->from[2]!=c->us) {
        *last=(LastColour){true,attr,flags,{c->fg,c->bg,c->us},{0}};
        colour(s,look,c); last->to[0]=c->fg; last->to[1]=c->bg; last->to[2]=c->us;
    }
    c->fg=last->to[0]; c->bg=last->to[1]; c->us=last->to[2];
}

/* Links. Numbers are of one screen, the frame needs its own. */

static size_t link_hash(const KmLinks *table, uint32_t link) {
    uint64_t n=((uint64_t)(uintptr_t)table>>4)*0x9e3779b97f4a7c15u+link;
    return (size_t)((n*0xff51afd7ed558ccdu)>>32);
}
static LinkSlot *link_slot(const LinkTable *t, const KmLinks *table, uint32_t link) {
    size_t i=link_hash(table,link)&(t->count-1);
    while(t->slots[i].table && (t->slots[i].table!=table || t->slots[i].link!=link)) i=(i+1)&(t->count-1);
    return &t->slots[i];
}
static uint32_t frame_link(Drawing *d, const KmLinks *table, uint32_t link) {
    KmFrame *f=d->frame; LinkTable *t=d->links; const char *uri,*id;
    if(!link || !table || !km_links_get(table,link,&uri,NULL,&id)) return 0;
    if((t->used+1)*2>t->count) {
        LinkTable old=*t;
        t->count=old.count?old.count*2:64; t->slots=km_alloc(t->count*sizeof(*t->slots));
        for(size_t i=0;i<old.count;++i) if(old.slots[i].table) *link_slot(t,old.slots[i].table,old.slots[i].link)=old.slots[i];
        km_free(old.slots);
    }
    LinkSlot *s=link_slot(t,table,link);
    /* The number may be from a frame before, and the table a new one at the same place. */
    if(s->table && s->index<=f->link_count && !strcmp(f->links[s->index-1].uri,uri) && !strcmp(f->links[s->index-1].id,id)) return s->index;
    if(!s->table) ++t->used;
    *s=(LinkSlot){table,link,km_frame_link(f,uri,id)};
    return s->index;
}

/* Text. */

static void put(Drawing *d, unsigned x, unsigned y, const KmCell *c) { *km_frame_cell(d->frame,x,y)=*c; }
static void blank(KmCell *c) { c->text[0]=' '; c->size=c->width=1; c->flags=0; c->link=0; c->attr&=(uint16_t)~KM_ATTR_CHARSET; }

/* tmux writes a few blanks as spaces, all in the text colour of the last one. More of them it erases if the
 * terminal can, so they have none. Only a program that reads the screen can see that. */
static void finish_blanks(Drawing *d, unsigned end, unsigned y, unsigned count, bool coloured) {
    enum { ERASED=10 }; const KmScene *s=d->scene;
    if(!count) return;
    unsigned ways=KM_ERASES_SOME|(end>=d->frame->cols?KM_ERASES_END:0u)|(end==count?KM_ERASES_START:0u);
    bool erased=count>=ERASED && s->erases&ways && (!coloured || s->erases&KM_ERASES_COLOUR) && !s->over_count;
    int32_t fg=!erased?km_frame_cell(d->frame,end-1,y)->fg:KM_COLOUR_DEFAULT;
    while(count) km_frame_cell(d->frame,end-count--,y)->fg=fg;
}
/* Draws count cells of a screen's row from column from, at x,y of the client. What was never written shows
 * under, if there is one. */
static void draw_text(Drawing *d, const KmScreen *s, unsigned from, unsigned row, unsigned count, unsigned x,
                      unsigned y, const Look *look, const KmCell *under) {
    unsigned line=km_grid_history(s->grid)+row,i=0; KmCell c,space;
    bool known=row<s->rows; LastColour last={0};
    int32_t bg=look->bg; unsigned blanks=0; /* the background before this cell, not yet looked up, and columns to erase */
    bool coloured=false; /* they are, or the pane is */
    unsigned end=known?km_grid_line_size(s->grid,line):0; /* what comes after it is empty */
    if(end>s->cols) end=s->cols;
    /* The first half of a wide character is not in this run. tmux leaves out its background as well. */
    for(;i<count && known;++i) {
        km_grid_get(s->grid,from+i,line,&c);
        if(from+i>=s->cols || !(c.flags&KM_CELL_PADDING)) break;
        space=KM_CELL_DEFAULT; colour(d->scene,look,&space); put(d,x+i,y,&space);
    }
    while(i<count) {
        if(from+i<end) km_grid_get(s->grid,from+i,line,&c); else { c=KM_CELL_DEFAULT; c.flags=KM_CELL_CLEARED; }
        if(under && c.flags&KM_CELL_CLEARED) c=*under;
        unsigned width=c.width; uint32_t link=c.link;
        bool cut=width>count-i,empty=cut || !width || !c.size || c.flags&KM_CELL_PADDING,tab=c.flags&KM_CELL_TAB;
        /* Blanks with the background of the cell before them. */
        bool erased=empty || (c.bg==bg && !c.attr && !link && (tab || c.flags&KM_CELL_CLEARED || (c.size==1 && c.text[0]==' ')));
        bg=c.bg; c.flags&=KM_CELL_NOPALETTE; c.link=0;
        colour_again(d->scene,look,&last,&c);
        if(empty || tab) { blank(&c); if(cut) width=count-i; else if(!tab) width=1; }
        if(!empty) c.link=frame_link(d,s->links,link);
        put(d,x+i,y,&c);
        if(width>1) {
            KmCell rest=c; if(!empty && !tab) { rest.size=0; rest.width=0; rest.flags|=KM_CELL_PADDING; }
            for(unsigned n=1;n<width;++n) put(d,x+i+n,y,&rest);
        }
        if(!erased) { finish_blanks(d,x+i,y,blanks,coloured); blanks=0; } else { blanks+=width; coloured=!km_colour_is_default(bg) || !km_colour_is_default(look->bg); }
        i+=width;
    }
    finish_blanks(d,x+i,y,blanks,coloured);
}

/* Borders. */

static void set_text(KmCell *c, const char *text) { c->size=(uint8_t)strlen(text); memcpy(c->text,text,c->size); c->width=1; }
/* The character for the directions in which a line goes on. */
static void border_text(KmCell *c, KmLines type, unsigned lines, unsigned index) {
    static const char *const kinds[16]={ /* light, double, heavy, simple. The light ones are ACS letters */
        [0]="~""\0\u00b7\0\u00b7\0.", [1]="q""\0\u2550\0\u2501\0-", [2]="q""\0\u2550\0\u2501\0-", [3]="q""\0\u2550\0\u2501\0-",
        [4]="x""\0\u2551\0\u2503\0|", [8]="x""\0\u2551\0\u2503\0|", [12]="x""\0\u2551\0\u2503\0|",
        [10]="l""\0\u2554\0\u250f\0+", [9]="k""\0\u2557\0\u2513\0+", [6]="m""\0\u255a\0\u2517\0+", [5]="j""\0\u255d\0\u251b\0+",
        [11]="w""\0\u2566\0\u2533\0+", [7]="v""\0\u2569\0\u253b\0+", [14]="t""\0\u2560\0\u2523\0+", [13]="u""\0\u2563\0\u252b\0+",
        [15]="n""\0\u256c\0\u254b\0+"};
    c->attr&=(uint16_t)~KM_ATTR_CHARSET;
    if(type==KM_LINES_SPACES || type==KM_LINES_NONE) { set_text(c," "); return; }
    if(type==KM_LINES_NUMBER) {
        char digit[2]={(char)('0'+index%10),0};
        if(lines) { set_text(c,digit); return; }
        type=KM_LINES_SINGLE;
    }
    const char *text=kinds[lines&15];
    for(int skip=type;skip;--skip) text+=strlen(text)+1;
    set_text(c,text);
    if(type==KM_LINES_SINGLE) c->attr|=KM_ATTR_CHARSET;
}
static KmCell border_cell(const KmScene *s, const MapCell *m) {
    if(m->owner==MAP_NOBODY) { /* a clipped pane without rows leaves one of these */
        KmCell none=s->border; none.link=0; none.flags&=KM_CELL_NOPALETTE;
        border_text(&none,KM_LINES_SINGLE,m->lines,0); return none;
    }
    const KmScenePane *p=&s->panes[m->owner]; KmCell c=p->border;
    c.link=0; c.flags&=KM_CELL_NOPALETTE;
    border_text(&c,p->lines,m->lines,p->index);
    if(m->kind!=MAP_BORDER) return c;
    if(m->lines && !(m->lines&(MAP_LEFT|MAP_RIGHT))) c.flags|=KM_CELL_ISOLATE;
    if(s->marked>=0 && map_beside(m,(unsigned)s->marked)) c.attr^=KM_ATTR_REVERSE;
    if(m->arrow && s->active>=0 && map_beside(m,(unsigned)s->active)) {
        unsigned a=(unsigned)s->active;
        set_text(&c,m->beside.left==a?",":m->beside.right==a?"+":m->beside.top==a?"-":".");
        c.attr|=KM_ATTR_CHARSET;
    }
    return c;
}
static KmCell fill_cell(const KmScene *s, bool inside) {
    KmCell c=s->border,fill=inside?s->inside:s->outside;
    if(!fill.size || fill.width!=1) { fill=KM_CELL_DEFAULT; border_text(&fill,KM_LINES_SINGLE,0,0); }
    memcpy(c.text,fill.text,sizeof(c.text)); c.size=fill.size; c.width=1; c.link=0;
    c.attr|=fill.attr; c.flags=(c.flags|fill.flags)&KM_CELL_NOPALETTE;
    if(fill.fg!=KM_COLOUR_DEFAULT) c.fg=fill.fg;
    if(fill.bg!=KM_COLOUR_DEFAULT) c.bg=fill.bg;
    if(fill.us!=KM_COLOUR_DEFAULT) c.us=fill.us;
    return c;
}

/* Scroll bars. */

void km_compose_slider(const KmScenePane *p, unsigned *y, unsigned *rows) {
    double height=p->rows,total=p->bar.moved?(double)p->bar.lines+height:(double)p->screen->rows+km_grid_history(p->screen->grid);
    *y=*rows=0;
    if(!p->rows || total<=0) return;
    unsigned size=(unsigned)(height*(height/total)),at=p->bar.moved?(unsigned)((height+1)*(p->bar.offset/total)):p->rows-(size<p->rows?size:p->rows);
    *rows=size?size:1; *y=at<p->rows?at:p->rows-1;
}
static KmCell bar_cell(const KmScenePane *p, const MapCell *m, unsigned y, unsigned rows) {
    unsigned x=(unsigned)m->at.x,row=(unsigned)m->at.y; KmCell c=KM_CELL_DEFAULT;
    if(p->bar.left?x>=p->bar.width && x<p->bar.width+p->bar.pad:x<p->bar.pad) { c.fg=p->fg; c.bg=p->bg; return c; }
    c=p->bar.style; blank(&c);
    if(row>=y && row<y+rows) { int32_t fg=c.fg; c.fg=c.bg; c.bg=fg; }
    return c;
}

/* A run is what tmux draws at once. */
static bool same_run(const MapCell *a, const MapCell *b) {
    if(a->kind!=b->kind || a->owner!=b->owner) return false;
    switch((MapKind)a->kind) {
    case MAP_PANE: case MAP_SCREEN: return a->at.y==b->at.y && a->at.x+1==b->at.x;
    case MAP_STATUS: return a->at.x+1==b->at.x && a->lines==b->lines;
    default: return false;
    }
}
static void draw_run(Drawing *d, const KmScreen *const *status, const KmCell fills[2], const unsigned *sliders,
                     const MapCell *m, unsigned count, unsigned x, unsigned y) {
    const KmScene *s=d->scene; const KmScenePane *p=m->kind<=MAP_EMPTY || m->kind==MAP_SCREEN || m->owner==MAP_NOBODY?NULL:&s->panes[m->owner];
    KmCell c;
    switch((MapKind)m->kind) {
    case MAP_OUTSIDE: c=fills[0]; break;
    case MAP_EMPTY: c=fills[1]; break;
    case MAP_PANE: {
        Look look={p->fg,p->bg,p->dim,p->palette};
        draw_text(d,p->screen,(unsigned)m->at.x,(unsigned)m->at.y,count,x,y,&look,NULL);
        return;
    }
    case MAP_SCREEN: draw_text(d,d->map.screens[m->owner].screen,(unsigned)m->at.x,(unsigned)m->at.y,count,x,y,&plain_look,NULL); return;
    case MAP_STATUS: {
        const KmScreen *text=status[m->owner]; KmCell line=border_cell(s,m);
        if(text) { draw_text(d,text,(unsigned)m->at.x,0,count,x,y,&plain_look,&line); return; }
        colour(s,&plain_look,&line);
        for(unsigned i=0;i<count;++i) put(d,x+i,y,&line);
        return;
    }
    case MAP_BORDER: c=border_cell(s,m); break;
    case MAP_BAR: default: c=bar_cell(p,m,sliders[2*m->owner],sliders[2*m->owner+1]); break;
    }
    colour(s,&plain_look,&c); put(d,x,y,&c);
}

/* Cursor and modes. */

static void set_cursor(KmFrame *f, const KmScreen *s, int64_t x, int64_t y, bool visible) {
    if(!(s->mode&KM_MODE_CURSOR) || x<0 || y<0 || y>=f->rows) visible=false;
    if(x>=f->cols) x=(int64_t)f->cols-1; /* a wrap is pending in the last column */
    f->cursor_visible=visible && f->cols;
    if(x>=0 && y>=0 && y<f->rows && f->cols) { f->cx=(unsigned)x; f->cy=(unsigned)y; } /* hidden, it has a place too */
    if(!f->cursor_visible) return;
    f->cursor_style=s->cursor_style; f->cursor_blinking=s->mode&KM_MODE_CURSOR_BLINKING; f->cursor_colour=s->cursor_colour;
}
static void draw_state(Drawing *d) {
    const KmScene *s=d->scene; KmFrame *f=d->frame; uint32_t mode=0;
    const KmScenePane *p=s->active>=0 && (size_t)s->active<s->pane_count?&s->panes[s->active]:NULL;
    f->cx=f->cy=0; f->cursor_visible=f->cursor_blinking=false; f->cursor_style=KM_CURSOR_DEFAULT; f->cursor_colour=KM_COLOUR_NONE;
    f->progress=KM_PROGRESS_HIDDEN; f->progress_value=0;
    if(p) { f->progress=p->screen->progress; f->progress_value=p->screen->progress_value; }
    bool pane=!s->focus && !s->no_cursor && p;
    if(s->focus) {
        const KmScreen *screen=s->focus->screen; int64_t x=(int64_t)s->focus->x+screen->cx;
        mode=screen->mode; set_cursor(f,screen,x,(int64_t)s->focus->y+screen->cy,x<=f->cols);
    } else if(pane) {
        const KmScreen *screen=p->screen; int64_t x=(int64_t)p->x+screen->cx,y=(int64_t)p->y+screen->cy;
        x-=(int)s->view_x; y-=(int)s->view_y;
        bool visible=x>=0 && x<=d->map.cols && y>=0 && y<d->map.view_rows;
        /* tmux looks here with places of the client, not of the window. So if the view is not at the start of
         * the window, the cursor can be hidden by a pane that is elsewhere. And a cursor that waits to wrap
         * at the edge of the window is hidden otherwise. */
        if(x>=s->window_cols || y>=s->window_rows) visible=false;
        for(size_t i=(size_t)s->active+1;i<s->pane_count && visible;++i) if(map_covers(&s->panes[i],s,(int)x,(int)y)) visible=false;
        if(p->bar.width && p->bar.overlay) {
            unsigned width=p->bar.width<p->cols?p->bar.width:p->cols;
            if(p->bar.left?screen->cx<width:screen->cx>=p->cols-width) visible=false;
        }
        mode=screen->mode;
        set_cursor(f,screen,x,y+d->map.top,visible);
    }
    if(s->mouse) {
        if(pane) {
            mode&=~(uint32_t)KM_MODES_MOUSE;
            for(size_t i=0;i<s->pane_count;++i) if(s->panes[i].screen->mode&KM_MODE_MOUSE_ALL) mode|=KM_MODE_MOUSE_ALL;
        }
        if(s->mouse_moves) mode|=KM_MODE_MOUSE_ALL;
        else if(!(mode&KM_MODE_MOUSE_ALL)) mode|=KM_MODE_MOUSE_BUTTON;
    }
    f->mode=mode;
}

/* Which line, and which part of a bar, a run shows. */
static uint64_t run_revision(const Drawing *d, const KmScreen *const *status, const unsigned *sliders, const MapCell *m) {
    const KmScreen *s; unsigned row=0;
    switch((MapKind)m->kind) {
    case MAP_PANE: s=d->scene->panes[m->owner].screen; row=(unsigned)m->at.y; break;
    case MAP_SCREEN: s=d->map.screens[m->owner].screen; row=(unsigned)m->at.y; break;
    case MAP_STATUS: s=status[m->owner]; break;
    case MAP_BAR: return ((uint64_t)sliders[2*m->owner]<<32|sliders[2*m->owner+1])+1;
    default: return 1;
    }
    return s && row<s->rows?km_grid_line_revision(s->grid,km_grid_history(s->grid)+row)+1:1;
}

/* Scrolling. A line of a grid keeps its number when it moves, so a row that has the number another row had
 * in the last frame has moved. Only rows that one pane fills from side to side count. */
static Run *whole_row(const KmComposed *k, unsigned y) {
    Run *r=&k->runs[k->first[y]]; const MapCell *m;
    if(k->first[y]==k->first[y+1] || r->x || r->count!=k->map.cols) return NULL;
    m=&k->map.cells[(size_t)y*k->map.cols]; return m->kind==MAP_PANE && !m->at.x?r:NULL;
}
static bool goes_on(const KmComposed *k, unsigned y) { /* row y+1 is the next one of the same pane */
    const MapCell *a=&k->map.cells[(size_t)y*k->map.cols],*b=a+k->map.cols;
    return whole_row(k,y) && whole_row(k,y+1) && a->owner==b->owner && a->at.y+1==b->at.y;
}
/* Rows that are one line of a program, so that the terminal can know it. */
static void find_wrapped(const KmComposed *k, const KmScene *s, KmFrame *f) {
    for(unsigned y=0;y<f->rows;++y) {
        f->wrapped[y]=false; if(y+1>=f->rows || !goes_on(k,y)) continue;
        const MapCell *m=&k->map.cells[(size_t)y*k->map.cols]; const KmGrid *g=s->panes[m->owner].screen->grid;
        f->wrapped[y]=km_grid_line_flags(g,km_grid_history(g)+(unsigned)m->at.y)&KM_LINE_WRAPPED;
    }
}
/* Moves the rows of the frame and what is known about them. */
static void find_scroll(KmComposed *k, const Drawing *d) {
    KmFrame *f=d->frame; unsigned rows=f->rows,top=0,by=0,same=0;
    uint64_t *now=km_alloc(((size_t)rows+1)*sizeof(*now)),*old=km_alloc(((size_t)rows+1)*sizeof(*old));
    for(unsigned y=0;y<rows;++y) {
        const Run *r=whole_row(k,y); if(!r) continue;
        now[y]=run_revision(d,NULL,NULL,&k->map.cells[(size_t)y*f->cols]); old[y]=r->revision;
    }
    while(top<rows && now[top]==old[top]) ++top;
    unsigned end=top; while(end+1<rows && goes_on(k,end)) ++end;
    for(unsigned y=top+1;y<=end && y<rows && !by;++y) if(old[y]==now[top]) by=y-top;
    if(by) {
        while(top+same+by<=end && now[top+same]==old[top+same+by]) ++same;
        unsigned bottom=top+same+by-1;
        while(bottom<end && now[bottom+1]!=old[bottom+1]) ++bottom;
        km_frame_scroll(f,top,bottom,by);
        for(unsigned y=top;y<=bottom;++y) k->overlaid[y]=y+by<=bottom && k->overlaid[y+by];
        for(unsigned y=top;y<=bottom;++y) whole_row(k,y)->revision=y+by<=bottom?old[y+by]:NEVER;
    }
    km_free(now); km_free(old);
}

static void composed_free(KmComposed *k) {
    if(!k) return;
    map_free(&k->map); scene_copy_free(k->scene); km_free(k->runs); km_free(k->first); km_free(k->overlaid); km_free(k->links.slots); km_free(k);
}
void km_composer_free(KmComposer *k) { composed_free(k->last); k->last=NULL; }

/* Where everything is, and what of it can change. */
static KmComposed *composed_new(const KmScene *s, const KmFrame *f) {
    KmComposed *k=km_alloc(sizeof(*k)); size_t room=0;
    map_build(&k->map,s); k->scene=scene_copy(s); k->frame=f; k->first=km_alloc(((size_t)f->rows+1)*sizeof(*k->first));
    k->overlaid=km_alloc(((size_t)f->rows+1)*sizeof(*k->overlaid));
    for(unsigned y=0;y<f->rows;++y) {
        const MapCell *row=&k->map.cells[(size_t)y*f->cols]; k->first[y]=k->run_count;
        for(unsigned x=0,next;x<f->cols;x=next) {
            for(next=x+1;next<f->cols && same_run(&row[next-1],&row[next]);++next) {}
            if(k->run_count==room) { room=room?room*2:64; k->runs=km_realloc(k->runs,room,sizeof(*k->runs)); }
            k->runs[k->run_count++]=(Run){x,y,next-x,NEVER};
        }
    }
    if(!k->runs) k->runs=km_alloc(sizeof(*k->runs));
    k->first[f->rows]=k->run_count; return k;
}

void km_compose(KmComposer *composer, const KmScene *s, KmFrame *f) {
    enum { LINKS_MAX=4096 }; /* of old frames most of them */
    if(f->cols!=s->cols || f->rows!=s->rows) { km_composer_free(composer); f->image_count=0; return; }
    KmComposed *k=composer->last;
    if(!k || k->frame!=f || !f->composed || f->link_count>LINKS_MAX || !scene_same(k->scene,s)) {
        composed_free(k); k=composer->last=composed_new(s,f); km_frame_clear_links(f); km_frame_change_all(f); f->composed=true;
    }
    Drawing d={.scene=s,.frame=f,.links=&k->links};
    map_renew(&k->map,s); d.map=k->map;
    size_t panes=s->pane_count;
    const KmScreen **status=km_alloc((panes+1)*sizeof(*status)); unsigned *sliders=km_alloc((panes+1)*2*sizeof(*sliders));
    for(size_t i=0;i<panes && i<MAP_NOBODY-1;++i) {
        if(d.map.status_widths[i] && s->pane_status) status[i]=s->pane_status(s->data,i,d.map.status_widths[i]);
        if(s->panes[i].bar.width) km_compose_slider(&s->panes[i],&sliders[2*i],&sliders[2*i+1]);
    }
    KmCell fills[2]={fill_cell(s,false),fill_cell(s,true)};
    if(!f->moved) f->scroll_lines=0;
    find_scroll(k,&d);
    for(size_t i=0;i<k->run_count;++i) {
        Run *r=&k->runs[i]; const MapCell *m=&d.map.cells[(size_t)r->y*f->cols+r->x]; uint64_t revision=run_revision(&d,status,sliders,m);
        if(r->revision==revision && !k->overlaid[r->y]) continue;
        draw_run(&d,status,fills,sliders,m,r->count,r->x,r->y); r->revision=revision; f->changed[r->y]=true;
    }
    memset(k->overlaid,0,f->rows*sizeof(*k->overlaid));
    compose_images(&d.map,f,k->overlaid); draw_state(&d); find_wrapped(k,s,f);
    km_free(status); km_free(sliders);
}

/* As in tmux these numbers have no sign. A cursor left of the window or above it is very far to the right
 * or down. And if the window is smaller than what is seen, but not in the other direction, there is no
 * largest offset: a cursor beyond the window takes the view with it. */
static unsigned follow(unsigned cursor, unsigned seen, unsigned all, unsigned before) {
    unsigned most=all-seen;
    return cursor<seen?0:cursor>most?most:cursor-before;
}
void km_compose_follow(const KmScene *s, unsigned *view_x, unsigned *view_y) {
    unsigned cols=s->cols,rows=s->rows>s->status_lines?s->rows-s->status_lines:0;
    *view_x=*view_y=0;
    if((cols>=s->window_cols && rows>=s->window_rows) || s->active<0) return;
    const KmScenePane *p=&s->panes[s->active];
    if(!(p->screen->mode&KM_MODE_CURSOR)) return;
    *view_x=follow((unsigned)p->x+p->screen->cx,cols,s->window_cols,cols/2);
    *view_y=follow((unsigned)p->y+p->screen->cy,rows,s->window_rows,rows-1);
}
