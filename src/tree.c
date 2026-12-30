/* SPDX-License-Identifier: ISC */
/* The keys, the texts, the format of the start of a line and all sizes are those of mode-tree.c in tmux 3.8a:
 *
 * Copyright (c) 2017 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#define _GNU_SOURCE
#include "tree.h"
#include "menu.h"
#include "config.h"
#include "cmd.h"
#include "colour.h"
#include "variables.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

struct KmTreeItem {
    KmTreeItem *parent; KmList children; size_t at; /* place among its siblings */
    void *data; uint64_t tag; char *name,*text; unsigned line;
    bool open,tagged,draw_parent,no_tag; int align;
    KmKey key; char *key_name;
};
typedef struct { KmTreeItem *item; unsigned depth; bool last,flat; } Line; /* flat: no sibling has children */
typedef struct { uint64_t tag; size_t at; const KmTreeItem *item; } Saved;
typedef enum { PREVIEW_OFF, PREVIEW_NORMAL, PREVIEW_BIG } Preview;
struct KmTree {
    uint32_t id; unsigned references; bool closed; /* closed: only memory is left, for whoever still uses it */
    KmPane *pane; KmScreen *screen; const KmTreeKind *kind; void *data;
    KmList items,saved;                            /* saved: those of the time before, while a new list is made */
    Saved *index; size_t indexed,index_capacity;   /* all of saved, sorted by tag: customize-mode has more than 1000 */
    Line *lines; unsigned count,capacity,depth;
    unsigned rows,offset,current;                  /* rows of the list itself */
    KmSort sort; Preview preview; const char *view; bool help,no_matches;
    enum { NO_ZOOM, ZOOMED_HERE, ZOOMED_BEFORE } zoom;
    KmPrompt *prompt; bool prompt_top;
    char *search,*filter; bool search_back,ignore_case,updating;
};
static KmList trees; static uint32_t next_tree;
#define NO_TAG UINT64_MAX

/* ---- Items */
static void free_items(KmTree *t, KmList *list);
static void free_item(KmTree *t, KmTreeItem *item) {
    free_items(t,&item->children);
    if(item->data) t->kind->free_item(item->data);
    km_free(item->name); km_free(item->text); km_free(item->key_name); km_free(item);
}
static void free_items(KmTree *t, KmList *list) {
    for(size_t i=0;i<list->count;++i) free_item(t,list->items[i]);
    km_list_free(list); *list=(KmList){0};
}
static void index_saved(KmTree *t, const KmList *list) {
    for(size_t i=0;i<list->count;++i) {
        const KmTreeItem *item=list->items[i];
        if(t->indexed==t->index_capacity) { t->index_capacity=t->index_capacity?t->index_capacity*2:64; t->index=km_realloc(t->index,t->index_capacity,sizeof(*t->index)); }
        t->index[t->indexed]=(Saved){item->tag,t->indexed,item}; ++t->indexed;
        index_saved(t,&item->children);
    }
}
static int compare_saved(const void *a, const void *b) {
    const Saved *x=a,*y=b; if(x->tag!=y->tag) return x->tag<y->tag?-1:1;
    return x->at<y->at?-1:x->at>y->at;
}
/* The first item with this tag in the list before. */
static const KmTreeItem *find_saved(const KmTree *t, uint64_t tag) {
    size_t low=0,high=t->indexed;
    while(low<high) { size_t middle=low+(high-low)/2; if(t->index[middle].tag<tag) low=middle+1; else high=middle; }
    return low<t->indexed && t->index[low].tag==tag?t->index[low].item:NULL;
}
KmTreeItem *km_tree_add(KmTree *t, KmTreeItem *parent, void *data, uint64_t tag, const char *name, const char *text, bool open) {
    KmTreeItem *item=km_alloc(sizeof(*item)); const KmTreeItem *before=find_saved(t,tag); KmList *list=parent?&parent->children:&t->items;
    *item=(KmTreeItem){.parent=parent,.at=list->count,.data=data,.tag=tag,.name=km_strdup(name),.text=text?km_strdup(text):NULL,
                       .open=before?before->open:open,.tagged=before && before->tagged && (!parent || parent->open),.key=KM_KEY_NONE};
    km_list_add(list,item); return item;
}
void km_tree_remove(KmTree *t, KmTreeItem *item) {
    KmList *list=item->parent?&item->parent->children:&t->items;
    km_list_remove(list,item);
    for(size_t i=item->at;i<list->count;++i) ((KmTreeItem *)list->items[i])->at=i;
    free_item(t,item);
}
void km_tree_item_align(KmTreeItem *item, int align) { item->align=align; }
void km_tree_item_no_tag(KmTreeItem *item) { item->no_tag=true; }
void km_tree_item_draw_parent(KmTreeItem *item) { item->draw_parent=true; }

/* ---- Lines */
static KmKey key_of(KmTree *t, const KmTreeItem *item) {
    if(t->kind->key_of) { KmKey key=t->kind->key_of(t->data,item->data,item->line); return key==KM_KEY_UNKNOWN?KM_KEY_NONE:key; }
    if(item->line<10) return '0'+item->line;
    return item->line<36?KM_KEY_META|('a'+item->line-10):KM_KEY_NONE;
}
static void add_lines(KmTree *t, const KmList *list, unsigned depth) {
    bool flat=true;
    if(depth>t->depth) t->depth=depth;
    for(size_t i=0;i<list->count;++i) {
        KmTreeItem *item=list->items[i];
        if(t->count==t->capacity) { t->capacity=t->capacity?t->capacity*2:32; t->lines=km_realloc(t->lines,t->capacity,sizeof(*t->lines)); }
        item->line=t->count; t->lines[t->count++]=(Line){.item=item,.depth=depth,.last=i+1==list->count};
        if(item->children.count) flat=false;
        if(item->open) add_lines(t,&item->children,depth+1);
        item->key=key_of(t,item);
        if(item->key!=KM_KEY_NONE) item->key_name=km_strdup(km_key_name(item->key,false));
    }
    for(size_t i=0;i<list->count;++i) t->lines[((KmTreeItem *)list->items[i])->line].flat=flat;
}
/* Keeps the current line in view, and no empty lines below a list that has shrunk. */
static void keep_in_view(KmTree *t) {
    if(!t->rows) return;
    if(t->count<=t->rows) t->offset=0; else if(t->offset>t->count-t->rows) t->offset=t->count-t->rows;
    if(t->current<t->offset) t->offset=t->current;
    else if(t->current>t->offset+t->rows-1) t->offset=t->current-t->rows+1;
}
static bool line_of(const KmTree *t, uint64_t tag, unsigned *line) {
    for(unsigned i=0;i<t->count;++i) if(t->lines[i].item->tag==tag) { *line=i; return true; }
    return false;
}
bool km_tree_go(KmTree *t, uint64_t tag) {
    bool found=line_of(t,tag,&t->current);
    if(!found) { if(t->current<t->count || !t->count) return false; t->current=t->count-1; }
    keep_in_view(t); return found;
}
static void size_list(KmTree *t) {
    unsigned all=t->screen->rows;
    if(t->preview==PREVIEW_OFF) { t->rows=all; return; }
    if(t->kind->preview_rows) {
        unsigned rows=t->kind->preview_rows(t->data,all); if(rows<all) t->rows=all-rows;
    } else if(t->preview==PREVIEW_NORMAL) {
        t->rows=all/3*2;
        if(t->rows>t->count) t->rows=all/2;
        if(t->rows<10) t->rows=all;
    } else {
        t->rows=all/4;
        if(t->rows>t->count) t->rows=t->count;
        if(t->rows<2) t->rows=2;
    }
    if(t->rows>all || all-t->rows<2) t->rows=all;
}
void km_tree_build(KmTree *t) {
    if(t->closed) return;
    uint64_t tag=t->count?t->lines[t->current].item->tag:NO_TAG;
    t->saved=t->items; t->items=(KmList){0}; t->count=0; t->depth=0;
    index_saved(t,&t->saved); if(t->indexed) qsort(t->index,t->indexed,sizeof(*t->index),compare_saved);
    t->kind->build(t->data,&t->sort,&tag,t->filter);
    t->no_matches=!t->items.count;
    if(t->no_matches) t->kind->build(t->data,&t->sort,&tag,NULL);
    t->indexed=0; free_items(t,&t->saved);
    add_lines(t,&t->items,0);
    if(t->count && tag==NO_TAG) tag=t->lines[t->current<t->count?t->current:0].item->tag;
    size_list(t); km_tree_go(t,tag); keep_in_view(t);
}

/* ---- Moving about */
static KmTreeItem *current(const KmTree *t) { return t->count?t->lines[t->current].item:NULL; }
void *km_tree_current(const KmTree *t) { KmTreeItem *item=current(t); return item?item->data:NULL; }
const char *km_tree_current_name(const KmTree *t) { KmTreeItem *item=current(t); return item?item->name:""; }
uint64_t km_tree_current_tag(const KmTree *t) { KmTreeItem *item=current(t); return item?item->tag:NO_TAG; }
static void up(KmTree *t, bool wrap) {
    if(!t->count) return;
    if(t->current) { if(--t->current<t->offset) --t->offset; }
    else if(wrap) { t->current=t->count-1; if(t->count>=t->rows) t->offset=t->count-t->rows; }
}
static bool down(KmTree *t, bool wrap) {
    if(!t->count) return false;
    if(t->current<t->count-1) { if(++t->current>t->offset+t->rows-1) ++t->offset; return true; }
    if(wrap) t->current=t->offset=0;
    return wrap;
}
void km_tree_up(KmTree *t) { up(t,false); }
bool km_tree_down(KmTree *t) { return down(t,false); }
static void set_open(KmTree *t, KmTreeItem *item, bool open) { if(item && item->open!=open) { item->open=open; km_tree_build(t); } }
void km_tree_open(KmTree *t, uint64_t tag) { unsigned line; if(line_of(t,tag,&line)) set_open(t,t->lines[line].item,true); }
void km_tree_open_current(KmTree *t) { set_open(t,current(t),true); }
void km_tree_close_current(KmTree *t) { set_open(t,current(t),false); }
unsigned km_tree_tagged(const KmTree *t) {
    unsigned n=0; for(unsigned i=0;i<t->count;++i) n+=t->lines[i].item->tagged;
    return n;
}
static void release(KmTree *t);
void km_tree_each_tagged(KmTree *t, void (*each)(void *, void *, KmClient *, KmKey), KmClient *c, KmKey key, bool or_current) {
    /* each may end panes, which makes a new list, so only the tags are kept. */
    unsigned n=0,line; uint64_t *tags=km_alloc((t->count+1)*sizeof(*tags));
    for(unsigned i=0;i<t->count;++i) if(t->lines[i].item->tagged) tags[n++]=t->lines[i].item->tag;
    if(!n && or_current && t->count) tags[n++]=t->lines[t->current].item->tag;
    ++t->references;
    for(unsigned i=0;i<n && !t->closed;++i) if(line_of(t,tags[i],&line)) each(t->data,t->lines[line].item->data,c,key);
    km_free(tags); release(t);
}
/* Changes places with the next line at the same depth that has the same parent. */
static void swap(KmTree *t, int step) {
    unsigned depth=t->lines[t->current].depth,with=t->current;
    if(!t->kind->swap) return;
    do {
        if(step<0?!with:with+1>=t->count) return;
        with=step<0?with-1:with+1;
    } while(t->lines[with].depth>depth);
    if(t->lines[with].depth!=depth || !t->kind->swap(t->lines[t->current].item->data,t->lines[with].item->data,&t->sort)) return;
    t->current=with; km_tree_build(t);
}

/* ---- Making one */
void *km_tree_data(const KmTree *t) { return t->data; }
uint32_t km_tree_id(const KmTree *t) { return t->id; }
KmTree *km_tree_find(uint32_t id) {
    for(size_t i=0;i<trees.count;++i) { KmTree *t=trees.items[i]; if(t->id==id) return t; }
    return NULL;
}
KmTree *km_tree_in(const KmPane *p, const KmMode *mode) { return p && p->mode==mode?p->mode_data:NULL; }
KmTree *km_tree_new(KmPane *p, const KmTreeKind *kind, void *data, const KmArgs *args) {
    KmTree *t=km_alloc(sizeof(*t)); unsigned no_preview=args?km_args_has(args,'N'):0;
    t->id=++next_tree; t->references=1; t->pane=p; t->kind=kind; t->data=data; km_list_add(&trees,t);
    t->preview=!kind->draw || no_preview==1?PREVIEW_OFF:no_preview?PREVIEW_BIG:PREVIEW_NORMAL;
    if(args) {
        t->sort=(KmSort){km_sort_order(km_args_get(args,'O')),km_args_has(args,'r')!=0};
        if(km_args_get(args,'f')) t->filter=km_strdup(km_args_get(args,'f'));
    }
    if(kind->orders && t->sort.order==KM_SORT_NONE) t->sort.order=kind->orders[0];
    t->screen=km_screen_new(p->screen->cols,p->screen->rows,0); t->screen->mode&=~(uint32_t)KM_MODE_CURSOR;
    p->mode_data=t; p->mode_screen=t->screen;
    return t;
}
void km_tree_start(KmTree *t, const KmArgs *args) {
    if(args && km_args_has(args,'Z')) {
        KmWindow *w=t->pane->window;
        t->zoom=km_window_zoomed_pane(w)?ZOOMED_BEFORE:ZOOMED_HERE;
        if(t->zoom==ZOOMED_HERE) km_window_zoom(w,t->pane);
    }
    km_tree_build(t); km_tree_draw(t);
}
static void clear_prompt(KmTree *t) {
    KmPrompt *prompt=t->prompt; if(!prompt) return;
    t->prompt=NULL; km_prompt_free(prompt);
    if(!t->closed) t->screen->mode&=~(uint32_t)KM_MODE_CURSOR;
}
static void release(KmTree *t) {
    if(--t->references) return;
    clear_prompt(t); free_items(t,&t->items); km_free(t->index); km_free(t->lines); km_free(t->search); km_free(t->filter);
    if(t->kind->free_data) t->kind->free_data(t->data);
    km_free(t);
}
void km_tree_close(KmPane *p) {
    KmTree *t=p->mode_data; if(!t) return;
    if(t->zoom==ZOOMED_HERE) km_window_unzoom(p->window);
    t->closed=true; t->screen=NULL; t->pane=NULL; /* the screen belongs to the pane */
    km_list_remove(&trees,t); if(!trees.count) { km_list_free(&trees); trees=(KmList){0}; }
    release(t);
}
void km_tree_resize(KmPane *p, unsigned cols, unsigned rows) {
    KmTree *t=p->mode_data; if(!t) return;
    km_screen_resize(t->screen,cols,rows,false); km_tree_build(t); km_tree_draw(t);
}
/* This is part of drawing the status line, so it must not ask for that again: two clients would go on for ever. */
void km_tree_update(KmPane *p) {
    KmTree *t=p->mode_data; t->updating=true; km_tree_build(t); km_tree_draw(t); t->updating=false;
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i];
        if(c->session && c->session->current && c->session->current->window==p->window) c->redraw=true;
    }
}

/* ---- Drawing */
#define PLAIN "#[fg=themelightgrey]#[bg=default]#[noacs]"
static const char prefix_format[]=PLAIN "#{p/#{mode_tree_key_width}:#{?#{!=:#{mode_tree_key},},(#{mode_tree_key}),}}"
    "#{R:#{?mode_tree_parent_last,    ,#[acs]x" PLAIN "   },#{mode_tree_repeat}}"
    "#{?mode_tree_branch,#[acs]#{?mode_tree_last,mq,tq}+" PLAIN " ,}"
    "#{?mode_tree_has_children,#{?mode_tree_expanded,#[fg=themered]-" PLAIN " ,#[fg=themegreen]+" PLAIN " },#{?mode_tree_flat,,  }}";
static void add_number(KmFormat *f, const char *name, unsigned value) { km_format_add(f,name,"%u",value); }
static char *prefix_of(const KmTree *t, KmFormat *f, unsigned at, unsigned key_width) {
    const Line *line=&t->lines[at]; const KmTreeItem *item=line->item;
    km_format_add(f,"mode_tree_key","%s",item->key_name?item->key_name:"");
    add_number(f,"mode_tree_key_width",key_width); add_number(f,"mode_tree_selected",at==t->current);
    add_number(f,"mode_tree_repeat",line->depth?line->depth-1:0); add_number(f,"mode_tree_branch",line->depth!=0);
    add_number(f,"mode_tree_parent_last",line->depth && item->parent && t->lines[item->parent->line].last);
    add_number(f,"mode_tree_has_children",item->children.count!=0); add_number(f,"mode_tree_last",line->last);
    add_number(f,"mode_tree_expanded",item->open); add_number(f,"mode_tree_flat",line->flat);
    return km_format_expand(f,prefix_format);
}
static void draw_line(KmTree *t, KmFormat *f, unsigned at, unsigned key_width, int name_width, KmCell style) {
    const KmTreeItem *item=t->lines[at].item; KmScreen *s=t->screen; unsigned y=at-t->offset,cols=s->cols; bool here=at==t->current;
    char *prefix=prefix_of(t,f,at,key_width),*text=km_printf("%*s%s%s",item->align*name_width,item->name,item->tagged?"*":"",
                                                            item->text?"#[fg=themelightgrey]: #[default]":"");
    unsigned start=km_styled_width(prefix),width=km_styled_width(text); const KmCell plain=KM_CELL_DEFAULT;
    if(start>cols) start=cols;
    if(width>cols-start) width=cols-start;
    km_screen_clear(s,0,y,cols,1,here?style.bg:KM_COLOUR_DEFAULT);
    /* A tag gives its colour to all but the start of other lines. */
    KmCell first=here?style:plain,rest=first;
    if(item->tagged) { rest.fg=km_colour_parse("themecyan"); if(here) first.fg=rest.fg; }
    km_tree_styled(s,0,y,start,&first,prefix,here); km_tree_styled(s,start,y,cols-start,&rest,text,here);
    if(item->text) km_tree_styled(s,start+width,y,cols-start-width,&rest,item->text,here);
    km_free(prefix); km_free(text);
}
static void draw_lines(KmTree *t) {
    KmScope scope=km_scope(NULL,NULL,NULL,t->pane); KmFormat *f=km_format_new(&scope);
    KmCell style=km_tree_style(t->pane->window->options,"tree-mode-selection-style",NULL);
    size_t key_width=0; int *widths=km_alloc((t->depth+1)*sizeof(*widths));
    for(unsigned i=0;i<t->count;++i) {
        const Line *line=&t->lines[i]; size_t key=line->item->key_name?strlen(line->item->key_name)+3:0,name=strlen(line->item->name);
        if(key>key_width) key_width=key;
        if(line->item->align && name<KM_GRID_MAX && (int)name>widths[line->depth]) widths[line->depth]=(int)name;
    }
    for(unsigned i=t->offset;i<t->count && i<t->offset+t->rows;++i) draw_line(t,f,i,(unsigned)key_width,widths[t->lines[i].depth],style);
    km_free(widths); km_format_free(f);
}
static void draw_preview(KmTree *t) {
    KmScreen *s=t->screen; unsigned y=t->rows,cols=s->cols; const KmTreeItem *item=current(t);
    if(s->rows<=4 || y<2 || s->rows-y<=4 || cols<=4) return;
    if(item->draw_parent && item->parent) item=item->parent;
    KmCell border=km_tree_style(t->pane->window->options,"tree-mode-border-style",NULL);
    km_tree_box(s,0,y,cols,s->rows-y,&border);
    char *title=!t->kind->orders?km_printf(" %s",item->name):
        km_printf(" %s (sort: %s%s)%s%s%s",item->name,km_sort_name(t->sort.order),t->sort.reversed?", reversed":"",
                  t->view?" (view: ":"",t->view?t->view:"",t->view?")":"");
    size_t length=strlen(title); const char *filter=t->no_matches?"no matches":"active";
    if(cols-2>=length) {
        km_screen_move(s,1,(int)y); km_screen_put_text(s,&border,title,0);
        if(t->filter && cols-2>=length+10+strlen(filter)+2) {
            char *more=km_printf(" (filter: %s) ",filter); km_screen_put_text(s,&border,more,0); km_free(more);
        } else km_screen_put_text(s,&border," ",0);
    }
    km_free(title);
    if(s->rows-y>2) t->kind->draw(t->data,item->data,s,2,y+1,cols-4,s->rows-y-2);
}

#define KEY_HELP(key,text) "#[fg=themelightgrey]" key " #[#{E:tree-mode-border-style},acs]x#[default] " text
static const char *const help_start[]={
    KEY_HELP("      Up, k","Move cursor up"),KEY_HELP("    Down, j","Move cursor down"),KEY_HELP("          g","Go to top"),
    KEY_HELP("          G","Go to bottom"),KEY_HELP(" PPage, C-b","Page up"),KEY_HELP(" NPage, C-f","Page down"),
    KEY_HELP("    Left, h","Collapse %1"),KEY_HELP("   Right, l","Expand %1"),KEY_HELP("        M--","Collapse all %1s"),
    KEY_HELP("        M-+","Expand all %1s"),KEY_HELP("          t","Toggle %1 tag"),KEY_HELP("          T","Untag all %1s"),
    KEY_HELP("        C-t","Tag all %1s"),KEY_HELP("        C-s","Search forward"),KEY_HELP("          n","Repeat search forward"),
    KEY_HELP("          N","Repeat search backward"),KEY_HELP("          f","Filter %1s"),KEY_HELP("          O","Change sort order"),
    KEY_HELP("          r","Reverse sort order"),KEY_HELP("          v","Toggle preview"),NULL};
static const char *const help_end[]={KEY_HELP("  q, Escape","Exit mode"),NULL};
enum { HELP_WIDTH=39 };
static void draw_help(KmTree *t) {
    const char *const *parts[]={help_start,t->kind->help,help_end}; KmScreen *s=t->screen; unsigned rows=2;
    unsigned cols=(t->kind->help_width>HELP_WIDTH?t->kind->help_width:HELP_WIDTH)+2;
    for(size_t i=0;i<KM_COUNT(parts);++i) for(const char *const *line=parts[i];line && *line;++line) ++rows;
    if(s->cols<cols || s->rows<rows) return;
    unsigned x=(s->cols-cols)/2,y=(s->rows-rows)/2; KmCell border=km_tree_style(t->pane->window->options,"tree-mode-border-style",NULL);
    KmScope scope=km_scope(NULL,NULL,NULL,t->pane); KmFormat *f=km_format_new(&scope);
    km_tree_box(s,x,y,cols,rows,&border);
    for(size_t i=0;i<KM_COUNT(parts);++i) for(const char *const *line=parts[i];line && *line;++line) {
        char *text=km_template_replace(*line,t->kind->item_word?t->kind->item_word:"item",1),*shown=km_format_expand(f,text);
        km_screen_clear(s,x+1,++y,cols-2,1,KM_COLOUR_DEFAULT); km_tree_styled(s,x+1,y,cols-2,NULL,shown,false);
        km_free(text); km_free(shown);
    }
    km_format_free(f);
}
void km_tree_draw(KmTree *t) {
    if(t->closed || !t->count) return;
    KmScreen *s=t->screen;
    if(s->cols && t->rows) {
        km_screen_clear(s,0,0,s->cols,s->rows,KM_COLOUR_DEFAULT);
        draw_lines(t);
        if(t->preview!=PREVIEW_OFF) draw_preview(t);
        if(t->help) draw_help(t);
        if(t->prompt) { s->mode|=KM_MODE_CURSOR; km_prompt_draw(t->prompt,s,0,s->cols,t->prompt_top?0:s->rows-1); }
        else { s->mode&=~(uint32_t)KM_MODE_CURSOR; km_screen_move(s,0,(int)(t->current-t->offset)); }
    }
    if(t->kind->draw_over) t->kind->draw_over(t->data,s);
    if(!t->updating) km_pane_redraw(t->pane);
}
void km_tree_view_name(KmTree *t, const char *name) { t->view=name; }

/* ---- Questions */
typedef struct { KmTree *tree; KmPromptInput *entered; void (*freed)(void *); void *data; } Question;
static bool answered(void *data, KmClient *c, const char *text, KmPromptKey how) {
    Question *q=data; return q->tree->closed || q->entered(q->data,c,text,how);
}
static void question_free(void *data) { Question *q=data; if(q->freed) q->freed(q->data); km_free(q); }
static bool list_key(KmTree *t, KmClient *c, KmKey *key, const KmMouse *m, unsigned *x);
static KmResult press_y(KmItem *item, void *data) {
    KmTree *t=km_tree_find((uint32_t)(uintptr_t)data); KmKey key='y'; unsigned x;
    if(!t || !t->prompt || !item->client) return KM_DONE;
    ++t->references; list_key(t,item->client,&key,NULL,&x); km_tree_draw(t); release(t);
    return KM_DONE;
}
void km_tree_prompt(KmTree *t, KmClient *c, const char *label, const char *input, KmPromptType type, unsigned flags,
                    KmPromptInput *entered, void (*freed)(void *), void *data) {
    KmSession *session=c?c->session:NULL; KmOptions *options=session?session->options:km_server.session_options;
    KmScope scope=km_scope(NULL,session,NULL,NULL); Question *q=km_alloc(sizeof(*q));
    clear_prompt(t);
    *q=(Question){t,entered,freed,data?data:t->data}; t->prompt_top=!strcmp(km_options_choice(options,"status-position"),"top");
    t->prompt=km_prompt_new(&(KmPromptStart){.options=options,.scope=&scope,.label=label,.input=input,.type=type,.flags=flags|KM_PROMPT_IN_MODE,
                                             .entered=answered,.freed=question_free,.data=q});
    km_tree_draw(t);
    if(flags&KM_PROMPT_SINGLE && flags&KM_PROMPT_ACCEPT && c) km_queue_append_callback(c,"accept",press_y,(void *)(uintptr_t)t->id);
}
/* Returns true if the key was for the prompt. */
static bool prompt_key(KmTree *t, KmClient *c, KmKey key, const KmMouse *m) {
    KmPrompt *prompt=t->prompt; KmPromptResult result={.key=KM_PROMPT_IGNORED}; unsigned x,y;
    if(!km_key_is_mouse(key)) result=km_prompt_key(prompt,c,key);
    else if(m && !m->release && !(m->button&(3|32|64|128)) && km_mouse_position(t->pane,m,false,&x,&y) && y==(t->prompt_top?0:t->screen->rows-1))
        result=km_prompt_mouse(prompt,c,x,0,t->screen->cols);
    if(t->closed) return true;
    if(!result.gone && t->prompt==prompt && (result.key==KM_PROMPT_CLOSED || result.closed)) clear_prompt(t);
    return result.key!=KM_PROMPT_IGNORED;
}

/* ---- Search and filter */
static KmTreeItem *last_below(KmTreeItem *item) { while(item->children.count) item=km_list_last(&item->children); return item; }
static KmTreeItem *following(const KmTree *t, KmTreeItem *item) {
    if(item->children.count) return item->children.items[0];
    for(;item;item=item->parent) {
        const KmList *list=item->parent?&item->parent->children:&t->items;
        if(item->at+1<list->count) return list->items[item->at+1];
    }
    return t->items.items[0];
}
static KmTreeItem *preceding(const KmTree *t, KmTreeItem *item) {
    const KmList *list=item->parent?&item->parent->children:&t->items;
    if(item->at) return last_below(list->items[item->at-1]);
    return item->parent?item->parent:last_below(km_list_last(&t->items));
}
static void search(KmTree *t) {
    KmTreeItem *start=current(t),*item=start;
    if(!t->search || !start) return;
    do {
        item=t->search_back?preceding(t,item):following(t,item);
        if(item==start) return;
    } while(!(t->kind->search?t->kind->search(t->data,item->data,t->search,t->ignore_case):
              (t->ignore_case?strcasestr(item->name,t->search):strstr(item->name,t->search))!=NULL));
    uint64_t tag=item->tag;
    while((item=item->parent)) item->open=true;
    km_tree_build(t); km_tree_go(t,tag); km_tree_draw(t);
}
static bool search_entered(void *data, KmClient *c, const char *text, KmPromptKey how) {
    KmTree *t=data; (void)c;
    km_free(t->search); t->search=text && *text?km_strdup(text):NULL;
    if(t->search) {
        t->ignore_case=true;
        for(const char *p=text;*p;++p) if(*p!=tolower((unsigned char)*p)) t->ignore_case=false;
        search(t);
    }
    return how!=KM_PROMPT_USED;
}
static bool filter_entered(void *data, KmClient *c, const char *text, KmPromptKey how) {
    KmTree *t=data; (void)c;
    km_free(t->filter); t->filter=text && *text?km_strdup(text):NULL;
    km_tree_build(t); return how!=KM_PROMPT_USED;
}

/* ---- Keys */
#define PANE_MOUSE(what,button) KM_KEY_MOUSE_CODE(what,KM_AT_PANE,button)
static const KmTreeMenu outside_menu[]={{"Scroll Left",'<'},{"Scroll Right",'>'},{"",0},{"Cancel",'q'},{NULL,0}};
typedef struct { KmTree *tree; KmClient *client; unsigned line; } MenuFor;
/* The choice is a key for the line the menu was opened on. The list can have changed or gone, and so can the
 * client that opened the menu; another one may have chosen. */
static void menu_chosen(void *data, KmClient *chooser, int choice, KmKey key) {
    MenuFor *menu=data; KmTree *t=menu->tree; (void)chooser;
    if(choice!=-1 && key!=KM_KEY_NONE && !t->closed && !(menu->client->flags&KM_CLIENT_DEAD) && menu->line<t->count) {
        t->current=menu->line;
        if(t->pane->mode_data==t) km_tree_key(t->pane,menu->client,key,NULL);
    }
    km_client_unref(menu->client); km_free(menu); release(t);
}
static void show_menu(KmTree *t, KmClient *c, unsigned x, unsigned y, bool outside) {
    const KmTreeMenu *lines=outside?outside_menu:t->kind->menu; unsigned line=t->offset+y<t->count?t->offset+y:t->current;
    if(!c || !c->session || !lines) return;
    char *title=outside?km_strdup(""):km_printf("#[align=centre]%s",t->lines[line].item->name); KmMenu *menu=km_menu_new(title); km_free(title);
    KmScope scope=km_scope(c,NULL,NULL,NULL);
    for(;lines->name;++lines) km_menu_add(menu,NULL,&scope,lines->name,*lines->name?lines->key:KM_KEY_NONE,NULL);
    if(!km_menu_count(menu)) { km_menu_free(menu); return; }
    unsigned half=km_menu_cols(menu)/2; MenuFor *about=km_alloc(sizeof(*about));
    *about=(MenuFor){t,km_client_ref(c),line}; ++t->references;
    const int left=(int)(x>half?x-half:0)+t->pane->x,top=(int)y+t->pane->y;
    km_menu_open(menu,c,&(KmMenuStart){.choice=-1,.x=left>0?(unsigned)left:0,.y=top>0?(unsigned)top:0,.lines=KM_BOX_DEFAULT,
                                        .scope=&scope,.key=KM_KEY_NONE,.chosen=menu_chosen,.data=about});
}
static void mouse_key(KmTree *t, KmClient *c, KmKey *key, const KmMouse *m, unsigned *at) {
    unsigned x,y; KmKey event=*key;
    bool first=event==PANE_MOUSE(KM_MOUSE_DOWN,1),third=event==PANE_MOUSE(KM_MOUSE_DOWN,3),twice=event==PANE_MOUSE(KM_MOUSE_DOUBLE_CLICK,1);
    *key=KM_KEY_NONE;
    if(!km_mouse_position(t->pane,m,false,&x,&y)) return;
    *at=x;
    if(x>t->screen->cols || y>t->rows) { /* on the preview, which the mode knows about */
        if(t->preview!=PREVIEW_OFF) *key=event;
        if(third) show_menu(t,c,x,y,true);
        return;
    }
    if(t->offset+y<t->count) {
        if(first || third || twice) t->current=t->offset+y;
        if(twice) *key='\r';
    }
    if(third) show_menu(t,c,x,y,false);
}
static void untag(const KmList *list) {
    for(size_t i=0;i<list->count;++i) { KmTreeItem *item=list->items[i]; item->tagged=false; untag(&item->children); }
}
/* A parent and something in it are never both tagged. */
static void toggle_tag(KmTreeItem *item) {
    item->tagged=!item->tagged;
    if(!item->tagged) return;
    untag(&item->children);
    for(KmTreeItem *parent=item->parent;parent;parent=parent->parent) parent->tagged=false;
}
static void next_order(KmTree *t) {
    const KmSortOrder *orders=t->kind->orders; unsigned i=0;
    if(!orders) return;
    while(orders[i]!=KM_SORT_NONE && orders[i]!=t->sort.order) ++i;
    if(orders[i]!=KM_SORT_NONE) ++i;
    t->sort.order=orders[orders[i]==KM_SORT_NONE?0:i]; km_tree_build(t);
}
static void collapse(KmTree *t) {
    const Line *line=&t->lines[t->current]; KmTreeItem *item=line->item;
    if(line->flat || !item->open) item=item->parent;
    if(!item) { up(t,false); return; }
    item->open=false; t->current=item->line; km_tree_build(t);
}
static void set_all_open(KmTree *t, bool open) {
    for(size_t i=0;i<t->items.count;++i) ((KmTreeItem *)t->items.items[i])->open=open;
    km_tree_build(t);
}
static void page(KmTree *t, bool forward) {
    for(unsigned i=0;i<t->rows && t->current!=(forward?t->count-1:0);++i) if(forward) down(t,true); else up(t,true);
}
#define CTRL(c) (KM_KEY_CTRL|(c))
/* Returns true if the mode should end. Changes *key to what the mode should see. */
static bool list_key(KmTree *t, KmClient *c, KmKey *key, const KmMouse *m, unsigned *x) {
    KmKey pressed=*key; *x=0;
    if(!t->count) { *key=KM_KEY_NONE; return true; }
    if(t->prompt && prompt_key(t,c,pressed,m)) { *key=KM_KEY_NONE; return false; }
    if(t->help) {
        *key=KM_KEY_NONE;
        if(!km_key_is_mouse(pressed) && pressed!=KM_KEY_FOCUS_IN && pressed!=KM_KEY_FOCUS_OUT) t->help=false;
        return false;
    }
    if(km_key_is_mouse(pressed) && m) { mouse_key(t,c,key,m,x); return false; }
    for(unsigned i=0;i<t->count;++i) if(t->lines[i].item->key!=KM_KEY_NONE && t->lines[i].item->key==pressed) { t->current=i; *key='\r'; return false; }
    switch(pressed) {
    case 'q': case 27: case CTRL('['): case CTRL('g'): return true;
    case KM_KEY_F1: case CTRL('h'): t->help=true; break;
    case KM_KEY_UP: case 'k': case PANE_MOUSE(KM_MOUSE_WHEEL_UP,0): case CTRL('p'): up(t,true); break;
    case KM_KEY_DOWN: case 'j': case PANE_MOUSE(KM_MOUSE_WHEEL_DOWN,0): case CTRL('n'): down(t,true); break;
    case KM_KEY_UP|KM_KEY_SHIFT: case 'K': swap(t,-1); break;
    case KM_KEY_DOWN|KM_KEY_SHIFT: case 'J': swap(t,1); break;
    case KM_KEY_PPAGE: case CTRL('b'): page(t,false); break;
    case KM_KEY_NPAGE: case CTRL('f'): page(t,true); break;
    case 'g': case KM_KEY_HOME: t->current=t->offset=0; break;
    case 'G': case KM_KEY_END: t->current=t->count-1; t->offset=t->count>t->rows?t->count-t->rows:0; break;
    case 't': if(!current(t)->no_tag) { toggle_tag(current(t)); if(m) down(t,false); } break;
    case 'T': for(unsigned i=0;i<t->count;++i) t->lines[i].item->tagged=false; break;
    case CTRL('t'):
        for(unsigned i=0;i<t->count;++i) { KmTreeItem *item=t->lines[i].item; item->tagged=item->parent?item->parent->no_tag:!item->no_tag; }
        break;
    case 'O': next_order(t); break;
    case 'r': t->sort.reversed=!t->sort.reversed; km_tree_build(t); break;
    case KM_KEY_LEFT: case 'h': case '-': collapse(t); break;
    case KM_KEY_RIGHT: case 'l': case '+':
        if(t->lines[t->current].flat || current(t)->open) down(t,false); else km_tree_open_current(t);
        break;
    case KM_KEY_META|'-': set_all_open(t,false); break;
    case KM_KEY_META|'+': set_all_open(t,true); break;
    case '?': case '/': case CTRL('s'):
        t->search_back=false; km_tree_prompt(t,c,"(search) ","",KM_PROMPT_SEARCH,KM_PROMPT_NO_FORMAT,search_entered,NULL,t); break;
    case 'n': t->search_back=false; search(t); break;
    case 'N': t->search_back=true; search(t); break;
    case 'f': km_tree_prompt(t,c,"(filter) ",t->filter,KM_PROMPT_SEARCH,KM_PROMPT_NO_FORMAT,filter_entered,NULL,t); break;
    case 'c': clear_prompt(t); km_free(t->filter); t->filter=NULL; km_tree_build(t); break;
    case 'v': t->preview=t->preview==PREVIEW_OFF?PREVIEW_BIG:t->preview==PREVIEW_BIG?PREVIEW_NORMAL:PREVIEW_OFF; km_tree_build(t); break;
    }
    return false;
}
void km_tree_key(KmPane *p, KmClient *c, KmKey key, const KmMouse *m) {
    KmTree *t=p->mode_data; bool finished=false; unsigned x=0;
    ++t->references;
    if(!t->kind->takes_key || !t->kind->takes_key(t->data,key,&finished)) {
        finished=list_key(t,c,&key,m,&x);
        if(!t->closed) finished=t->kind->act(t->data,c,key,m,x,finished);
    }
    if(!t->closed) { if(finished) km_mode_close(p); else km_tree_draw(t); }
    release(t);
}

void km_choice_run(KmClient *c, const KmScope *scope, const char *template, const char *name) {
    char *text=km_template_replace(template,name,1),*error=NULL;
    if(*text) {
        KmConfigLoad how={.client=c,.current=scope}; KmCommandList *list=km_text_commands(text,&how,&error); KmOrigin origin={0};
        if(scope) origin.scope=*scope;
        if(list) { km_queue_append(c,list,&origin); km_commands_free(list); }
        else if(c) { *error=(char)toupper((unsigned char)*error); km_client_message(c,-1,error); c->message_ignore_styles=true; }
        km_free(error);
    }
    km_free(text);
}
