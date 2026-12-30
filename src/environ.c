/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "environ.h"
#include <fnmatch.h>
#include <string.h>
typedef struct { char *name,*value; bool hidden; } Variable; /* value NULL: recorded as unset */
struct KmEnviron { Variable *items; size_t count,capacity; };

KmEnviron *km_environ_new(void) { return km_alloc(sizeof(KmEnviron)); }
void km_environ_free(KmEnviron *e) {
    if(!e) return;
    for(size_t i=0;i<e->count;++i) { km_free(e->items[i].name); km_free(e->items[i].value); }
    km_free(e->items); km_free(e);
}
/* Position of the name, or where it belongs. */
static size_t locate(const KmEnviron *e, const char *name, bool *found) {
    size_t low=0,high=e->count; *found=false;
    while(low<high) {
        size_t middle=(low+high)/2; int order=strcmp(name,e->items[middle].name);
        if(!order) { *found=true; return middle; }
        if(order<0) high=middle; else low=middle+1;
    }
    return low;
}
static Variable *slot(KmEnviron *e, const char *name) {
    bool found; size_t at=locate(e,name,&found);
    if(!found) {
        if(e->count==e->capacity) { e->capacity=e->capacity?e->capacity*2:32; e->items=km_realloc(e->items,e->capacity,sizeof(*e->items)); }
        memmove(e->items+at+1,e->items+at,(e->count-at)*sizeof(*e->items)); ++e->count;
        e->items[at]=(Variable){.name=km_strdup(name)};
    }
    return &e->items[at];
}
bool km_environ_find(const KmEnviron *e, const char *name, const char **value, bool *hidden) {
    bool found; size_t at=locate(e,name,&found);
    if(value) *value=found?e->items[at].value:NULL;
    if(hidden) *hidden=found && e->items[at].hidden;
    return found;
}
const char *km_environ_get(const KmEnviron *e, const char *name) { const char *v; km_environ_find(e,name,&v,NULL); return v; }
void km_environ_set(KmEnviron *e, const char *name, const char *value, bool hidden) {
    char *copy=km_strdup(value); Variable *v=slot(e,name); /* value may be the old one */
    km_free(v->value); v->value=copy; v->hidden=hidden;
}
void km_environ_put(KmEnviron *e, const char *assignment, bool hidden) {
    const char *equals=strchr(assignment,'=');
    if(!equals || equals==assignment) return;
    char *name=km_strndup(assignment,(size_t)(equals-assignment));
    km_environ_set(e,name,equals+1,hidden); km_free(name);
}
void km_environ_clear(KmEnviron *e, const char *name) { Variable *v=slot(e,name); km_free(v->value); v->value=NULL; v->hidden=false; }
void km_environ_remove(KmEnviron *e, const char *name) {
    bool found; size_t at=locate(e,name,&found); if(!found) return;
    km_free(e->items[at].name); km_free(e->items[at].value);
    --e->count; memmove(e->items+at,e->items+at+1,(e->count-at)*sizeof(*e->items));
}
void km_environ_copy(const KmEnviron *from, KmEnviron *to) {
    for(size_t i=0;i<from->count;++i) {
        const Variable *v=&from->items[i];
        if(v->value) km_environ_set(to,v->name,v->value,v->hidden); else km_environ_clear(to,v->name);
    }
}
void km_environ_update(const char *const *patterns, size_t count, const KmEnviron *from, KmEnviron *to) {
    for(size_t p=0;p<count;++p) {
        bool any=false;
        for(size_t i=0;i<from->count;++i) if(!fnmatch(patterns[p],from->items[i].name,0)) {
            if(from->items[i].value) km_environ_set(to,from->items[i].name,from->items[i].value,false);
            any=true;
        }
        if(!any) km_environ_clear(to,patterns[p]);
    }
}
void km_environ_each(const KmEnviron *e, void (*visit)(void *, const char *, const char *, bool), void *data) {
    for(size_t i=0;i<e->count;++i) visit(data,e->items[i].name,e->items[i].value,e->items[i].hidden);
}
char **km_environ_vector(const KmEnviron *e) {
    char **out=km_alloc((e->count+1)*sizeof(*out)); size_t n=0;
    for(size_t i=0;i<e->count;++i) if(e->items[i].value && !e->items[i].hidden)
        out[n++]=km_printf("%s=%s",e->items[i].name,e->items[i].value);
    return out;
}
