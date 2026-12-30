/* SPDX-License-Identifier: ISC
 *
 * Follows layout.c of tmux 3.8a.
 * Copyright (c) 2009 Nicholas Marriott <nicholas.marriott@gmail.com>
 * Copyright (c) 2016 Stephen Kent <smkent@smkent.net>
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
#include "layout_internal.h"
#include <string.h>

/* The tree. */

Cell *cell_new(CellKind kind) {
    Cell *c=km_alloc(sizeof(*c));
    c->kind=kind; c->tiled=kind==CELL_PANE;
    return c;
}
void cell_free(Cell *c) {
    if(!c) return;
    for(Cell *child=c->first,*next;child;child=next) { next=child->next; cell_free(child); }
    km_free(c);
}
static void count_tiled(Cell *c, int change) { for(;c;c=c->parent) c->tiled+=(unsigned)change; }
void cell_link(Cell *parent, Cell *after, Cell *c) {
    c->parent=parent; c->prev=after; c->next=after?after->next:parent->first;
    if(c->prev) c->prev->next=c; else parent->first=c;
    if(c->next) c->next->prev=c; else parent->last=c;
    count_tiled(parent,(int)c->tiled);
}
void cell_unlink(Cell *c) {
    Cell *parent=c->parent;
    if(!parent) return;
    if(c->prev) c->prev->next=c->next; else parent->first=c->next;
    if(c->next) c->next->prev=c->prev; else parent->last=c->prev;
    c->parent=c->prev=c->next=NULL;
    count_tiled(parent,-(int)c->tiled);
}
void cell_replace(Cell *old, Cell *c) {
    Cell *parent=old->parent,*after=old->prev;
    if(!parent) return;
    cell_unlink(old); cell_link(parent,after,c);
}
void cell_set_floating(Cell *c, bool floating) {
    if(c->floating==floating) return;
    c->floating=floating; count_tiled(c,floating?-1:1);
}
void cell_set_slot(Cell *c, Slot *s) { c->slot=s; s->cell=c; }
Cell *cell_wrap(Cell **root, Cell *c, KmSplit split) {
    Cell *node=cell_new(cell_kind(split));
    cell_place(node,c->cols,c->rows,c->x,c->y);
    if(c->parent) cell_replace(c,node); else *root=node;
    cell_link(node,NULL,c);
    return node;
}

/* The nearest sibling that takes space, on one side. */
static Cell *tiled_sibling(const Cell *c, bool forward) {
    Cell *other=forward?c->next:c->prev;
    while(other && !other->tiled) other=forward?other->next:other->prev;
    return other;
}
/* Later siblings come first, except for the last child. This decides where space goes when a pane
 * closes, starts to float or goes back. */
Cell *cell_neighbour(Cell *c) {
    if(!c->parent) return NULL;
    bool forward=c!=c->parent->last;
    Cell *other=tiled_sibling(c,forward);
    return other?other:tiled_sibling(c,!forward);
}
static bool is_first_tiled(const Cell *c) {
    if(!c->parent) return c->kind==CELL_PANE && !c->floating;
    const Cell *first=c->parent->first;
    while(first && !first->tiled) first=first->next;
    return first==c;
}
static bool is_last_tiled(const Cell *c) {
    if(!c->parent) return c->kind==CELL_PANE && !c->floating;
    const Cell *last=c->parent->last;
    while(last && !last->tiled) last=last->prev;
    return last==c;
}
/* Panes at the edge give up a line for their status, because there is no border to put it on. */
bool cell_touches_status(const Cell *root, const Cell *c, KmBorderStatus status) {
    if(status==KM_BORDER_STATUS_OFF) return false;
    for(;c!=root;c=c->parent) {
        if(!c->parent) return false;
        if(c->parent->kind!=CELL_TOPBOTTOM) continue;
        if(status==KM_BORDER_STATUS_TOP?!is_first_tiled(c):!is_last_tiled(c)) return false;
    }
    return true;
}

static void fix_offsets(Cell *c) {
    int x=c->x,y=c->y;
    for(Cell *child=c->first;child;child=child->next) {
        if(!child->tiled) continue;
        child->x=x; child->y=y;
        fix_offsets(child);
        if(c->kind==CELL_LEFTRIGHT) x+=(int)child->cols+1; else y+=(int)child->rows+1;
    }
}
void layout_fix_offsets(KmLayout *l) {
    if(!l->root || l->root->floating) return;
    l->root->x=l->root->y=0;
    fix_offsets(l->root);
}

/* Sizes. */

static unsigned active_bar(const KmLayout *l) {
    const Slot *s=layout_slot(l,l->active);
    return s?s->traits.bar:0;
}
/* edge: whether the cell touches the status line. Passed down, since finding out needs all parents. */
static unsigned spare(const KmLayout *l, const Cell *c, KmSplit split, unsigned bar, bool edge) {
    if(!c->tiled) return 0;
    if(c->kind==CELL_PANE) {
        unsigned minimum=KM_PANE_MINIMUM+(split==KM_SPLIT_LEFTRIGHT?bar:edge),size=cell_length(c,split);
        return size>minimum?size-minimum:0;
    }
    bool along=c->kind==cell_kind(split),stacked=c->kind==CELL_TOPBOTTOM;
    bool top=l->rules.border_status==KM_BORDER_STATUS_TOP;
    unsigned total=0,least=UINT_MAX,left=c->tiled;
    for(const Cell *child=c->first;child;child=child->next) {
        if(!child->tiled) continue;
        bool outer=top?left==c->tiled:left==child->tiled;
        left-=child->tiled;
        unsigned n=spare(l,child,split,bar,edge && (!stacked || outer));
        total+=n; if(n<least) least=n;
    }
    return along?total:least;
}
unsigned cell_spare(const KmLayout *l, const Cell *c, KmSplit split) {
    /* tmux goes by the bar of the active pane, whichever pane is measured. */
    return spare(l,c,split,l->rules.bars?active_bar(l):0,
                 split==KM_SPLIT_TOPBOTTOM && cell_touches_status(l->root,c,l->rules.border_status));
}

/* tmux changes sizes one line at a time, and asks again after each line which child can shrink.
 * That takes far too long for a deep tree made to be slow, so the next two do count lines at once.
 * The result is the same: repeated single lines always go to the first child that can take one. */
static void grow_by_ones(Cell *c, KmSplit split, unsigned count) {
    cell_set_length(c,split,cell_length(c,split)+count);
    for(Cell *child=c->first;child;child=child->next) {
        if(!child->tiled) continue;
        grow_by_ones(child,split,count);
        if(c->kind==cell_kind(split)) return;
    }
}
static void shrink_by_ones(const KmLayout *l, Cell *c, KmSplit split, unsigned count) {
    cell_set_length(c,split,cell_length(c,split)-count);
    bool along=c->kind==cell_kind(split);
    for(Cell *child=c->first;child && count;child=child->next) {
        if(!child->tiled) continue;
        unsigned take=count;
        if(along) { unsigned n=cell_spare(l,child,split); if(take>n) take=n; count-=take; }
        if(take) shrink_by_ones(l,child,split,take);
    }
}
/* Changes a cell and shares the change among its children, a line each in turn. */
void cell_adjust(const KmLayout *l, Cell *c, KmSplit split, int change) {
    cell_set_length(c,split,cell_length(c,split)+(unsigned)change);
    if(!c->tiled || !change) return;
    if(c->kind!=cell_kind(split)) {
        for(Cell *child=c->first;child;child=child->next) if(child->tiled) cell_adjust(l,child,split,change);
        return;
    }
    size_t count=0;
    for(Cell *child=c->first;child;child=child->next) if(child->tiled) ++count;
    unsigned left=change<0?0u-(unsigned)change:(unsigned)change;
    unsigned *share=km_alloc(count*sizeof(*share)),*limit=km_alloc(count*sizeof(*limit));
    size_t i=0;
    for(Cell *child=c->first;child;child=child->next)
        if(child->tiled) limit[i++]=change>0?UINT_MAX:cell_spare(l,child,split);
    for(bool changed=true;left && changed;) {
        changed=false;
        for(i=0;i<count && left;++i) if(share[i]<limit[i]) { ++share[i]; --left; changed=true; }
    }
    i=0;
    for(Cell *child=c->first;child;child=child->next) {
        if(!child->tiled) continue;
        unsigned n=share[i++];
        if(n && change>0) grow_by_ones(child,split,n);
        else if(n) shrink_by_ones(l,child,split,n);
    }
    km_free(share); km_free(limit);
}

void cell_remove_tile(KmLayout *l, Cell *c) {
    if(c->floating) return;
    Cell *other=cell_neighbour(c);
    if(other) {
        KmSplit split=cell_split(c->parent);
        cell_adjust(l,other,split,(int)cell_length(c,split)+1);
    } else if(c->parent) cell_remove_tile(l,c->parent);
    if(c->parent) cell_place(c,0,0,0,0);
}
void cell_destroy(KmLayout *l, Cell **root, Cell *c) {
    Cell *parent=c->parent;
    if(!parent) { if(*root==c) *root=NULL; cell_free(c); return; }
    if(c->kind==CELL_PANE && !c->floating) {
        Cell *other=cell_neighbour(c);
        if(other) cell_adjust(l,other,cell_split(parent),(int)cell_length(c,cell_split(parent))+1);
        else cell_remove_tile(l,parent);
    }
    cell_unlink(c); cell_free(c);
    /* Text in the old format can have nodes with one child. tmux keeps the empty node and later
     * crashes on it. */
    while(!parent->first) {
        Cell *empty=parent;
        parent=empty->parent;
        if(!parent) { if(*root==empty) *root=NULL; cell_free(empty); return; }
        cell_unlink(empty); cell_free(empty);
    }
    Cell *only=parent->first;
    if(only->next) return;
    cell_unlink(only);
    if(parent->parent) cell_replace(parent,only);
    else {
        if(only->kind==CELL_PANE && !only->floating) only->x=only->y=0;
        *root=only;
    }
    cell_free(parent);
}

static unsigned resized_child(const KmLayout *l, unsigned previous, const Cell *c, KmSplit split,
                              unsigned size, unsigned count_left, unsigned size_left) {
    if(count_left==1) return size_left;
    unsigned length=cell_length(c,split),least=length-cell_spare(l,c,split);
    unsigned minimum=(KM_PANE_MINIMUM+1)*(count_left-1);
    if(least>minimum) minimum=least;
    unsigned wanted=previous?length*size/previous:0,maximum=size_left-minimum;
    if(wanted>maximum) wanted=maximum;
    return wanted<KM_PANE_MINIMUM?KM_PANE_MINIMUM:wanted;
}
/* Whether all children can follow if a cell gets this size. Counts floating panes too, like tmux,
 * so a window with some can refuse a full size split that would fit. */
static bool can_resize(const KmLayout *l, const Cell *c, KmSplit split, unsigned size) {
    if(c->kind==CELL_PANE) return (int)size>=KM_PANE_MINIMUM;
    if(c->kind!=cell_kind(split)) {
        for(const Cell *child=c->first;child;child=child->next)
            if(child->kind!=CELL_PANE && !can_resize(l,child,split,size)) return false;
        return true;
    }
    unsigned count=0,available=size;
    for(const Cell *child=c->first;child;child=child->next) ++count;
    if(available<count*2-1) return false;
    for(const Cell *child=c->first;child;child=child->next,--count) {
        unsigned n=resized_child(l,cell_length(c,split),child,split,size,count,available);
        unsigned border=count>1;
        if(n+border>available) return false;
        available-=n+border;
        if(!can_resize(l,child,split,n)) return false;
    }
    return true;
}
/* Makes the children fit the size that the cell has now. */
static void resize_children(const KmLayout *l, Cell *c) {
    if(c->kind==CELL_PANE) return;
    KmSplit split=cell_split(c);
    unsigned count=0,previous=0,available=cell_length(c,split);
    for(const Cell *child=c->first;child;child=child->next)
        if(child->tiled) { ++count; previous+=cell_length(child,split); }
    previous+=count-1;
    for(Cell *child=c->first;child;child=child->next) {
        if(!child->tiled) continue;
        if(split==KM_SPLIT_LEFTRIGHT) { child->rows=c->rows; child->y=c->y; }
        else { child->cols=c->cols; child->x=c->x; }
        unsigned n=resized_child(l,previous,child,split,cell_length(c,split),count--,available);
        cell_set_length(child,split,n);
        available-=n+1;
        resize_children(l,child);
    }
}
bool cell_split_fits(const KmLayout *l, const Cell *c, KmSplit split, const Slot *s) {
    unsigned minimum=KM_PANE_MINIMUM*2+1;
    if(split==KM_SPLIT_LEFTRIGHT) { if(l->rules.bars) minimum=KM_PANE_MINIMUM*2+(s?s->traits.bar:1); }
    else if(cell_touches_status(l->root,c,l->rules.border_status)) ++minimum;
    return cell_length(c,split)>=minimum;
}
void cell_split_sizes(const Cell *c, KmSplit split, int size, bool before, unsigned *first, unsigned *second) {
    unsigned length=cell_length(c,split),n;
    if(size<0) n=(length+1)/2-1;
    else n=before?length-(unsigned)size-1:(unsigned)size;
    if(n<KM_PANE_MINIMUM) n=KM_PANE_MINIMUM;
    else if(n>length-2) n=length-2;
    *second=n; *first=length-1-n;
}
/* The new cell has no pane yet. NULL if there is no space. */
static Cell *split_cell(KmLayout *l, Slot *target, KmSplit split, int size, unsigned flags) {
    bool full=flags&KM_SPLIT_FULL_SIZE,before=flags&KM_SPLIT_BEFORE;
    Cell *c=full?l->root:target->cell;
    if(!cell_split_fits(l,c,split,target)) return NULL;
    unsigned first,second,length=cell_length(c,split);
    cell_split_sizes(c,split,size,before,&first,&second);
    unsigned kept=before?second:first;
    if(full && !can_resize(l,c,split,kept)) return NULL;

    Cell *added=cell_new(CELL_PANE);
    if(full && c->kind==cell_kind(split)) {
        cell_set_length(c,split,kept);
        resize_children(l,c);
        cell_set_length(c,split,length);
        cell_place(added,c->cols,c->rows,0,0);
        cell_set_length(added,split,length-1-kept);
        cell_link(c,before?NULL:c->last,added);
    } else {
        if(!c->parent || c->parent->kind!=cell_kind(split)) cell_wrap(&l->root,c,split);
        cell_link(c->parent,before?c->prev:c,added);
        Cell *one=before?added:c,*two=before?c:added;
        int x=c->x,y=c->y; unsigned cols=c->cols,rows=c->rows;
        cell_place(one,cols,rows,x,y); cell_place(two,cols,rows,x,y);
        cell_set_length(one,split,first); cell_set_length(two,split,second);
        if(split==KM_SPLIT_LEFTRIGHT) two->x=x+(int)first+1; else two->y=y+(int)first+1;
        if(full) resize_children(l,c);
    }
    if(full) layout_fix_offsets(l);
    return added;
}
bool cell_spread(const KmLayout *l, Cell *parent) {
    unsigned count=0;
    for(const Cell *c=parent->first;c;c=c->next) if(c->tiled) ++count;
    if(count<=1) return false;
    KmSplit split=cell_split(parent); KmBorderStatus status=l->rules.border_status;
    bool rows=split==KM_SPLIT_TOPBOTTOM;
    unsigned size=cell_length(parent,split);
    if(rows && cell_touches_status(l->root,parent,status)) --size;
    if(size<count-1) return false;
    unsigned each=(size-(count-1))/count;
    if(!each) return false;
    unsigned left=size-count*(each+1)+1;
    bool changed=false;
    for(Cell *c=parent->first;c;c=c->next) {
        if(!c->tiled) continue;
        unsigned wanted=each;
        if(rows && cell_touches_status(l->root,c,status)) ++wanted;
        if(left) { ++wanted; --left; }
        int change=(int)(wanted-cell_length(c,split));
        cell_adjust(l,c,split,change);
        if(change) changed=true;
    }
    return changed;
}

/* The lists. */

Slot *layout_slot(const KmLayout *l, uint32_t pane) {
    for(size_t i=0;i<l->count;++i) if(l->order[i]->pane==pane) return l->order[i];
    return NULL;
}
Cell *layout_cell(const KmLayout *l, uint32_t pane) { Slot *s=layout_slot(l,pane); return s?s->cell:NULL; }
Slot *layout_new_slot(uint32_t pane) {
    Slot *s=km_alloc(sizeof(*s));
    s->pane=pane; s->traits.bar=1;
    return s;
}
static void list_insert(Slot **list, size_t count, size_t index, Slot *s) {
    if(index>count) index=count;
    memmove(list+index+1,list+index,(count-index)*sizeof(*list));
    list[index]=s;
}
static void list_remove(Slot **list, size_t count, size_t index) {
    memmove(list+index,list+index+1,(count-index-1)*sizeof(*list));
}
static size_t list_find(Slot **list, size_t count, const Slot *s) {
    size_t i=0;
    while(i<count && list[i]!=s) ++i;
    return i;
}
size_t layout_order_index(const KmLayout *l, const Slot *s) { return list_find(l->order,l->count,s); }
size_t layout_stack_index(const KmLayout *l, const Slot *s) { return list_find(l->stack,l->count,s); }
void layout_insert_slot(KmLayout *l, Slot *s, size_t order, size_t stack) {
    if(l->count==l->capacity) {
        l->capacity=l->capacity?l->capacity*2:8;
        l->order=km_realloc(l->order,l->capacity,sizeof(*l->order));
        l->stack=km_realloc(l->stack,l->capacity,sizeof(*l->stack));
    }
    list_insert(l->order,l->count,order,s);
    list_insert(l->stack,l->count,stack,s);
    ++l->count;
}
void layout_take_slot(KmLayout *l, Slot *s) {
    size_t i=layout_order_index(l,s);
    if(i==l->count) return;
    list_remove(l->order,l->count,i);
    list_remove(l->stack,l->count,layout_stack_index(l,s));
    --l->count;
}
void layout_restack(KmLayout *l, Slot *s, size_t index) {
    list_remove(l->stack,l->count,layout_stack_index(l,s));
    list_insert(l->stack,l->count-1,index,s);
}

/* The interface. */

static Cell *root_for(const KmLayout *l, Slot *s) {
    Cell *c=cell_new(CELL_PANE);
    cell_place(c,l->cols,l->rows,0,0);
    cell_set_slot(c,s);
    return c;
}
KmLayout *km_layout_new(unsigned cols, unsigned rows, uint32_t pane) {
    KmLayout *l=km_alloc(sizeof(*l));
    l->cols=cols; l->rows=rows; l->active=pane;
    Slot *s=layout_new_slot(pane);
    layout_insert_slot(l,s,0,0);
    l->root=root_for(l,s);
    return l;
}
void km_layout_free(KmLayout *l) {
    if(!l) return;
    cell_free(l->root); cell_free(l->saved_root);
    for(size_t i=0;i<l->count;++i) km_free(l->order[i]);
    km_free(l->order); km_free(l->stack); km_free(l);
}
static Cell *copy_cell(const KmLayout *from, const KmLayout *to, const Cell *c, bool saved) {
    if(!c) return NULL;
    Cell *copy=cell_new(c->kind);
    *copy=*c;
    copy->parent=copy->first=copy->last=copy->prev=copy->next=NULL;
    if(c->slot) {
        copy->slot=to->order[layout_order_index(from,c->slot)];
        if(saved) copy->slot->saved=copy; else copy->slot->cell=copy;
    }
    if(c->kind!=CELL_PANE) copy->tiled=0;
    for(const Cell *child=c->first;child;child=child->next) cell_link(copy,copy->last,copy_cell(from,to,child,saved));
    return copy;
}
KmLayout *km_layout_copy(const KmLayout *from) {
    KmLayout *l=km_alloc(sizeof(*l));
    *l=*from;
    l->capacity=from->count+1;
    l->order=km_alloc(l->capacity*sizeof(*l->order));
    l->stack=km_alloc(l->capacity*sizeof(*l->stack));
    for(size_t i=0;i<l->count;++i) {
        Slot *s=l->order[i]=km_alloc(sizeof(*s));
        *s=*from->order[i]; s->cell=s->saved=NULL;
    }
    for(size_t i=0;i<l->count;++i) l->stack[i]=l->order[layout_order_index(from,from->stack[i])];
    l->root=copy_cell(from,l,from->root,false);
    l->saved_root=copy_cell(from,l,from->saved_root,true);
    return l;
}
void km_layout_size(const KmLayout *l, unsigned *cols, unsigned *rows) { *cols=l->cols; *rows=l->rows; }
size_t km_layout_count(const KmLayout *l) { return l->count; }
size_t km_layout_count_tiled(const KmLayout *l) {
    const Cell *root=l->saved_root?l->saved_root:l->root;
    return root?root->tiled:0;
}
static size_t list_panes(Slot **list, size_t count, uint32_t *panes, size_t capacity) {
    for(size_t i=0;i<count && i<capacity;++i) panes[i]=list[i]->pane;
    return count;
}
size_t km_layout_order(const KmLayout *l, uint32_t *panes, size_t capacity) {
    return list_panes(l->order,l->count,panes,capacity);
}
size_t km_layout_stack(const KmLayout *l, uint32_t *panes, size_t capacity) {
    return list_panes(l->stack,l->count,panes,capacity);
}
void km_layout_set_rules(KmLayout *l, const KmLayoutRules *rules) { l->rules=*rules; }
void km_layout_set_traits(KmLayout *l, uint32_t pane, const KmLayoutTraits *traits) {
    Slot *s=layout_slot(l,pane);
    if(!s) return;
    s->traits=*traits;
    if(!s->traits.bar) s->traits.bar=1;
}
void km_layout_set_active(KmLayout *l, uint32_t pane) { l->active=pane; }

bool km_layout_split(KmLayout *l, uint32_t target, uint32_t pane, KmSplit split, int size, unsigned flags) {
    km_layout_unzoom(l);
    Slot *t=layout_slot(l,target);
    if(!t || t->cell->floating || layout_slot(l,pane)) return false;
    Cell *c=split_cell(l,t,split,size,flags);
    if(!c) return false;
    Slot *s=layout_new_slot(pane);
    size_t index=layout_order_index(l,t);
    if(flags&KM_SPLIT_BEFORE) { if(flags&KM_SPLIT_FULL_SIZE) index=0; }
    else index=flags&KM_SPLIT_FULL_SIZE?l->count:index+1;
    layout_insert_slot(l,s,index,l->count);
    cell_set_slot(c,s);
    return true;
}
bool km_layout_join(KmLayout *l, uint32_t target, KmLayout *from, uint32_t pane, KmSplit split, int size,
                    unsigned flags) {
    km_layout_unzoom(l); km_layout_unzoom(from);
    Slot *t=layout_slot(l,target),*s=layout_slot(from,pane);
    if(!t || !s || t==s || t->cell->floating || (l!=from && layout_slot(l,pane))) return false;
    Cell *c=split_cell(l,t,split,size,flags);
    if(!c) return false;
    /* Only now, because the space must be found with the pane still in its old place. */
    cell_destroy(from,&from->root,s->cell); s->cell=NULL;
    layout_fix_offsets(from);
    layout_take_slot(from,s);
    size_t after=flags&KM_SPLIT_BEFORE?0:1;
    layout_insert_slot(l,s,layout_order_index(l,t)+after,layout_stack_index(l,t)+after);
    cell_set_slot(c,s);
    return true;
}
void km_layout_remove(KmLayout *l, uint32_t pane) {
    km_layout_unzoom(l);
    Slot *s=layout_slot(l,pane);
    if(!s) return;
    cell_destroy(l,&l->root,s->cell);
    layout_fix_offsets(l);
    layout_take_slot(l,s);
    km_free(s);
}
bool km_layout_swap_between(KmLayout *a, uint32_t pane_a, KmLayout *b, uint32_t pane_b) {
    km_layout_unzoom(a); km_layout_unzoom(b);
    Slot *s=layout_slot(a,pane_a),*t=layout_slot(b,pane_b);
    if(!s || !t || s==t) return false;
    /* The slots keep their places in the lists and in the tree, only the panes change. */
    uint32_t pane=s->pane; KmLayoutTraits traits=s->traits;
    s->pane=t->pane; s->traits=t->traits;
    t->pane=pane; t->traits=traits;
    return true;
}
bool km_layout_swap(KmLayout *l, uint32_t a, uint32_t b) { return km_layout_swap_between(l,a,l,b); }
void km_layout_rotate(KmLayout *l, bool down) {
    km_layout_unzoom(l);
    if(l->count<2) return;
    /* Cells stay with the index and panes move on. A pane keeps its depth. */
    Cell **cells=km_alloc(l->count*sizeof(*cells));
    for(size_t i=0;i<l->count;++i) cells[i]=l->order[i]->cell;
    Slot *moved=l->order[down?l->count-1:0];
    list_remove(l->order,l->count,down?l->count-1:0);
    list_insert(l->order,l->count-1,down?0:l->count-1,moved);
    for(size_t i=0;i<l->count;++i) cell_set_slot(cells[i],l->order[i]);
    km_free(cells);
}

/* Floating panes move so that they stay inside the window, and shrink if they do not fit. The sums
 * are unsigned like in tmux, so a pane that began left of the window goes to the right edge. */
static void clamp_length(unsigned *length, int *offset, unsigned available, unsigned pad) {
    unsigned room=available>2*pad?available-2*pad:0;
    if(*length>room) *length=room>KM_PANE_MINIMUM?room:KM_PANE_MINIMUM;
    if((unsigned)*offset+*length+pad<=available) return;
    if(*length+2*pad>=available) *offset=(int)pad;
    else *offset=(int)(available-*length-pad);
}
static void clamp_floating(KmLayout *l, unsigned cols, unsigned rows) {
    for(size_t i=0;i<l->count;++i) {
        Cell *c=l->stack[i]->cell;
        if(!c || !c->floating) continue;
        unsigned pad=l->stack[i]->traits.borderless?0:1;
        clamp_length(&c->cols,&c->x,cols,pad);
        clamp_length(&c->rows,&c->y,rows,pad);
    }
}
/* Never below the minimum. The layout is then larger than asked for, and growing again starts
 * from there. */
static void resize_root(KmLayout *l, KmSplit split, unsigned size) {
    unsigned length=cell_length(l->root,split);
    int change=(int)(size-length),limit=(int)cell_spare(l,l->root,split);
    if(change<0 && change<-limit) change=-limit;
    if(!limit) change=size<=length?0:(int)(size-length);
    if(change) cell_adjust(l,l->root,split,change);
}
static unsigned clamp_window(unsigned n) {
    return n<KM_PANE_MINIMUM?KM_PANE_MINIMUM:n>KM_LAYOUT_MAXIMUM?KM_LAYOUT_MAXIMUM:n;
}
void km_layout_resize(KmLayout *l, unsigned cols, unsigned rows) {
    if(!l->root) return;
    cols=clamp_window(cols); rows=clamp_window(rows);
    uint32_t zoomed=km_layout_zoomed(l);
    km_layout_unzoom(l);
    if(!l->root->floating) {
        resize_root(l,KM_SPLIT_LEFTRIGHT,cols);
        resize_root(l,KM_SPLIT_TOPBOTTOM,rows);
        layout_fix_offsets(l);
    }
    clamp_floating(l,cols,rows);
    l->cols=cols<l->root->cols?l->root->cols:cols;
    l->rows=rows<l->root->rows?l->root->rows:rows;
    if(zoomed!=KM_PANE_NONE) km_layout_zoom(l,zoomed);
}

/* Moves lines over the border after a cell, or before it if there is nothing after it and opposite
 * is set. Returns how many. */
static unsigned grow_cell(KmLayout *l, Cell *c, KmSplit split, unsigned needed, bool opposite) {
    unsigned size=0;
    Cell *from=tiled_sibling(c,true);
    while(from && !(size=cell_spare(l,from,split))) from=tiled_sibling(from,true);
    if(!from && opposite) {
        from=tiled_sibling(c,false);
        while(from && !(size=cell_spare(l,from,split))) from=tiled_sibling(from,false);
    }
    if(!from) return 0;
    if(size>needed) size=needed;
    cell_adjust(l,c,split,(int)size);
    cell_adjust(l,from,split,-(int)size);
    return size;
}
static unsigned shrink_cell(KmLayout *l, Cell *c, KmSplit split, unsigned needed) {
    unsigned size=0;
    Cell *from=c,*to=tiled_sibling(c,true);
    while(from && !(size=cell_spare(l,from,split))) from=tiled_sibling(from,false);
    if(!from || !to) return 0;
    if(size>needed) size=needed;
    cell_adjust(l,to,split,(int)size);
    cell_adjust(l,from,split,-(int)size);
    return size;
}
static void resize_cell(KmLayout *l, Cell *c, KmSplit split, int change, bool opposite) {
    unsigned needed=change<0?0u-(unsigned)change:(unsigned)change;
    while(needed) {
        unsigned size=change>0?grow_cell(l,c,split,needed,opposite):shrink_cell(l,c,split,needed);
        if(!size) break;
        needed-=size;
    }
    layout_fix_offsets(l);
}
/* The cell around a pane that has siblings in this direction. */
static Cell *resizable(KmLayout *l, uint32_t pane, KmSplit split) {
    km_layout_unzoom(l);
    Cell *c=layout_cell(l,pane);
    if(!c || c->floating) return NULL;
    while(c->parent && c->parent->kind!=cell_kind(split)) c=c->parent;
    return c->parent?c:NULL;
}
void km_layout_resize_pane(KmLayout *l, uint32_t pane, KmSplit split, int change, bool opposite) {
    Cell *c=resizable(l,pane,split);
    if(c && is_last_tiled(c)) c=tiled_sibling(c,false);
    if(c) resize_cell(l,c,split,change,opposite);
}
void km_layout_resize_pane_to(KmLayout *l, uint32_t pane, KmSplit split, unsigned size) {
    Cell *c=resizable(l,pane,split);
    if(!c) return;
    int change=(int)(size-cell_length(c,split));
    /* The last one has its border on the other side. */
    km_layout_resize_pane(l,pane,split,is_last_tiled(c)?(int)(0u-(unsigned)change):change,true);
}
bool km_layout_spread(KmLayout *l, uint32_t pane) {
    km_layout_unzoom(l);
    Cell *c=layout_cell(l,pane);
    while(c && (c=c->parent)) if(cell_spread(l,c)) { layout_fix_offsets(l); return true; }
    return false;
}

static Cell *border_cell(Cell *c, int x, int y) {
    Cell *last=NULL;
    for(Cell *child=c->first;child;last=child,child=child->next) {
        if(x>=child->x && x<child->x+(int)child->cols && y>=child->y && y<child->y+(int)child->rows)
            return border_cell(child,x,y);
        if(!last) continue;
        if(c->kind==CELL_LEFTRIGHT) { if(x<child->x && x>=last->x+(int)last->cols) return last; }
        else if(y<child->y && y>=last->y+(int)last->rows) return last;
    }
    return NULL;
}
bool km_layout_border_at(const KmLayout *l, unsigned x, unsigned y, uint32_t *pane, KmSplit *split) {
    if(!l->root || x>INT_MAX || y>INT_MAX) return false;
    const Cell *c=border_cell(l->root,(int)x,(int)y);
    if(!c) return false;
    *split=cell_split(c->parent);
    while(c->kind!=CELL_PANE) c=c->last;
    *pane=c->slot->pane;
    return true;
}
bool km_layout_two_panes(const KmLayout *l, KmSplit *split) {
    size_t count=0;
    for(size_t i=0;i<l->count;++i) {
        const Cell *c=l->order[i]->cell;
        if(!c || c->floating) continue;
        if(++count>2 || !c->parent) return false;
        *split=cell_split(c->parent);
    }
    return count==2;
}
bool km_layout_drag(KmLayout *l, unsigned from_x, unsigned from_y, unsigned x, unsigned y) {
    static const int offsets[][2]={{0,0},{0,1},{1,0},{0,-1},{-1,0}};
    Cell *cells[KM_COUNT(offsets)]; size_t count=0; bool resized=false;
    if(!l->root || from_x>INT_MAX/2 || from_y>INT_MAX/2 || x>INT_MAX/2 || y>INT_MAX/2) return false;
    for(size_t i=0;i<KM_COUNT(offsets);++i) {
        Cell *c=border_cell(l->root,(int)from_x+offsets[i][0],(int)from_y+offsets[i][1]);
        for(size_t j=0;c && j<count;++j) if(cells[j]==c) c=NULL;
        if(c) cells[count++]=c;
    }
    for(size_t i=0;i<count;++i) {
        KmSplit split=cell_split(cells[i]->parent);
        int change=split==KM_SPLIT_LEFTRIGHT?(int)x-(int)from_x:(int)y-(int)from_y;
        if(!change) continue;
        resize_cell(l,cells[i],split,change,false);
        resized=true;
    }
    return resized;
}

static KmPlace place_in(const Slot *s, const Cell *c) {
    return (KmPlace){.pane=s->pane,.x=c->x,.y=c->y,.cols=c->cols,.rows=c->rows,.floating=c->floating};
}
static KmPlace place_of(const Slot *s) { return place_in(s,s->cell); }
static const Cell *whole_root(const KmLayout *l) { return l->saved_root?l->saved_root:l->root; }
static const Cell *whole_cell(const KmLayout *l, uint32_t pane) { const Slot *s=layout_slot(l,pane); return !s?NULL:s->saved?s->saved:s->cell; }
void km_layout_whole_size(const KmLayout *l, unsigned *cols, unsigned *rows) { *cols=whole_root(l)->cols; *rows=whole_root(l)->rows; }
bool km_layout_whole_place(const KmLayout *l, uint32_t pane, KmPlace *place) {
    const Cell *c=whole_cell(l,pane); if(!c) return false;
    *place=place_in(layout_slot(l,pane),c); return true;
}
bool km_layout_whole_touches(const KmLayout *l, uint32_t pane, KmBorderStatus status) {
    const Cell *c=whole_cell(l,pane); return c && cell_touches_status(whole_root(l),c,status);
}
static size_t lines_in(const Cell *c, KmLayoutLine *lines, size_t capacity, size_t count) {
    for(const Cell *child=c->first;child;child=child->next) {
        count=lines_in(child,lines,capacity,count);
        if(child->floating || !tiled_sibling(child,true)) continue;
        bool down=c->kind==CELL_LEFTRIGHT;
        if(count<capacity) lines[count]=down?(KmLayoutLine){true,child->x+(int)child->cols,c->y,c->y+(int)c->rows}:
                                             (KmLayoutLine){false,child->y+(int)child->rows,c->x,c->x+(int)c->cols};
        ++count;
    }
    return count;
}
size_t km_layout_whole_lines(const KmLayout *l, KmLayoutLine *lines, size_t capacity) { return lines_in(whole_root(l),lines,capacity,0); }
bool km_layout_place(const KmLayout *l, uint32_t pane, KmPlace *place) {
    const Slot *s=layout_slot(l,pane);
    if(!s || !s->cell) return false;
    *place=place_of(s);
    return true;
}
size_t km_layout_places(const KmLayout *l, KmBorderStatus status, KmPlace *places, size_t capacity) {
    size_t count=0;
    for(size_t i=0;i<l->count;++i) {
        const Slot *s=l->stack[i]; const Cell *c=s->cell;
        if(!c) continue;
        if(count++>=capacity) continue;
        KmPlace *p=&places[count-1];
        *p=place_of(s);
        if(!c->floating && cell_touches_status(l->root,c,status)) {
            if(status==KM_BORDER_STATUS_TOP) ++p->y;
            if(p->rows>1) --p->rows;
        }
        if(!l->rules.bars || s->traits.bar_hidden) continue;
        int bar=(int)s->traits.bar,cols=(int)p->cols-bar;
        if(cols<KM_PANE_MINIMUM) { cols=KM_PANE_MINIMUM; bar=(int)p->cols-KM_PANE_MINIMUM; }
        if(l->rules.bars_left) p->x+=bar;
        p->cols=(unsigned)cols;
    }
    return count;
}
