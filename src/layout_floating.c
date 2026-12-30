/* SPDX-License-Identifier: ISC
 *
 * Follows layout.c, window.c and cmd-join-pane.c of tmux 3.8a.
 * Copyright (c) 2009 Nicholas Marriott <nicholas.marriott@gmail.com>
 * Copyright (c) 2011 George Nachman <tmux@georgester.com>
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

/* Floating panes and zoom. */

static Slot *floating_slot(const KmLayout *l, uint32_t pane) {
    Slot *s=layout_slot(l,pane);
    return s && s->cell && s->cell->floating?s:NULL;
}
static bool floats_anywhere(const Slot *s) {
    const Cell *c=s->cell?s->cell:s->saved;
    return c && c->floating;
}
/* Where the tiled panes begin in the stack. */
static size_t below_floating(const KmLayout *l, const Slot *without) {
    size_t index=0;
    for(size_t i=0;i<l->count;++i) {
        if(l->stack[i]==without) continue;
        if(!floats_anywhere(l->stack[i])) break;
        ++index;
    }
    return index;
}
static void remember(Cell *c, int x, int y, unsigned cols, unsigned rows) {
    c->remembered=true; c->float_x=x; c->float_y=y; c->float_cols=cols; c->float_rows=rows;
}

static Cell *add_floating_cell(Cell **root, Cell *target, int x, int y, unsigned cols, unsigned rows) {
    if(!target) target=*root;
    if(!target->parent) cell_wrap(root,target,KM_SPLIT_TOPBOTTOM);
    Cell *c=cell_new(CELL_PANE);
    cell_set_floating(c,true);
    cell_place(c,cols,rows,x,y);
    cell_link(target->parent,target,c);
    return c;
}
static void add_floating(KmLayout *l, Slot *target, uint32_t pane, int x, int y, unsigned cols, unsigned rows,
                         unsigned flags, uint32_t modal) {
    Cell *c=add_floating_cell(&l->root,target?target->cell:NULL,x,y,cols,rows);
    if(!target) target=layout_slot(l,l->active);
    Slot *s=layout_new_slot(pane),*m=layout_slot(l,modal);
    size_t order=l->count;
    if(flags&KM_SPLIT_BEFORE) order=flags&KM_SPLIT_FULL_SIZE || !target?0:layout_order_index(l,target);
    layout_insert_slot(l,s,order,m?layout_stack_index(l,m)+1:0);
    cell_set_slot(c,s);
}
bool km_layout_add_floating(KmLayout *l, uint32_t target, const KmPlace *place, unsigned flags, uint32_t modal) {
    km_layout_unzoom(l);
    Slot *t=layout_slot(l,target);
    if((!t && target!=KM_PANE_NONE) || !l->root || layout_slot(l,place->pane)) return false;
    add_floating(l,t,place->pane,place->x,place->y,place->cols,place->rows,flags,modal);
    return true;
}
void km_layout_float(KmLayout *l, uint32_t pane, int x, int y, unsigned cols, unsigned rows) {
    Slot *s=layout_slot(l,pane);
    if(!s) {
        KmPlace place={.pane=pane,.x=x,.y=y,.cols=cols,.rows=rows};
        km_layout_add_floating(l,layout_slot(l,l->active)?l->active:KM_PANE_NONE,&place,0,KM_PANE_NONE);
        return;
    }
    km_layout_unzoom(l);
    if(s->cell->floating) return;
    cell_remove_tile(l,s->cell);
    cell_place(s->cell,cols,rows,x,y);
    remember(s->cell,x,y,cols,rows);
    cell_set_floating(s->cell,true);
    layout_restack(l,s,0);
    layout_fix_offsets(l);
}

static Cell *first_tiled(Cell *c) {
    while(c && c->kind!=CELL_PANE) { c=c->first; while(c && !c->tiled) c=c->next; }
    return c;
}
/* Takes half of the space of the neighbour. */
static bool insert_tile(KmLayout *l, Cell *c) {
    Cell *parent=c->parent;
    if(!parent) { cell_place(c,l->cols,l->rows,0,0); return true; }
    KmSplit split=cell_split(parent),across=split_other(split);
    Cell *other=cell_neighbour(c);
    if(!other) {
        /* The only one in its parent, which has no space either. tmux ignores it if there is none. */
        insert_tile(l,parent);
        cell_adjust(l,c,split,(int)(cell_length(parent,split)-cell_length(c,split)));
    } else {
        unsigned first,second;
        if(!cell_split_fits(l,other,split,first_tiled(other)->slot)) return false;
        cell_split_sizes(other,split,-1,false,&first,&second);
        cell_adjust(l,c,split,(int)(first-cell_length(c,split)));
        cell_adjust(l,other,split,(int)(second-cell_length(other,split)));
    }
    cell_adjust(l,c,across,(int)(cell_length(parent,across)-cell_length(c,across)));
    return true;
}
bool km_layout_tile(KmLayout *l, uint32_t pane) {
    km_layout_unzoom(l);
    Slot *s=floating_slot(l,pane);
    if(!s) return false;
    Cell *c=s->cell;
    remember(c,c->x,c->y,c->cols,c->rows);
    if(!insert_tile(l,c)) return false;
    cell_set_floating(c,false);
    layout_restack(l,s,l->count);
    layout_fix_offsets(l);
    return true;
}

/* One axis of a split. If the new pane is not inside, both share what is left there. */
typedef struct { int offset,length; } Span;
static bool share_span(Span *old, Span *added, int low, int high, int border) {
    /* One more, so that an odd space gives the extra line to the first of the two. */
    if(low>added->offset-border) {
        int space=old->offset+old->length-low-3*border+1;
        old->length=added->length=space/2;
        added->offset=low+border;
        old->offset=added->offset+added->length+2*border;
        if(space%2==0) --old->length;
    } else if(high<added->offset+added->length+border) {
        int space=high-old->offset-3*border+1;
        old->length=added->length=space/2;
        added->offset=old->offset+old->length+2*border;
        if(space%2==0) --added->length;
    } else return false;
    return true;
}
static void pull_inside(Span *s, int low, int high, int border) {
    if(low>s->offset-border) s->offset=low+border;
    if(high<s->offset+s->length+border) s->offset=high-s->length-border;
}
bool km_layout_split_floating(KmLayout *l, uint32_t target, uint32_t pane, KmSplit split, unsigned flags,
                              bool borderless, uint32_t modal) {
    km_layout_unzoom(l);
    Slot *t=floating_slot(l,target);
    if(!t || layout_slot(l,pane)) return false;
    Cell *c=t->cell;
    /* Some room is kept free around the panes. */
    enum { X, Y };
    int border=borderless?0:1,low[]={3,1},high[]={(int)l->cols-3,(int)l->rows-1};
    Span old[]={{c->x,(int)c->cols},{c->y,(int)c->rows}},added[2];
    pull_inside(&old[X],low[X],high[X],border);
    pull_inside(&old[Y],low[Y],high[Y],border);
    int along=split==KM_SPLIT_LEFTRIGHT?X:Y,across=!along;
    bool before=flags&KM_SPLIT_BEFORE;
    memcpy(added,old,sizeof(added));
    added[along].offset+=(before?-1:1)*(old[along].length+2*border);
    /* The other axis can be too long as well. tmux corrects only the first it finds. */
    if(!share_span(&old[X],&added[X],low[X],high[X],border))
        share_span(&old[Y],&added[Y],low[Y],high[Y],border);
    if(flags&KM_SPLIT_FULL_SIZE) {
        added[across]=(Span){low[across]+border,high[across]-low[across]-2*border};
        if(before) {
            added[along].offset=low[along]+border;
            added[along].length=old[along].offset-added[along].offset-2*border;
        } else added[along].length=high[along]-added[along].offset-border;
    }
    for(int i=0;i<2;++i) if(added[i].length<KM_PANE_MINIMUM || old[i].length<KM_PANE_MINIMUM) return false;
    cell_place(c,(unsigned)old[X].length,(unsigned)old[Y].length,old[X].offset,old[Y].offset);
    add_floating(l,t,pane,added[X].offset,added[Y].offset,(unsigned)added[X].length,(unsigned)added[Y].length,
                 flags,modal);
    return true;
}

bool km_layout_move_floating(KmLayout *l, uint32_t pane, int x, int y, unsigned cols, unsigned rows) {
    Slot *s=floating_slot(l,pane);
    if(!s) return false;
    cell_place(s->cell,cols,rows,x,y);
    return true;
}
static bool fail(char **error, const char *text) {
    if(error) *error=km_strdup(text);
    return false;
}
bool km_layout_resize_floating(KmLayout *l, uint32_t pane, KmSplit split, int change, bool opposite, char **error) {
    Slot *s=floating_slot(l,pane);
    if(!s) return fail(error,"pane is not floating");
    int64_t size=(int64_t)cell_length(s->cell,split)+change;
    if(change && (size<KM_PANE_MINIMUM || size>KM_LAYOUT_MAXIMUM)) return fail(error,"change is too big or too small");
    cell_set_length(s->cell,split,(unsigned)size);
    if(opposite) { if(split==KM_SPLIT_LEFTRIGHT) s->cell->x-=change; else s->cell->y-=change; }
    if(s->cell->parent) layout_fix_offsets(l);
    return true;
}
bool km_layout_resize_floating_to(KmLayout *l, uint32_t pane, KmSplit split, unsigned size, char **error) {
    Slot *s=floating_slot(l,pane);
    if(!s) return fail(error,"pane is not floating");
    if(!s->traits.borderless && size>=KM_PANE_MINIMUM+2) size-=2;
    if(size<KM_PANE_MINIMUM || size>KM_LAYOUT_MAXIMUM) return fail(error,"size is too big or too small");
    cell_set_length(s->cell,split,size);
    if(s->cell->parent) layout_fix_offsets(l);
    return true;
}

/* New panes go a little lower and further right each time, until they would leave the window. */
static int cascade(int *last, int step, int length, int border, unsigned available) {
    int next=*last?*last+step:step;
    if(*last && next+length+border>(int)available) next=step;
    return *last=next;
}
static bool in_range(int value, int low, int high, char **error) {
    if(value>=low && value<=high) return true;
    if(error) *error=km_printf("position %s",value<low?"too small":"too large");
    return false;
}
bool km_layout_choose_place(KmLayout *l, uint32_t pane, bool borderless, const KmFloatRequest *request,
                            KmPlace *place, char **error) {
    const Cell *c=layout_cell(l,pane);
    int border=borderless?0:1;
    int cols=(int)l->cols/2,rows=(int)l->rows/4,x=KM_UNSET,y=KM_UNSET;
    if(c && c->remembered) { cols=(int)c->float_cols; rows=(int)c->float_rows; x=c->float_x; y=c->float_y; }
    if(request->cols!=KM_UNSET) {
        if(!in_range(request->cols,0,KM_LAYOUT_MAXIMUM,error)) return false;
        cols=request->cols-2*border;
    }
    if(request->rows!=KM_UNSET) {
        if(!in_range(request->rows,0,KM_LAYOUT_MAXIMUM,error)) return false;
        rows=request->rows-2*border;
    }
    if(request->x!=KM_UNSET) {
        if(!in_range(request->x,-cols,(int)l->cols,error)) return false;
        x=request->x+border;
    }
    if(request->y!=KM_UNSET) {
        if(!in_range(request->y,-rows,(int)l->rows,error)) return false;
        y=request->y+border;
    }
    bool any=false;
    for(size_t i=0;i<l->count;++i) if(l->order[i]->cell && l->order[i]->cell->floating) any=true;
    if(!any) l->next_x=l->next_y=0;
    if(x==KM_UNSET) x=cascade(&l->next_x,4,cols,border,l->cols);
    if(y==KM_UNSET) y=cascade(&l->next_y,2,rows,border,l->rows);
    if(cols<KM_PANE_MINIMUM || cols>KM_LAYOUT_MAXIMUM) return fail(error,"invalid width");
    if(rows<KM_PANE_MINIMUM || rows>KM_LAYOUT_MAXIMUM) return fail(error,"invalid height");
    *place=(KmPlace){.pane=pane,.x=x,.y=y,.cols=(unsigned)cols,.rows=(unsigned)rows,.floating=true};
    return true;
}

void km_layout_raise(KmLayout *l, uint32_t pane) {
    Slot *s=floating_slot(l,pane);
    if(s) layout_restack(l,s,0);
}
void km_layout_set_depth(KmLayout *l, uint32_t pane, unsigned depth) {
    Slot *s=floating_slot(l,pane);
    if(!s) return;
    /* Only visible panes are counted, but hidden ones keep their place in between. */
    size_t index=0; unsigned seen=0;
    for(size_t i=0;i<l->count;++i) {
        if(l->stack[i]==s) continue;
        if(!floats_anywhere(l->stack[i]) || (l->stack[i]->cell && seen>=depth)) break;
        if(l->stack[i]->cell) ++seen;
        ++index;
    }
    layout_restack(l,s,index);
}
/* The next visible pane in the stack, or count if there is none. */
static size_t stack_step(const KmLayout *l, size_t index, bool up) {
    do {
        if(up?index==0:index+1>=l->count) return l->count;
        if(up) --index; else ++index;
    } while(!l->stack[index]->cell);
    return index;
}
static bool put_depth(KmLayout *l, Slot *s, const char *position) {
    size_t length=strlen(position); bool loop=length>5 && !strcmp(position+length-5,"-loop");
    if(loop) length-=5;
    if(!strcmp(position,"front")) { layout_restack(l,s,0); return true; }
    if(!strcmp(position,"back")) { layout_restack(l,s,below_floating(l,s)); return true; }
    bool up=length==7 && !strncmp(position,"forward",7);
    if(!up && (length!=8 || strncmp(position,"backward",8))) return false;
    size_t other=stack_step(l,layout_stack_index(l,s),up);
    if(up) {
        if(other<l->count) layout_restack(l,s,other);
        else if(loop) layout_restack(l,s,below_floating(l,s));
    } else {
        /* Taking the pane out moves the other one up, so this is the place after it. */
        if(other<l->count && l->stack[other]->cell->floating) layout_restack(l,s,other);
        else if(loop) layout_restack(l,s,0);
    }
    return true;
}
bool km_layout_put(KmLayout *l, uint32_t pane, const char *position) {
    /* Quarters of the space left, by row and column: 0 at the edge, 1 a quarter, 2 the middle. */
    static const struct { const char *name; signed char x,y; } places[]={
        {"top-left",0,0},{"top-centre",2,0},{"top-center",2,0},{"top-right",4,0},
        {"centre-left",0,2},{"center-left",0,2},{"centre",2,2},{"center",2,2},
        {"centre-right",4,2},{"center-right",4,2},
        {"bottom-left",0,4},{"bottom-centre",2,4},{"bottom-center",2,4},{"bottom-right",4,4},
        {"top-left-centre",1,1},{"top-left-center",1,1},{"top-right-centre",3,1},{"top-right-center",3,1},
        {"bottom-left-centre",1,3},{"bottom-left-center",1,3},{"bottom-right-centre",3,3},{"bottom-right-center",3,3}};
    Slot *s=floating_slot(l,pane);
    if(!s) return false;
    if(put_depth(l,s,position)) return true;
    for(size_t i=0;i<KM_COUNT(places);++i) {
        if(strcmp(position,places[i].name)) continue;
        Cell *c=s->cell;
        int border=s->traits.borderless?0:1,where[]={places[i].x,places[i].y};
        int window[]={(int)l->cols,(int)l->rows},size[]={(int)c->cols,(int)c->rows},offset[2];
        for(int axis=0;axis<2;++axis) switch(where[axis]) {
        case 0: offset[axis]=border; break;
        case 2: offset[axis]=(window[axis]-size[axis])/2; break;
        case 4: offset[axis]=window[axis]-size[axis]-border; break;
        default: offset[axis]=where[axis]*window[axis]/4-size[axis]/2; break;
        }
        c->x=offset[0]; c->y=offset[1];
        return true;
    }
    return false;
}

bool km_layout_zoom(KmLayout *l, uint32_t pane) {
    Slot *zoomed=layout_slot(l,pane);
    if(!zoomed || l->saved_root || l->count<2) return false;
    for(size_t i=0;i<l->count;++i) {
        Slot *s=l->order[i];
        s->saved=s->cell; s->cell=NULL; s->zoomed=s==zoomed;
    }
    l->saved_root=l->root;
    l->root=cell_new(CELL_PANE);
    cell_place(l->root,l->cols,l->rows,0,0);
    cell_set_slot(l->root,zoomed);
    for(size_t i=0;i<l->count;++i) {
        Slot *s=l->order[i]; const Cell *c=s->saved;
        if(s==zoomed || !s->traits.over_zoom || !c->floating) continue;
        cell_set_slot(add_floating_cell(&l->root,zoomed->cell,c->x,c->y,c->cols,c->rows),s);
    }
    /* A floating pane is tiled while it is zoomed, so it goes below the others. */
    if(zoomed->saved->floating) layout_restack(l,zoomed,l->count);
    return true;
}
bool km_layout_unzoom(KmLayout *l) {
    if(!l->saved_root) return false;
    Slot *zoomed=NULL;
    for(size_t i=0;i<l->count;++i) {
        Slot *s=l->order[i];
        if(s->zoomed) zoomed=s;
        else if(s->traits.over_zoom && s->cell) {
            /* It could be moved while the other was zoomed. */
            cell_place(s->saved,s->cell->cols,s->cell->rows,s->cell->x,s->cell->y);
            s->saved->remembered=s->cell->remembered;
            s->saved->float_x=s->cell->float_x; s->saved->float_y=s->cell->float_y;
            s->saved->float_cols=s->cell->float_cols; s->saved->float_rows=s->cell->float_rows;
        }
        s->zoomed=false;
    }
    for(size_t i=0;i<l->count;++i) { l->order[i]->cell=l->order[i]->saved; l->order[i]->saved=NULL; }
    cell_free(l->root);
    l->root=l->saved_root; l->saved_root=NULL;
    if(zoomed && zoomed->cell->floating)
        layout_restack(l,zoomed,zoomed->pane==l->active?0:below_floating(l,zoomed));
    return true;
}
uint32_t km_layout_zoomed(const KmLayout *l) {
    for(size_t i=0;i<l->count;++i) if(l->order[i]->zoomed) return l->order[i]->pane;
    return KM_PANE_NONE;
}
