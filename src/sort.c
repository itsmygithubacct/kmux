/* SPDX-License-Identifier: ISC */
/*
 * The orders follow sort.c in tmux 3.8a.
 *
 * Copyright (c) 2026 Dane Jensen <dhcjensen@gmail.com>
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

#include "sort.h"
#include "buffers.h"
#include <string.h>
#include <strings.h>

typedef int (*Compare)(const void *, const void *, KmSortOrder);

KmSortOrder km_sort_order(const char *text) {
    static const struct { const char *name; KmSortOrder order; } names[]={
        {"activity",KM_SORT_ACTIVITY},{"creation",KM_SORT_CREATION},{"index",KM_SORT_INDEX},{"key",KM_SORT_INDEX},
        {"modifier",KM_SORT_MODIFIER},{"name",KM_SORT_NAME},{"title",KM_SORT_NAME},{"order",KM_SORT_ORDER},
        {"size",KM_SORT_SIZE},{"z",KM_SORT_Z}};
    for(size_t i=0;text && i<KM_COUNT(names);++i) if(!strcasecmp(text,names[i].name)) return names[i].order;
    return KM_SORT_NONE;
}
const char *km_sort_name(KmSortOrder order) {
    static const char *const names[]={"","activity","creation","index","modifier","name","order","size","z"};
    return names[order];
}

static int number(uint64_t a, uint64_t b) { return (a>b)-(a<b); }
static int either(int first, int second) { return first?first:second; }

static int buffer(const void *x, const void *y, KmSortOrder order) {
    const KmBuffer *a=x,*b=y; int result=0;
    if(order==KM_SORT_CREATION) result=number(b->order,a->order);
    else if(order==KM_SORT_SIZE) result=number(a->size,b->size);
    return either(result,strcmp(a->name,b->name));
}
static int client(const void *x, const void *y, KmSortOrder order) {
    const KmClient *a=x,*b=y; int result=0;
    if(order==KM_SORT_SIZE) result=either(number(a->cols,b->cols),number(a->rows,b->rows));
    else if(order==KM_SORT_CREATION) result=number(a->id,b->id);
    else if(order==KM_SORT_ACTIVITY) result=number(b->activity_point,a->activity_point);
    return either(result,strcmp(a->name?a->name:"",b->name?b->name:""));
}
static int session(const void *x, const void *y, KmSortOrder order) {
    const KmSession *a=x,*b=y; int result=0;
    if(order==KM_SORT_INDEX || order==KM_SORT_CREATION) result=number(a->id,b->id);
    else if(order==KM_SORT_ACTIVITY) result=number(b->activity_point,a->activity_point);
    return either(result,strcmp(a->name,b->name));
}
static int place(const void *x, const void *y, KmSortOrder order) {
    const KmWinlink *a=x,*b=y; const KmWindow *aw=a->window,*bw=b->window; int result=0;
    if(order==KM_SORT_INDEX) result=(a->index>b->index)-(a->index<b->index);
    else if(order==KM_SORT_CREATION) result=number(aw->id,bw->id);
    else if(order==KM_SORT_ACTIVITY) result=number(bw->activity_point,aw->activity_point);
    else if(order==KM_SORT_SIZE) result=number((uint64_t)aw->cols*aw->rows,(uint64_t)bw->cols*bw->rows);
    return either(result,strcmp(aw->name,bw->name));
}
bool km_sort_places_differ(const KmWinlink *a, const KmWinlink *b, KmSortOrder order) { return place(a,b,order)!=0; }
int km_pane_level(const KmPane *pane) {
    const KmWindow *window=pane->window; int level=0; bool floats=false;
    if(!window->layout) return 0; /* it is closing */
    size_t count=window->panes.count; uint32_t *ids=km_alloc((count+1)*sizeof(*ids));
    count=km_layout_stack(window->layout,ids,count);
    /* The visible floating panes above it. One that does not float now, because it is tiled, zoomed or
     * hidden, is a level below those. */
    for(size_t i=0;i<count;++i) {
        KmPlace place; floats=km_layout_place(window->layout,ids[i],&place) && place.floating;
        if(ids[i]==pane->id) break;
        if(floats) ++level;
    }
    km_free(ids);
    return floats?level:level+1;
}
static const char *title(const KmPane *pane) { return km_pane_shown(pane)->title; }
static int pane(const void *x, const void *y, KmSortOrder order) {
    const KmPane *a=x,*b=y; int result=0;
    if(order==KM_SORT_ACTIVITY) result=number(a->active_point,b->active_point);
    else if(order==KM_SORT_CREATION) result=number(a->id,b->id);
    else if(order==KM_SORT_SIZE) result=number((uint64_t)a->cols*a->rows,(uint64_t)b->cols*b->rows);
    else if(order==KM_SORT_INDEX)
        result=number((uint64_t)km_window_pane_index(a->window,a),(uint64_t)km_window_pane_index(b->window,b));
    else if(order==KM_SORT_Z) result=number((uint64_t)km_pane_level(a),(uint64_t)km_pane_level(b));
    return either(result,strcmp(title(a),title(b)));
}
static int binding(const void *x, const void *y, KmSortOrder order) {
    const KmBinding *a=x,*b=y; int result=0;
    if(order==KM_SORT_INDEX) result=number(a->key,b->key);
    else if(order==KM_SORT_MODIFIER) result=number(a->key&KM_KEY_MODIFIERS,b->key&KM_KEY_MODIFIERS);
    return either(result,either(strcasecmp(a->table,b->table),number(a->key,b->key)));
}

/* Merging keeps equal items as they were, whatever the size of the list. */
static KmList sorted(KmList list, Compare compare, const KmSort *sort) {
    if(!sort || sort->order==KM_SORT_NONE || list.count<2) return list;
    void **items=list.items; size_t count=list.count;
    if(sort->order==KM_SORT_ORDER) {
        for(size_t i=0;sort->reversed && i<count/2;++i) { void *t=items[i]; items[i]=items[count-1-i]; items[count-1-i]=t; }
        return list;
    }
    void **spare=km_alloc(count*sizeof(*spare));
    for(size_t width=1;width<count;width*=2) {
        for(size_t low=0;low<count;low+=2*width) {
            size_t middle=low+width<count?low+width:count,high=low+2*width<count?low+2*width:count;
            for(size_t a=low,b=middle,to=low;to<high;++to) {
                bool second=a==middle;
                if(!second && b<high) {
                    int order=compare(items[a],items[b],sort->order);
                    second=sort->reversed?order<0:order>0;
                }
                spare[to]=second?items[b++]:items[a++];
            }
        }
        memcpy(items,spare,count*sizeof(*items));
    }
    km_free(spare);
    return list;
}

KmList km_sorted_buffers(const KmSort *sort) {
    KmList list={0};
    for(size_t i=0;i<km_buffers_count();++i) km_list_add(&list,km_buffers_at(i));
    return sorted(list,buffer,sort);
}
KmList km_sorted_clients(const KmSort *sort) {
    KmList list={0};
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *item=km_server.clients.items[i];
        if(item->session && !(item->flags&(KM_CLIENT_DEAD|KM_CLIENT_SUSPENDED|KM_CLIENT_EXITING))) km_list_add(&list,item);
    }
    return sorted(list,client,sort);
}
KmList km_sorted_sessions(const KmSort *sort) {
    KmList list={0};
    for(size_t i=0;i<km_server.sessions.count;++i) km_list_add(&list,km_server.sessions.items[i]);
    return sorted(list,session,sort);
}
KmList km_sorted_places(const KmSession *only, const KmSort *sort) {
    KmList list={0};
    for(size_t s=0;s<km_server.sessions.count;++s) {
        const KmSession *from=km_server.sessions.items[s];
        for(size_t i=0;(!only || from==only) && i<from->places.count;++i) km_list_add(&list,from->places.items[i]);
    }
    return sorted(list,place,sort);
}
static void add_panes(KmList *list, const KmWindow *window) {
    for(size_t i=0;i<window->panes.count;++i) km_list_add(list,window->panes.items[i]);
}
KmList km_sorted_panes(const KmSession *only, const KmWindow *window, const KmSort *sort) {
    KmList list={0};
    if(window) add_panes(&list,window);
    for(size_t s=0;!window && s<km_server.sessions.count;++s) {
        const KmSession *from=km_server.sessions.items[s];
        for(size_t i=0;(!only || from==only) && i<from->places.count;++i)
            add_panes(&list,((KmWinlink *)from->places.items[i])->window);
    }
    return sorted(list,pane,sort);
}
KmList km_sorted_bindings(const char *table, const KmSort *sort) {
    KmList list={0};
    for(size_t t=0;t<km_bindings_tables();++t) {
        const char *name=km_bindings_table_name(t);
        if(table && strcmp(table,name)) continue;
        for(size_t i=0;i<km_bindings_count(name);++i) km_list_add(&list,km_bindings_at(name,i));
    }
    return sorted(list,binding,sort);
}
