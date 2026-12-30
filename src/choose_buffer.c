/* SPDX-License-Identifier: ISC */
/* What is shown and the texts and formats follow window-buffer.c in tmux 3.8a:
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
#include "choose.h"
#include "editor.h"
#include "utf8.h"
#include "buffers.h"
#include <ctype.h>
#include <string.h>

/* choose-buffer: the paste buffers. */

typedef struct { char *name; } Item;
typedef struct { KmPane *pane; KmTree *tree; KmScope from; char *format,*key_format,*command; uint32_t editor; struct Edit *edit; } Data;

static void free_item(void *value) { Item *item=value; km_free(item->name); km_free(item); }
static KmFormat *format_for(const Data *d, const KmBuffer *buffer) {
    KmScope scope={0}; if(km_target_valid(&d->from)) { scope=d->from; scope.client=NULL; }
    scope.buffer=buffer; return km_format_new(&scope);
}
static void build(void *data, const KmSort *sort, uint64_t *current, const char *filter) {
    const Data *d=data; KmList buffers=km_sorted_buffers(sort); (void)current;
    for(size_t i=0;i<buffers.count;++i) {
        const KmBuffer *b=buffers.items[i]; KmFormat *f=format_for(d,b);
        char *value=filter?km_format_expand(f,filter):NULL; bool wanted=!filter || km_format_true(value);
        km_free(value);
        if(wanted) {
            Item *item=km_alloc(sizeof(*item)); item->name=km_strdup(b->name);
            char *text=km_format_expand(f,d->format); km_tree_add(d->tree,NULL,item,b->order,b->name,text,true); km_free(text);
        }
        km_format_free(f);
    }
    km_list_free(&buffers);
}
static KmKey key_of(void *data, void *value, unsigned line) {
    const Data *d=data; const KmBuffer *b=km_buffers_find(((Item *)value)->name);
    return b?km_choose_key(format_for(d,b),d->key_format,line):KM_KEY_NONE;
}
static void draw(void *data, void *value, KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows) {
    const KmBuffer *b=km_buffers_find(((Item *)value)->name); const KmCell plain=KM_CELL_DEFAULT; (void)data;
    if(!b) return;
    const char *at=(const char *)b->data,*end=at+b->size;
    for(unsigned i=0;i<rows && at<end;++i) {
        const char *stop=memchr(at,'\n',(size_t)(end-at)); size_t length=(size_t)((stop?stop:end)-at),most=((size_t)cols+1)*KM_CELL_BYTES;
        /* The start of a very long line is enough. */
        char *text=km_utf8_vis(at,length<most?length:most,KM_VIS_OCTAL|KM_VIS_CSTYLE|KM_VIS_TAB);
        if(*text) { km_screen_move(s,(int)x,(int)(y+i)); km_screen_put_text(s,&plain,text,(int)cols); }
        km_free(text);
        if(!stop) break;
        at=stop+1;
    }
}
static bool search(void *data, void *value, const char *text, bool ignore_case) {
    const KmBuffer *b=km_buffers_find(((Item *)value)->name); size_t length=strlen(text); (void)data;
    if(!b) return false;
    if((ignore_case?strcasestr(b->name,text):strstr(b->name,text))!=NULL) return true;
    if(!ignore_case) return length && memmem(b->data,b->size,text,length)!=NULL;
    for(size_t i=0;length && i+length<=b->size;++i) {
        size_t n=0; while(n<length && tolower(b->data[i+n])==tolower((unsigned char)text[n])) ++n;
        if(n==length) return true;
    }
    return false;
}

/* ---- The editor */
typedef struct Edit { uint32_t tree; char *name; uint64_t order; } Edit; /* order: another buffer can have the name by then */
static void free_edit(Edit *edit) { km_free(edit->name); km_free(edit); }
static void edited(void *with, const char *text, size_t size) {
    Edit *edit=with; KmTree *tree=km_tree_find(edit->tree); Data *d=tree?km_tree_data(tree):NULL; KmBuffer *b=km_buffers_find(edit->name);
    if(d) { d->editor=0; d->edit=NULL; }
    if(text && size && b && b->order==edit->order) {
        /* Editors end the last line. If it was not ended before, that is not a change. */
        if(b->size && b->data[b->size-1]!='\n' && text[size-1]=='\n') --size;
        if(size) km_buffers_replace(b,text,size);
    }
    if(d) { km_tree_build(d->tree); km_tree_draw(d->tree); }
    free_edit(edit);
}
static void start_edit(Data *d, const Item *item, KmClient *c) {
    const KmBuffer *b=km_buffers_find(item->name);
    if(!b) return;
    Edit *edit=km_alloc(sizeof(*edit)); *edit=(Edit){km_tree_id(d->tree),km_strdup(b->name),b->order};
    d->editor=km_editor_open(c,b->data,b->size,edited,edit);
    if(d->editor) d->edit=edit; else free_edit(edit);
}
static void draw_over(void *data, KmScreen *s) { const Data *d=data; if(d->editor) km_tree_waiting(s,km_editor_pid(d->editor)); }

/* ---- Keys */
static bool takes_key(void *data, KmKey key, bool *finished) {
    const Data *d=data;
    if(!km_buffers_count()) { *finished=true; return true; }
    if(!d->editor) return false;
    *finished=key=='q' || key==27 || key==3; return true;
}
static void delete_one(void *data, void *value, KmClient *c, KmKey key) {
    const Data *d=data; const Item *item=value; (void)c; (void)key;
    /* So that the line stays near when the list is made again. */
    if(item==km_tree_current(d->tree) && !km_tree_down(d->tree)) km_tree_up(d->tree);
    KmBuffer *b=km_buffers_find(item->name); if(b) km_buffers_remove(b);
}
static void paste_one(void *data, void *value, KmClient *c, KmKey key) {
    const Data *d=data; const Item *item=value; (void)key;
    if(km_buffers_find(item->name)) km_choice_run(c,NULL,d->command,item->name);
}
static bool act(void *data, KmClient *c, KmKey key, const KmMouse *m, unsigned x, bool finished) {
    Data *d=data; Item *item=km_tree_current(d->tree); (void)m; (void)x;
    if(!item) return true;
    switch(key) {
    case 'e': start_edit(d,item,c); break;
    case 'd': delete_one(d,item,c,key); km_tree_build(d->tree); break;
    case 'D': km_tree_each_tagged(d->tree,delete_one,c,key,false); km_tree_build(d->tree); break;
    case 'P': km_tree_each_tagged(d->tree,paste_one,c,key,false); return true;
    case 'p': case '\r': paste_one(d,item,c,key); return true;
    }
    return finished || !km_buffers_count();
}

static const char *const help[]={
    KM_CHOOSE_HELP("      Enter","Paste selected %1"),KM_CHOOSE_HELP("          p","Paste selected %1"),KM_CHOOSE_HELP("          P","Paste tagged %1s"),
    KM_CHOOSE_HELP("          d","Delete selected %1"),KM_CHOOSE_HELP("          D","Delete tagged %1s"),
    KM_CHOOSE_HELP("          e","Open %1 in editor"),KM_CHOOSE_HELP("          f","Enter a filter"),NULL};
static const KmTreeMenu menu[]={{"Paste",'p'},{"Paste Tagged",'P'},{"",0},{"Tag",'t'},{"Tag All",20},{"Tag None",'T'},{"",0},
    {"Delete",'d'},{"Delete Tagged",'D'},{"",0},{"Cancel",'q'},{NULL,0}};
static void free_data(void *data) {
    Data *d=data;
    if(d->editor) { km_editor_cancel(d->editor); free_edit(d->edit); } /* what it writes is lost, as in tmux */
    km_free(d->format); km_free(d->key_format); km_free(d->command); km_free(d);
}
static const KmSortOrder orders[]={KM_SORT_CREATION,KM_SORT_NAME,KM_SORT_SIZE,KM_SORT_NONE};
static const KmTreeKind kind={.build=build,.free_item=free_item,.free_data=free_data,.draw=draw,.draw_over=draw_over,.search=search,.key_of=key_of,
    .takes_key=takes_key,.act=act,.orders=orders,.help=help,.item_word="buffer",.menu=menu};
static bool open(KmPane *p, KmItem *item, const KmScope *target, KmArgs *args) {
    Data *d=km_alloc(sizeof(*d)); (void)item;
    *d=(Data){.pane=p,.from=*target,.format=km_choose_text(args,'F',km_choose_buffer_mode.default_format),
        .key_format=km_choose_text(args,'K',KM_CHOOSE_KEYS),.command=km_strdup(km_args_count(args)?km_args_string(args,0):"paste-buffer -p -b '%%'")};
    d->tree=km_tree_new(p,&kind,d,args); km_tree_start(d->tree,args); return true;
}
const KmMode km_choose_buffer_mode={.name="buffer-mode",.open=open,.close=km_tree_close,.resize=km_tree_resize,.key=km_tree_key,.update=km_tree_update,
    .default_format="#{t/p:buffer_created}: #{buffer_sample}"};
