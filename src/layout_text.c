/* SPDX-License-Identifier: ISC
 *
 * Follows layout-custom.c of tmux 3.8a.
 * Copyright (c) 2010 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "json.h"
#include "layout_internal.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The current format is JSON. {"V":2,"L":cell}, and a cell has "t" for its type (h, v or p), "w", "h",
 * "x" and "y", then "c" with an array of cells or, for a pane:
 *   "a":true  it is the active pane
 *   "l"       else its place in the list of panes that were active before
 *   "i"       its index, which decides what pane goes here
 *   "z"       its depth if it floats
 *   "I"       its number, not read again
 * The old one is a checksum and COLSxROWS,X,Y with a pane number or children in {} or []. It has no
 * floating panes. */

enum { OLD_DEPTH_MAXIMUM=1000 };

static uint16_t checksum(const char *s) {
    uint16_t sum=0;
    for(;*s;++s) sum=(uint16_t)((sum>>1)+((sum&1)<<15)+(signed char)*s);
    return sum;
}

static unsigned depth_of(const KmLayout *l, const Slot *s, bool saved) {
    unsigned depth=0;
    const Slot *active=layout_slot(l,l->active);
    if(saved && active && active->zoomed && active->saved->floating) {
        /* It is below the others while zoomed, but goes back to the top. */
        if(s==active) return 0;
        ++depth;
    }
    for(size_t i=0;i<l->count && l->stack[i]!=s;++i) {
        const Cell *c=saved?l->stack[i]->saved:l->stack[i]->cell;
        if(c && c->floating) ++depth;
    }
    return depth;
}
typedef struct { const KmLayout *layout; bool saved; unsigned first_index; const uint32_t *last; size_t last_count; } Printer;
static void print_cell(KmBuf *out, const Printer *p, const Cell *c) {
    char type=c->kind==CELL_PANE?'p':c->kind==CELL_LEFTRIGHT?'h':'v';
    km_buf_printf(out,"{\"t\":\"%c\",\"w\":%u,\"h\":%u,\"x\":%d,\"y\":%d",type,c->cols,c->rows,c->x,c->y);
    if(c->kind!=CELL_PANE) {
        for(const Cell *child=c->first;child;child=child->next) {
            km_buf_add_string(out,child==c->first?",\"c\":[":",");
            print_cell(out,p,child);
        }
        km_buf_add_string(out,"]}");
        return;
    }
    const Slot *s=c->slot;
    if(s->pane==p->layout->active) km_buf_add_string(out,",\"a\":true");
    else for(size_t i=0;i<p->last_count;++i) {
        if(p->last[i]!=s->pane) continue;
        km_buf_printf(out,",\"l\":%zu",i);
        break;
    }
    km_buf_printf(out,",\"i\":%zu",p->first_index+layout_order_index(p->layout,s));
    if(c->floating) km_buf_printf(out,",\"z\":%u",depth_of(p->layout,s,p->saved));
    km_buf_printf(out,",\"I\":\"%%%u\"}",s->pane);
}
static void print_old(KmBuf *out, const Cell *c, bool top) {
    /* Without its floating panes, a node with one child is that child. */
    while(c->kind!=CELL_PANE) {
        const Cell *child=c->first;
        while(!child->tiled) child=child->next;
        if(child->tiled!=c->tiled) break;
        c=child;
    }
    if(c->kind==CELL_PANE) {
        km_buf_printf(out,"%ux%u,%d,%d,%u",c->cols,c->rows,top?0:c->x,top?0:c->y,c->slot->pane);
        return;
    }
    km_buf_printf(out,"%ux%u,%d,%d",c->cols,c->rows,c->x,c->y);
    char mark=c->kind==CELL_LEFTRIGHT?'{':'[';
    for(const Cell *child=c->first;child;child=child->next) {
        if(!child->tiled) continue;
        km_buf_add_byte(out,(uint8_t)mark); mark=',';
        print_old(out,child,false);
    }
    km_buf_add_byte(out,c->kind==CELL_LEFTRIGHT?'}':']');
}
char *km_layout_print(const KmLayout *l, unsigned flags, unsigned first_index, const uint32_t *last,
                      size_t last_count) {
    bool saved=l->saved_root && !(flags&KM_LAYOUT_VISIBLE);
    const Cell *root=saved?l->saved_root:l->root;
    KmBuf out={0};
    if(flags&KM_LAYOUT_OLD) {
        if(root && root->tiled) print_old(&out,root,true);
        char *text=km_buf_take(&out),*result=km_printf("%04x,%s",checksum(text),text);
        km_free(text);
        return result;
    }
    if(!root) return km_strdup("");
    Printer p={l,saved,first_index,last,last_count};
    km_buf_add_string(&out,"{\"V\":2,\"L\":");
    print_cell(&out,&p,root);
    km_buf_add_byte(&out,'}');
    return km_buf_take(&out);
}

/* What the text says about one pane. */
typedef struct {
    Cell *cell; size_t serial; /* counts in the order of the text */
    bool active; int last;     /* -1 for none */
    int index,depth;
} Note;
typedef struct {
    char **error;
    Cell *root;
    bool old;
    Note *notes; size_t count,capacity;
    unsigned active_count;
} Reader;

static bool fail(Reader *r, const char *text) { *r->error=km_strdup(text); return false; }

static bool read_old_number(const char **at, char after, int *out) {
    const char *s=*at; int value=0,digits=0;
    while(isdigit((unsigned char)s[digits])) { if(digits<5) value=value*10+s[digits]-'0'; ++digits; }
    /* tmux reads five digits. More than that are only skipped in the last number. */
    if(!digits || (after && (digits>5 || s[digits]!=after))) return false;
    *at=s+digits+(after?1:0); *out=value;
    return true;
}
static Cell *read_old_cell(const char **at, unsigned depth) {
    int cols,rows,x,y;
    if(depth>OLD_DEPTH_MAXIMUM) return NULL;
    if(!read_old_number(at,'x',&cols) || !read_old_number(at,',',&rows) || !read_old_number(at,',',&x) ||
       !read_old_number(at,0,&y)) return NULL;
    if(cols<KM_PANE_MINIMUM || cols>KM_LAYOUT_MAXIMUM || rows<KM_PANE_MINIMUM || rows>KM_LAYOUT_MAXIMUM ||
       x>KM_LAYOUT_MAXIMUM || y>KM_LAYOUT_MAXIMUM) return NULL;
    if(**at==',') {
        /* A pane number, or the size of the next cell. */
        const char *s=*at+1;
        while(isdigit((unsigned char)*s)) ++s;
        if(*s!='x') *at=s;
    }
    char open=**at;
    if(open && strchr(",}]",open)) open=0;
    if(open && open!='{' && open!='[') return NULL;
    Cell *c=cell_new(!open?CELL_PANE:open=='{'?CELL_LEFTRIGHT:CELL_TOPBOTTOM);
    cell_place(c,(unsigned)cols,(unsigned)rows,x,y);
    if(!open) return c;
    do {
        ++*at;
        Cell *child=read_old_cell(at,depth+1);
        if(!child) goto bad;
        cell_link(c,c->last,child);
    } while(**at==',');
    if(**at!=(open=='{'?'}':']')) goto bad;
    ++*at;
    return c;
bad:
    cell_free(c);
    return NULL;
}
static bool read_old(Reader *r, const char *text) {
    unsigned short sum; int length=0;
    if(sscanf(text,"%hx,%n",&sum,&length)!=1 || length!=5) return fail(r,"malformed layout header");
    text+=length;
    if(sum!=checksum(text)) return fail(r,"invalid layout checksum");
    r->root=read_old_cell(&text,0);
    if(!r->root) return fail(r,"invalid layout");
    return *text?fail(r,"trailing data"):true;
}

static bool read_number(Reader *r, const KmJson *j, const char *key, const char *name, int low, int high, int *out) {
    int64_t n;
    if(!km_json_number(j,key,&n,r->error)) return false;
    if(n<low || n>high) { *r->error=km_printf("invalid %s %lld",name,(long long)n); return false; }
    *out=(int)n;
    return true;
}
static bool read_pane(Reader *r, const KmJson *j, Cell *c) {
    Note note={.cell=c,.serial=r->count,.last=-1,.depth=INT_MAX};
    if(km_json_find(j,"c")) return fail(r,"panes cannot have children");
    if(!read_number(r,j,"i","index",0,INT_MAX,&note.index)) return false;
    if(km_json_find(j,"a")) {
        if(!km_json_boolean(j,"a",&note.active,r->error)) return false;
        r->active_count+=note.active;
    } else if(km_json_find(j,"l") && !read_number(r,j,"l","last",0,INT_MAX,&note.last)) return false;
    if(km_json_find(j,"z")) {
        if(!read_number(r,j,"z","floating zindex",0,INT_MAX-1,&note.depth)) return false;
        cell_set_floating(c,true);
    }
    if(r->count==r->capacity) {
        r->capacity=r->capacity?r->capacity*2:16;
        r->notes=km_realloc(r->notes,r->capacity,sizeof(*r->notes));
    }
    r->notes[r->count++]=note;
    return true;
}
/* The depth is limited by the JSON parser. */
static Cell *read_cell(Reader *r, const KmJson *j) {
    const char *type; int cols,rows,x,y;
    if(!km_json_string(j,"t",&type,r->error)) return NULL;
    CellKind kind=CELL_PANE;
    if(!strcmp(type,"v")) kind=CELL_TOPBOTTOM;
    else if(!strcmp(type,"h")) kind=CELL_LEFTRIGHT;
    else if(strcmp(type,"p")) { *r->error=km_printf("unknown cell type \"%s\"",type); return NULL; }
    if(!read_number(r,j,"w","width",KM_PANE_MINIMUM,KM_LAYOUT_MAXIMUM,&cols) ||
       !read_number(r,j,"h","height",KM_PANE_MINIMUM,KM_LAYOUT_MAXIMUM,&rows) ||
       !read_number(r,j,"x","x-offset",-KM_LAYOUT_MAXIMUM,KM_LAYOUT_MAXIMUM,&x) ||
       !read_number(r,j,"y","y-offset",-KM_LAYOUT_MAXIMUM,KM_LAYOUT_MAXIMUM,&y)) return NULL;
    Cell *c=cell_new(kind);
    cell_place(c,(unsigned)cols,(unsigned)rows,x,y);
    if(kind==CELL_PANE) { if(read_pane(r,j,c)) return c; }
    else {
        const KmJson *children=km_json_array(j,"c",r->error),*child;
        if(!children) goto bad;
        child=km_json_first(children);
        if(!child || !km_json_next(child)) { fail(r,"nodes must have more than one child"); goto bad; }
        for(;child;child=km_json_next(child)) {
            Cell *inner=read_cell(r,child);
            if(!inner) goto bad;
            cell_link(c,c->last,inner);
        }
        return c;
    }
bad:
    cell_free(c);
    return NULL;
}
static int compare(int a, int b) { return a<b?-1:a>b; }
static int by_index(const void *a, const void *b) { return compare(((const Note *)a)->index,((const Note *)b)->index); }
static int by_depth(const void *a, const void *b) { return compare(((const Note *)a)->depth,((const Note *)b)->depth); }
static int by_last(const void *a, const void *b) { return compare(((const Note *)a)->last,((const Note *)b)->last); }
static void sort_notes(Reader *r, int (*order)(const void *, const void *)) {
    if(r->count) qsort(r->notes,r->count,sizeof(*r->notes),order);
}
static bool check_notes(Reader *r) {
    sort_notes(r,by_index);
    for(size_t i=1;i<r->count;++i)
        if(r->notes[i].index==r->notes[i-1].index) return fail(r,"duplicate pane index");
    sort_notes(r,by_depth);
    for(size_t i=1;i<r->count && r->notes[i].depth!=INT_MAX;++i)
        if(r->notes[i].depth==r->notes[i-1].depth) return fail(r,"duplicate pane z-index");
    sort_notes(r,by_last);
    for(size_t i=1;i<r->count;++i)
        if(r->notes[i].last>=0 && r->notes[i].last==r->notes[i-1].last) return fail(r,"duplicate last pane index");
    return true;
}
static bool read_json(Reader *r, const char *text) {
    KmJson *j=km_json_parse(text,r->error);
    if(!j) return false;
    int64_t version; const KmJson *top;
    if(km_json_number(j,"V",&version,r->error) && (top=km_json_object(j,"L",r->error))) r->root=read_cell(r,top);
    km_json_free(j);
    if(!r->root) return false;
    /* tmux keeps the version in an int64_t and looks at it last. */
    if(version!=2) return fail(r,"version mismatch");
    if(r->active_count>1) return fail(r,"more than one active pane");
    return check_notes(r);
}

static bool sizes_match(const Cell *c) {
    if(c->kind==CELL_PANE || !c->tiled) return true;
    KmSplit along=cell_split(c),across=split_other(along);
    unsigned total=0;
    for(const Cell *child=c->first;child;child=child->next) {
        if(!child->tiled) continue;
        if(cell_length(child,across)!=cell_length(c,across) || !sizes_match(child)) return false;
        total+=cell_length(child,along)+1;
    }
    return total-1==cell_length(c,along);
}
/* Old versions of tmux wrote a wrong size for the root. The size that is wrong by exactly one both
 * ways is not corrected, because tmux compares before it takes off the last border. */
static void correct_root(Cell *root) {
    if(root->kind==CELL_PANE || !root->tiled) return;
    KmSplit along=cell_split(root),across=split_other(along);
    unsigned total=0,width=0;
    for(const Cell *child=root->first;child;child=child->next) {
        if(!child->tiled) continue;
        total+=cell_length(child,along)+1; width=cell_length(child,across);
    }
    if(cell_length(root,along)==total && cell_length(root,across)==width+1) return;
    cell_set_length(root,along,total-1); cell_set_length(root,across,width);
}

/* Gives the leaves panes in the order of the text, passing over floating ones. */
static size_t assign_tiled(KmLayout *l, Cell *c, size_t next) {
    if(c->kind==CELL_PANE) {
        while(next<l->count && l->order[next]->cell) ++next;
        if(next<l->count) cell_set_slot(c,l->order[next++]);
        return next;
    }
    for(Cell *child=c->first;child;child=child->next) next=assign_tiled(l,child,next);
    return next;
}
static void replace_root(KmLayout *l, Reader *r) {
    Cell *old=l->root;
    for(size_t i=0;i<l->count;++i) {
        /* The old format says nothing about floating panes, so they stay. */
        if(r->old && l->order[i]->cell->floating) cell_unlink(l->order[i]->cell);
        else l->order[i]->cell=NULL;
    }
    cell_free(old);
    l->root=r->root; r->root=NULL;
    if(l->root->tiled) { l->cols=l->root->cols; l->rows=l->root->rows; }
    if(!r->old) {
        sort_notes(r,by_index);
        for(size_t i=0;i<r->count;++i) cell_set_slot(r->notes[i].cell,l->order[i]);
        return;
    }
    assign_tiled(l,l->root,0);
    if(l->count>1 && l->root->kind==CELL_PANE) cell_wrap(&l->root,l->root,KM_SPLIT_TOPBOTTOM);
    for(size_t i=0;i<l->count;++i)
        if(l->order[i]->cell->floating) cell_link(l->root,l->root->last,l->order[i]->cell);
}
static void apply_notes(KmLayout *l, Reader *r, KmLayoutFocus *focus) {
    sort_notes(r,by_depth);
    for(size_t i=0,top=0;i<r->count;++i)
        if(r->notes[i].cell->floating) layout_restack(l,r->notes[i].cell->slot,top++);
    sort_notes(r,by_last);
    *focus=(KmLayoutFocus){.focus=true,.active=KM_PANE_NONE,.last=km_alloc(r->count*sizeof(*focus->last))};
    for(size_t i=0;i<r->count;++i) {
        const Note *note=&r->notes[i];
        if(note->active) focus->active=note->cell->slot->pane;
        else if(note->last>=0) focus->last[focus->last_count++]=note->cell->slot->pane;
    }
}
bool km_layout_apply(KmLayout *l, const char *text, uint32_t window, KmLayoutFocus *focus, char **error) {
    char *ignored=NULL; bool good=false;
    Reader r={.error=error?error:&ignored};
    *focus=(KmLayoutFocus){.active=KM_PANE_NONE};
    km_layout_unzoom(l);
    while(isspace((unsigned char)*text)) ++text;
    r.old=*text!='{';
    if(!(r.old?read_old(&r,text):read_json(&r,text))) goto done;

    size_t panes=r.old?(l->root?l->root->tiled:0):l->count,cells=r.old?r.root->tiled:r.count;
    if(!panes) { *r.error=km_printf("window @%u has no panes",window); goto done; }
    if(panes>cells) { *r.error=km_printf("have %zu panes but need %zu",panes,cells); goto done; }
    /* Too many cells: close the last ones, as if their panes had ended. */
    for(size_t i=cells;i>panes;--i) {
        Cell *c=r.root;
        while(c->kind!=CELL_PANE) c=c->last;
        cell_destroy(l,&r.root,c);
    }
    size_t kept=0;
    for(size_t i=0;i<r.count;++i) if(r.notes[i].serial<panes) r.notes[kept++]=r.notes[i];
    r.count=kept;
    correct_root(r.root);
    if(!sizes_match(r.root)) { fail(&r,"size mismatch after applying layout"); goto done; }

    replace_root(l,&r);
    layout_fix_offsets(l);
    if(!r.old) apply_notes(l,&r,focus);
    good=true;
done:
    cell_free(r.root); km_free(r.notes); km_free(ignored);
    return good;
}
KmLayout *km_layout_parse(const char *text, const uint32_t *panes, size_t count, char **error) {
    KmLayout *l=km_layout_new(1,1,count?panes[0]:0);
    if(!count) km_layout_remove(l,0);
    for(size_t i=1;i<count;++i) {
        Slot *s=layout_new_slot(panes[i]);
        layout_insert_slot(l,s,i,i);
        Cell *c=cell_new(CELL_PANE);
        if(!l->root->first) cell_wrap(&l->root,l->root,KM_SPLIT_LEFTRIGHT);
        cell_link(l->root,l->root->last,c);
        cell_set_slot(c,s);
    }
    KmLayoutFocus focus;
    bool good=km_layout_apply(l,text,0,&focus,error);
    if(focus.active!=KM_PANE_NONE) l->active=focus.active;
    km_free(focus.last);
    if(good) return l;
    km_layout_free(l);
    return NULL;
}
