/* SPDX-License-Identifier: ISC
 *
 * Follows layout-set.c of tmux 3.8a.
 * Copyright (c) 2009 Nicholas Marriott <nicholas.marriott@gmail.com>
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

enum { EVEN_HORIZONTAL, EVEN_VERTICAL, MAIN_HORIZONTAL, MAIN_HORIZONTAL_MIRRORED, MAIN_VERTICAL,
       MAIN_VERTICAL_MIRRORED, TILED, LAYOUT_COUNT };
static const char *const names[LAYOUT_COUNT]={
    "even-horizontal","even-vertical","main-horizontal","main-horizontal-mirrored","main-vertical",
    "main-vertical-mirrored","tiled"};

int km_layout_find(const char *name) {
    int found=-1; size_t length=strlen(name);
    for(int i=0;i<LAYOUT_COUNT;++i) if(!strcmp(names[i],name)) return i;
    for(int i=0;i<LAYOUT_COUNT;++i) {
        if(strncmp(names[i],name,length)) continue;
        if(found>=0) return -1;
        found=i;
    }
    return found;
}
const char *km_layout_name(int index) { return index<0 || index>=LAYOUT_COUNT?NULL:names[index]; }
int km_layout_next(int index, int step) {
    if(step<0) return index<=0?LAYOUT_COUNT-1:index-1;
    return index<0 || index>=LAYOUT_COUNT-1?0:index+1;
}

/* Frees the nodes and leaves the cells of the panes without parent. */
static void release_leaves(Cell *c) {
    for(Cell *child=c->first,*next;child;child=next) {
        next=child->next;
        cell_unlink(child); release_leaves(child);
    }
    if(c->kind!=CELL_PANE) km_free(c);
}
static Cell *new_root(KmLayout *l, KmSplit split, unsigned cols, unsigned rows) {
    release_leaves(l->root);
    l->root=cell_new(cell_kind(split));
    cell_place(l->root,cols,rows,0,0);
    return l->root;
}
static void append(Cell *parent, Cell *c) { cell_link(parent,parent->last,c); }
static void append_floating(KmLayout *l) {
    for(size_t i=0;i<l->count;++i) if(l->order[i]->cell->floating) append(l->root,l->order[i]->cell);
}
/* Many panes can need more than the window has. */
static unsigned needed(unsigned count, unsigned available) {
    unsigned n=count*(KM_PANE_MINIMUM+1)-1;
    return n<available?available:n;
}

static void arrange_even(KmLayout *l, KmSplit split) {
    unsigned count=l->root->tiled,cols=l->cols,rows=l->rows;
    Cell *root=new_root(l,split,split==KM_SPLIT_LEFTRIGHT?needed(count,cols):cols,
                        split==KM_SPLIT_LEFTRIGHT?rows:needed(count,rows));
    for(size_t i=0;i<l->count;++i) {
        Cell *c=l->order[i]->cell;
        append(root,c);
        if(!c->floating) { c->cols=cols; c->rows=rows; }
    }
    cell_spread(l,root);
}

/* An option in cells or percent. False if it is wrong or larger than available. */
static bool option_size(const char *text, unsigned available, unsigned *size) {
    size_t length=strlen(text); int64_t n;
    if(length && text[length-1]=='%') {
        char *digits=km_strndup(text,length-1);
        bool good=km_number(digits,0,1000,&n,NULL);
        km_free(digits);
        if(!good || (n=n*available/100)>available) return false;
    } else if(!km_number(text,0,available,&n,NULL)) return false;
    *size=(unsigned)n;
    return true;
}
/* One pane gets a side for itself, the others share the rest. split is how the two parts lie. */
static void arrange_main(KmLayout *l, KmSplit split, bool mirrored, const KmLayoutSizes *sizes) {
    bool rows=split==KM_SPLIT_TOPBOTTOM;
    KmSplit across=split_other(split);
    unsigned count=l->root->tiled-1,available=(rows?l->rows:l->cols)-1,main_size,other_size;
    const char *main_text=rows?sizes->main_height:sizes->main_width;
    const char *other_text=rows?sizes->other_height:sizes->other_width;
    if(!option_size(main_text?main_text:rows?"24":"80",available,&main_size)) main_size=rows?24:80;
    if(main_size+KM_PANE_MINIMUM>=available) {
        main_size=available<=KM_PANE_MINIMUM*2?KM_PANE_MINIMUM:available-KM_PANE_MINIMUM;
        other_size=KM_PANE_MINIMUM;
    } else if(!option_size(other_text?other_text:"0",available,&other_size) || !other_size ||
              available-other_size<main_size)
        other_size=available-main_size;
    else main_size=available-other_size;

    unsigned length=needed(count,rows?l->cols:l->rows),total=main_size+other_size+1;
    Cell *root=new_root(l,split,rows?length:total,rows?total:length),*others=root,*main_cell=NULL;
    if(count>1) {
        others=cell_new(cell_kind(across));
        cell_place(others,root->cols,root->rows,0,0);
        cell_set_length(others,split,other_size);
    }
    for(size_t i=0;i<l->count;++i) {
        Cell *c=l->order[i]->cell;
        if(c->floating) { if(count>1) append(others,c); continue; }
        cell_place(c,root->cols,root->rows,0,0);
        cell_set_length(c,split,main_cell?other_size:main_size);
        if(!main_cell) { main_cell=c; append(root,c); continue; }
        if(count>1) cell_set_length(c,across,KM_PANE_MINIMUM);
        cell_link(others,mirrored && count==1?NULL:others->last,c);
    }
    if(count>1) {
        cell_link(root,mirrored?NULL:main_cell,others);
        cell_spread(l,others);
    } else append_floating(l);
}

/* tmux lets the subtraction wrap if there are more panes than cells, and makes a window as wide as
 * the largest number. */
static unsigned share_of(unsigned available, unsigned count) {
    unsigned n=available>=count?(available-(count-1))/count:0;
    return n<KM_PANE_MINIMUM?KM_PANE_MINIMUM:n;
}
static void arrange_tiled(KmLayout *l, unsigned most_columns) {
    unsigned count=l->root->tiled,rows=1,columns=1,window_cols=l->cols,window_rows=l->rows;
    while(rows*columns<count) {
        ++rows;
        if(rows*columns<count && (!most_columns || columns<most_columns)) ++columns;
    }
    unsigned width=share_of(window_cols,columns),height=share_of(window_rows,rows);
    unsigned cols=(width+1)*columns-1,all_rows=(height+1)*rows-1;
    Cell *root=new_root(l,KM_SPLIT_TOPBOTTOM,cols<window_cols?window_cols:cols,
                        all_rows<window_rows?window_rows:all_rows);
    unsigned done=0; Cell *row=NULL; unsigned in_row=0;
    for(size_t i=0;i<l->count;++i) {
        Cell *c=l->order[i]->cell;
        if(c->floating) continue;
        if(!in_row) {
            if(columns==1 || count-done==1) {
                cell_place(c,window_cols,height,0,0);
                append(root,c); ++done;
                continue;
            }
            row=cell_new(CELL_LEFTRIGHT);
            cell_place(row,window_cols,height,0,0);
            append(root,row);
        }
        cell_place(c,width,height,0,0);
        append(row,c); ++done; ++in_row;
        if(in_row<columns && done<count) continue;
        /* The last one gets the columns that are left over. */
        unsigned used=in_row*(width+1)-1;
        if(window_cols>used) cell_adjust(l,c,KM_SPLIT_LEFTRIGHT,(int)(window_cols-used));
        in_row=0;
    }
    unsigned used=rows*height+rows-1;
    if(window_rows>used) cell_adjust(l,root->last,KM_SPLIT_TOPBOTTOM,(int)(window_rows-used));
    append_floating(l);
}

void km_layout_arrange(KmLayout *l, int index, const KmLayoutSizes *sizes) {
    static const KmLayoutSizes defaults;
    if(index<0) return;
    if(!sizes) sizes=&defaults;
    km_layout_unzoom(l);
    if(!l->root || l->root->tiled<=1) return;
    switch(index) {
    case EVEN_HORIZONTAL: arrange_even(l,KM_SPLIT_LEFTRIGHT); break;
    case EVEN_VERTICAL: arrange_even(l,KM_SPLIT_TOPBOTTOM); break;
    case MAIN_HORIZONTAL: arrange_main(l,KM_SPLIT_TOPBOTTOM,false,sizes); break;
    case MAIN_HORIZONTAL_MIRRORED: arrange_main(l,KM_SPLIT_TOPBOTTOM,true,sizes); break;
    case MAIN_VERTICAL: arrange_main(l,KM_SPLIT_LEFTRIGHT,false,sizes); break;
    case MAIN_VERTICAL_MIRRORED: arrange_main(l,KM_SPLIT_LEFTRIGHT,true,sizes); break;
    default: arrange_tiled(l,sizes->tiled_columns); break;
    }
    layout_fix_offsets(l);
    l->cols=l->root->cols; l->rows=l->root->rows;
}
