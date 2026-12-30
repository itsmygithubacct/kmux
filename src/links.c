/* SPDX-License-Identifier: MIT */
#include "links.h"
#include "utf8.h"
#include <string.h>

enum { LINKS_MAX=5000, URI_MAX=1024, BUCKETS=512 };
typedef struct Link {
    KmLinks *owner; uint32_t number; char *uri,*id,*external;
    struct Link *older,*newer;  /* all links of the server */
    struct Link *next;          /* same bucket, only for links with an id */
} Link;
/* Numbers only grow and the oldest link always goes first, so items stays sorted. */
struct KmLinks { Link **items; size_t start,end,capacity; Link **buckets; uint32_t next; unsigned references; };

static Link *oldest,*newest; static unsigned total; static unsigned long long next_external=1;

static size_t bucket(const char *uri, const char *id) {
    uint32_t h=2166136261u;
    for(;*id;++id) h=(h^(uint8_t)*id)*16777619u;
    for(;*uri;++uri) h=(h^(uint8_t)*uri)*16777619u;
    return h%BUCKETS;
}
static void remove_first(KmLinks *l) {
    Link *link=l->items[l->start++];
    if(l->start==l->end) l->start=l->end=0;
    *(link->older?&link->older->newer:&oldest)=link->newer;
    *(link->newer?&link->newer->older:&newest)=link->older;
    --total;
    if(*link->id) {
        Link **at=&l->buckets[bucket(link->uri,link->id)];
        while(*at!=link) at=&(*at)->next;
        *at=link->next;
    }
    km_free(link->uri); km_free(link->id); km_free(link->external); km_free(link);
}

KmLinks *km_links_new(void) { KmLinks *l=km_alloc(sizeof(*l)); l->next=1; l->references=1; return l; }
KmLinks *km_links_ref(KmLinks *l) { ++l->references; return l; }
void km_links_reset(KmLinks *l) { while(l->start<l->end) remove_first(l); }
void km_links_free(KmLinks *l) {
    if(!l || --l->references) return;
    km_links_reset(l); km_free(l->items); km_free(l->buckets); km_free(l);
}
uint32_t km_links_put(KmLinks *l, const char *uri_in, const char *id_in) {
    char *uri=km_utf8_visible(uri_in,strlen(uri_in));
    if(strlen(uri)>URI_MAX) { km_free(uri); return 0; }
    char *id=km_utf8_visible(id_in?id_in:"",id_in?strlen(id_in):0);
    Link **chain=NULL;
    if(*id) {
        if(!l->buckets) l->buckets=km_alloc(BUCKETS*sizeof(*l->buckets));
        chain=&l->buckets[bucket(uri,id)];
        for(Link *link=*chain;link;link=link->next) if(!strcmp(link->id,id) && !strcmp(link->uri,uri)) {
            km_free(uri); km_free(id); return link->number;
        }
    }
    if(l->end==l->capacity) {
        if(l->start>l->capacity/2) {
            memmove(l->items,l->items+l->start,(l->end-l->start)*sizeof(*l->items));
            l->end-=l->start; l->start=0;
        } else {
            l->capacity=l->capacity?l->capacity*2:16;
            l->items=km_realloc(l->items,l->capacity,sizeof(*l->items));
        }
    }
    Link *link=km_alloc(sizeof(*link));
    *link=(Link){.owner=l,.number=l->next++,.uri=uri,.id=id,.external=km_printf("tmux%llX",next_external++),.older=newest};
    if(chain) { link->next=*chain; *chain=link; }
    l->items[l->end++]=link;
    *(newest?&newest->newer:&oldest)=link; newest=link;
    if(++total==LINKS_MAX) remove_first(oldest->owner);
    return link->number;
}
bool km_links_get(const KmLinks *l, uint32_t number, const char **uri, const char **id, const char **external) {
    if(!l || !number) return false;
    size_t low=l->start,high=l->end;
    while(low<high) {
        size_t middle=(low+high)/2;
        if(l->items[middle]->number<number) low=middle+1; else high=middle;
    }
    if(low>=l->end || l->items[low]->number!=number) return false;
    const Link *link=l->items[low];
    if(uri) *uri=link->uri;
    if(id) *id=link->id;
    if(external) *external=link->external;
    return true;
}
