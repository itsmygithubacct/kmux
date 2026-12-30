/* SPDX-License-Identifier: MIT */
/* One line of a grid: storing, packing and copying its cells. */
#include "grid_lines.h"
#include <string.h>

static const Cell cleared_cell={KM_CELL_CLEARED,0,KM_COLOUR_DEFAULT,KM_COLOUR_DEFAULT,' '};
_Static_assert(sizeof(Cell)==5,"cells are packed");

void line_touch(Line *l) { static uint64_t last; l->revision=++last; }

static uint32_t cell_index(const Cell *c) { uint32_t i; memcpy(&i,&c->attr,sizeof(i)); return i; }
static void cell_set_index(Cell *c, uint32_t i) { c->flags=CELL_EXTENDED; memcpy(&c->attr,&i,sizeof(i)); }
static bool is_plain(const Cell *c) {
    return !c->attr && c->fg==KM_COLOUR_DEFAULT && c->bg==KM_COLOUR_DEFAULT &&
           (c->flags==KM_CELL_CLEARED || (!c->flags && c->ch));
}
static void unpack(Line *l) {
    if(!(l->flags&LINE_PACKED)) return;
    uint8_t *packed=l->u.packed; Cell *cells=km_realloc(NULL,l->stored,sizeof(*cells));
    for(unsigned x=0;x<l->stored;++x) {
        cells[x]=cleared_cell;
        if(packed[x]) { cells[x].flags=0; cells[x].ch=packed[x]; }
    }
    km_free(packed); l->u.cells=cells; l->flags&=(uint16_t)~LINE_PACKED;
}
/* Have the first n cells in memory, ready to change. */
static void reserve(Line *l, unsigned n) {
    unpack(l);
    if(n<=l->stored) return;
    unsigned want=l->stored+l->stored/2u;
    if(want<16) want=16;
    if(want>l->size) want=l->size;
    if(want<n) want=n;
    l->u.cells=km_realloc(l->u.cells,want,sizeof(Cell));
    for(unsigned x=l->stored;x<want;++x) l->u.cells[x]=cleared_cell;
    l->stored=(uint16_t)want;
}

/* Give the extra data new memory with room for more, and leave out what no cell uses.
 * Without this a program could fill memory by writing the same cells again and again. */
static void rebuild(Line *l, uint32_t more_items, uint32_t more_bytes) {
    Extra *old=l->extra; uint32_t items=0,bytes=0;
    for(unsigned x=0;x<l->stored;++x) if(l->u.cells[x].flags&CELL_EXTENDED) {
        const Item *i=&old->items[cell_index(&l->u.cells[x])];
        ++items; if(i->size>4) bytes+=i->size;
    }
    Extra next={.marks=old->marks,.capacity=items+more_items,.bytes_capacity=bytes+more_bytes};
    if(next.capacity) next.items=km_realloc(NULL,next.capacity,sizeof(Item));
    if(next.bytes_capacity) next.bytes=km_realloc(NULL,next.bytes_capacity,1);
    for(unsigned x=0;items && x<l->stored;++x) if(l->u.cells[x].flags&CELL_EXTENDED) {
        Item *i=&next.items[next.count]; *i=old->items[cell_index(&l->u.cells[x])];
        if(i->size>4) {
            memcpy(next.bytes+next.bytes_used,old->bytes+i->text,i->size);
            i->text=next.bytes_used; next.bytes_used+=i->size;
        }
        cell_set_index(&l->u.cells[x],next.count++);
    }
    km_free(old->items); km_free(old->bytes); *old=next;
}
static Extra *extra(Line *l) { if(!l->extra) l->extra=km_alloc(sizeof(Extra)); return l->extra; }

static bool needs_item(const KmCell *c) {
    enum { WIDE_COLOUR=KM_COLOUR_RGB|KM_COLOUR_THEME };
    return c->attr>0xFF || c->size>1 || c->width>1 || (c->fg&WIDE_COLOUR) || (c->bg&WIDE_COLOUR) ||
           c->us!=KM_COLOUR_DEFAULT || c->link || (c->flags&KM_CELL_TAB) || (!c->size && !(c->flags&KM_CELL_PADDING));
}
static void set_item(Line *l, Cell *cell, const KmCell *c) {
    /* tmux has five bits for the size. So a full cell loses its text, and the bit that is
     * over makes it two columns wide. After that nothing combines with it any more. */
    Extra *e=extra(l); bool full=c->size>=KM_CELL_BYTES && !(c->flags&KM_CELL_TAB);
    uint8_t size=full?0:c->size,width=full?2:c->width;
    if(!(cell->flags&CELL_EXTENDED)) {
        if(e->count==e->capacity) rebuild(l,e->count/2+4,e->bytes_capacity-e->bytes_used);
        e->items[e->count]=(Item){0}; cell_set_index(cell,e->count++);
    }
    uint32_t text=0; Item *i=&e->items[cell_index(cell)];
    if(size>4 && !(c->flags&KM_CELL_TAB)) {
        if(i->size>=size) text=i->text; /* fits where the old text was */
        else {
            if(e->bytes_capacity-e->bytes_used<size) {
                i->size=0; rebuild(l,e->capacity-e->count,e->bytes_used/2+64);
                i=&e->items[cell_index(cell)];
            }
            text=e->bytes_used; e->bytes_used+=size;
        }
        memcpy(e->bytes+text,c->text,size);
    } else if(!(c->flags&KM_CELL_TAB)) memcpy(&text,c->text,size);
    else size=0;
    *i=(Item){.text=text,.fg=c->fg,.bg=c->bg,.us=c->us,.link=c->link,.attr=c->attr,
              .flags=c->flags&(uint8_t)~KM_CELL_CLEARED,.size=size,.width=width};
    l->flags|=KM_LINE_EXTENDED; if(c->link) l->flags|=KM_LINE_LINK;
}
static void set_cell(Line *l, unsigned x, const KmCell *c) {
    Cell *cell=&l->u.cells[x];
    if((cell->flags&CELL_EXTENDED) || needs_item(c)) { set_item(l,cell,c); return; }
    unsigned flags=c->flags&~(unsigned)KM_CELL_CLEARED;
    if(c->fg&KM_COLOUR_256) flags|=CELL_FG256;
    if(c->bg&KM_COLOUR_256) flags|=CELL_BG256;
    *cell=(Cell){(uint8_t)flags,(uint8_t)c->attr,(uint8_t)c->fg,(uint8_t)c->bg,(uint8_t)c->text[0]};
}
/* moved means that the cell's item went elsewhere with it. */
static void clear_cell(Line *l, unsigned x, int32_t bg, bool moved) {
    if(x>=l->stored && bg==KM_COLOUR_DEFAULT) return;
    reserve(l,x+1);
    Cell *cell=&l->u.cells[x]; bool wide=(bg&(KM_COLOUR_RGB|KM_COLOUR_THEME))!=0;
    if(moved || !(cell->flags&CELL_EXTENDED)) {
        *cell=cleared_cell;
        if(!wide) {
            cell->bg=(uint8_t)bg; if(bg&KM_COLOUR_256) cell->flags|=CELL_BG256;
            return;
        }
    }
    KmCell c=KM_CELL_DEFAULT; c.bg=bg; set_item(l,cell,&c);
}
/* Make the line at least n cells long. tmux grows lines in steps, and shows that. */
static void expand(Line *l, unsigned cols, unsigned n, int32_t bg) {
    unsigned old=l->size;
    if(n<=old) return;
    if(n<cols/4) n=cols/4; else if(n<cols/2) n=cols/2; else if(n<cols) n=cols;
    l->size=(uint16_t)n;
    if(bg==KM_COLOUR_DEFAULT) return;
    reserve(l,n);
    for(unsigned x=old;x<n;++x) clear_cell(l,x,bg,false);
}

void line_expand(Line *l, unsigned cols, unsigned n) { expand(l,cols,n,KM_COLOUR_DEFAULT); }

void line_free(Line *l) {
    km_free(l->u.cells);
    if(l->extra) { km_free(l->extra->items); km_free(l->extra->bytes); km_free(l->extra); }
    *l=(Line){0}; line_touch(l);
}
void line_empty(Line *l, unsigned cols, int32_t bg) {
    line_free(l);
    if(bg!=KM_COLOUR_DEFAULT && bg!=KM_COLOUR_TERMINAL) expand(l,cols,cols,bg);
}
void line_get(const Line *l, unsigned x, KmCell *out) {
    *out=KM_CELL_DEFAULT;
    if(x>=l->size) return;
    if(x>=l->stored) { out->flags=KM_CELL_CLEARED; return; }
    if(l->flags&LINE_PACKED) {
        if(l->u.packed[x]) out->text[0]=(char)l->u.packed[x]; else out->flags=KM_CELL_CLEARED;
        return;
    }
    const Cell *c=&l->u.cells[x];
    if(!(c->flags&CELL_EXTENDED)) {
        out->flags=c->flags&(CELL_FG256-1); out->attr=c->attr;
        out->fg=c->flags&CELL_FG256?c->fg|KM_COLOUR_256:c->fg;
        out->bg=c->flags&CELL_BG256?c->bg|KM_COLOUR_256:c->bg;
        if(c->flags&KM_CELL_PADDING) { out->text[0]=0; out->size=out->width=0; }
        else out->text[0]=(char)c->ch;
        return;
    }
    const Item *i=&l->extra->items[cell_index(c)];
    out->flags=i->flags; out->attr=i->attr; out->fg=i->fg; out->bg=i->bg; out->us=i->us; out->link=i->link;
    out->size=i->size; out->width=i->width; out->text[0]=0;
    if(i->flags&KM_CELL_TAB) {
        out->size=i->width>KM_CELL_BYTES?KM_CELL_BYTES:i->width; memset(out->text,' ',out->size);
    } else if(i->size>4) memcpy(out->text,l->extra->bytes+i->text,i->size);
    else memcpy(out->text,&i->text,4);
}
void line_set(Line *l, unsigned cols, unsigned x, const KmCell *c) {
    expand(l,cols,x+1,KM_COLOUR_DEFAULT); reserve(l,x+1);
    if(l->used<x+1) l->used=(uint16_t)(x+1);
    set_cell(l,x,c);
}
void line_set_ascii(Line *l, unsigned cols, unsigned x, const KmCell *style, const char *text, unsigned n) {
    expand(l,cols,x+n,KM_COLOUR_DEFAULT); reserve(l,x+n);
    if(l->used<x+n) l->used=(uint16_t)(x+n);
    KmCell c=*style; c.size=c.width=1;
    bool item=needs_item(&c);
    c.text[0]=text[0]; set_cell(l,x,&c);
    Cell first=l->u.cells[x];
    for(unsigned i=1;i<n;++i) {
        Cell *cell=&l->u.cells[x+i];
        if(item || (cell->flags&CELL_EXTENDED) || (first.flags&CELL_EXTENDED)) { c.text[0]=text[i]; set_cell(l,x+i,&c); }
        else { *cell=first; cell->ch=(uint8_t)text[i]; }
    }
}
void line_clear(Line *l, unsigned cols, unsigned x, unsigned n, int32_t bg) {
    expand(l,cols,x+n,KM_COLOUR_DEFAULT);
    if(x<l->stored) unpack(l);
    for(unsigned i=x;i<x+n;++i) clear_cell(l,i,bg,false);
}
void line_move(Line *l, unsigned cols, unsigned to, unsigned from, unsigned n, int32_t bg) {
    expand(l,cols,from+n,KM_COLOUR_DEFAULT); expand(l,cols,to+n,KM_COLOUR_DEFAULT);
    reserve(l,(to>from?to:from)+n);
    memmove(l->u.cells+to,l->u.cells+from,n*sizeof(Cell));
    if(l->used<to+n) l->used=(uint16_t)(to+n);
    for(unsigned x=from;x<from+n;++x) if(x<to || x>=to+n) clear_cell(l,x,bg,true);
}
bool line_same_plain(const Line *l, unsigned x, const KmCell *c) {
    if(c->size!=1 || c->width!=1) return false;
    if(x>=l->size) return c->text[0]==' ' && !c->attr && c->fg==KM_COLOUR_DEFAULT &&
                          c->bg==KM_COLOUR_DEFAULT && !c->link && !(c->flags&~KM_CELL_CLEARED);
    if(x<l->stored && !(l->flags&LINE_PACKED) && (l->u.cells[x].flags&(CELL_EXTENDED|CELL_FG256|CELL_BG256))) return false;
    KmCell have; line_get(l,x,&have);
    return c->flags==have.flags && c->attr==have.attr && c->fg==have.fg && c->bg==have.bg &&
           have.size==1 && c->text[0]==have.text[0];
}
unsigned line_cell_width(const Line *l, unsigned x) {
    if(x>=l->stored || (l->flags&LINE_PACKED)) return 1;
    const Cell *c=&l->u.cells[x];
    return c->flags&CELL_EXTENDED?l->extra->items[cell_index(c)].width:!(c->flags&KM_CELL_PADDING);
}
void line_copy_cell(Line *to, unsigned cols, unsigned x, const Line *from, unsigned from_x) {
    expand(to,cols,x+1,KM_COLOUR_DEFAULT); reserve(to,x+1);
    bool memory=from_x<from->stored,packed=(from->flags&LINE_PACKED)!=0;
    if((memory && !packed && (from->u.cells[from_x].flags&CELL_EXTENDED)) || (to->u.cells[x].flags&CELL_EXTENDED)) {
        KmCell c; line_get(from,from_x,&c); line_set(to,cols,x,&c); return;
    }
    Cell c=cleared_cell;
    if(memory) { if(!packed) c=from->u.cells[from_x]; else if(from->u.packed[from_x]) c.ch=from->u.packed[from_x]; }
    c.flags&=(uint8_t)~KM_CELL_CLEARED;
    if(to->used<x+1) to->used=(uint16_t)(x+1);
    to->u.cells[x]=c;
}
void line_cut(Line *l, unsigned first, unsigned count) {
    unpack(l);
    unsigned stored=l->stored>first?l->stored-first:0;
    if(stored>count) stored=count;
    if(first && stored) memmove(l->u.cells,l->u.cells+first,stored*sizeof(Cell));
    l->stored=(uint16_t)stored; l->used=l->size=(uint16_t)count;
    line_touch(l);
}
void line_pack(Line *l) {
    if(l->flags&LINE_PACKED) return;
    unsigned n=l->stored; bool plain=true;
    while(n && l->u.cells[n-1].flags==KM_CELL_CLEARED && is_plain(&l->u.cells[n-1])) --n;
    for(unsigned x=0;x<n && plain;++x) plain=is_plain(&l->u.cells[x]);
    if(plain && n) {
        uint8_t *packed=km_realloc(NULL,n,1);
        for(unsigned x=0;x<n;++x) packed[x]=l->u.cells[x].flags?0:l->u.cells[x].ch;
        km_free(l->u.cells); l->u.packed=packed; l->flags|=LINE_PACKED;
    } else if(!n) { km_free(l->u.cells); l->u.cells=NULL; }
    else if(n<l->stored) l->u.cells=km_realloc(l->u.cells,n,sizeof(Cell));
    l->stored=(uint16_t)n;
    if(!l->extra) return;
    if(!plain) rebuild(l,0,0);
    else {
        km_free(l->extra->items); km_free(l->extra->bytes); *l->extra=(Extra){.marks=l->extra->marks};
        if(!(l->flags&KM_LINE_MARKS)) { km_free(l->extra); l->extra=NULL; }
    }
}
void line_copy(Line *to, const Line *from) {
    *to=*from;
    size_t n=from->stored*(from->flags&LINE_PACKED?1:sizeof(Cell));
    if(n) { to->u.packed=km_realloc(NULL,n,1); memcpy(to->u.packed,from->u.packed,n); } else to->u.cells=NULL;
    if(!from->extra) return;
    to->extra=km_alloc(sizeof(Extra)); *to->extra=*from->extra;
    const Extra *e=from->extra;
    if(e->capacity) { to->extra->items=km_realloc(NULL,e->capacity,sizeof(Item)); memcpy(to->extra->items,e->items,e->count*sizeof(Item)); }
    if(e->bytes_capacity) { to->extra->bytes=km_realloc(NULL,e->bytes_capacity,1); memcpy(to->extra->bytes,e->bytes,e->bytes_used); }
}
size_t line_bytes(const Line *l) {
    size_t n=sizeof(*l)+l->stored*(l->flags&LINE_PACKED?1:sizeof(Cell));
    if(l->extra) n+=sizeof(Extra)+l->extra->capacity*sizeof(Item)+l->extra->bytes_capacity;
    return n;
}
KmLineMarks *line_marks(Line *l) { return &extra(l)->marks; }
