/* SPDX-License-Identifier: MIT */
#include "cmd.h"
#include "events.h"
#include <string.h>

/* wait-for: named channels that commands wait on, wake and lock. With -E it waits for an event. */

typedef struct { char *name; bool locked,woken; KmList waiters,lockers; /* KmItem */ } Channel;
typedef struct { KmItem *item; KmWatcher *watcher; char *name,*filter; bool verbose; } EventWait;
static KmList channels,event_waits;

static const char *client_name(const KmItem *item) { return item->client && item->client->name?item->client->name:""; }
static Channel *find(const char *name) {
    for(size_t i=0;i<channels.count;++i) { Channel *c=channels.items[i]; if(!strcmp(c->name,name)) return c; }
    return NULL;
}
static Channel *get(const char *name) {
    Channel *c=find(name); if(c) return c;
    c=km_alloc(sizeof(*c)); c->name=km_strdup(name); km_list_add(&channels,c);
    return c;
}
static void remove_channel(Channel *c) {
    km_list_remove(&channels,c); km_list_free(&c->waiters); km_list_free(&c->lockers); km_free(c->name); km_free(c);
}
/* A channel that was woken before anybody waited is kept for the first who does. */
static void remove_unused(Channel *c) {
    if(c->locked || c->woken || c->waiters.count || c->lockers.count) return;
    km_log("remove empty wait channel %s",c->name); remove_channel(c);
}
static void remove_woken(Channel *c) { if(!c->locked && c->woken && !c->waiters.count) remove_channel(c); }
static void let_go(KmList *list, size_t at) { KmItem *item=list->items[at]; km_list_remove(list,item); km_item_continue(item); }

/* ---- Events */
static void event_wait_free(EventWait *wait) {
    km_list_remove(&event_waits,wait); km_event_unwatch(wait->watcher); km_free(wait->name); km_free(wait->filter); km_free(wait);
}
/* The values have hook_ in front for hooks, but not here. */
typedef struct { KmFormat *format; KmItem *item; } Values;
static void add_value(void *data, const char *name, const char *value) {
    const Values *v=data;
    if(strncmp(name,"hook_",5)) return;
    if(v->format) km_format_add(v->format,name+5,"%s",value); else km_item_print(v->item,"%s=%s",name+5,value);
}
static void happened(void *data, const KmScope *scope, const KmFormat *values) {
    EventWait *wait=data; (void)scope;
    if(wait->verbose) km_format_each(values,add_value,&(Values){.item=wait->item});
    if(wait->filter) {
        KmScope none={0}; KmFormat *format=km_item_format(wait->item,&none);
        km_format_no_jobs(format); km_format_each(values,add_value,&(Values){.format=format});
        bool good=km_filter(format,wait->filter); km_format_free(format);
        if(!good) return;
    }
    km_item_continue(wait->item); event_wait_free(wait);
}
static KmResult wait_for_event(KmItem *item, const char *name) {
    const KmArgs *args=item->command->args; const char *filter=km_args_get(args,'F'),*waiter=km_args_get(args,'w');
    if(!km_event_valid(name)) { km_item_error(item,"invalid event: %s",name); return KM_FAILED; }
    if(km_args_has(args,'l')) {
        for(size_t i=0;i<event_waits.count;++i) { const EventWait *w=event_waits.items[i]; if(!strcmp(w->name,name)) km_item_print(item,"%s",client_name(w->item)); }
        return KM_DONE;
    }
    if(waiter) {
        for(size_t i=0;i<event_waits.count;++i) {
            EventWait *w=event_waits.items[i];
            if(!strcmp(w->name,name) && !strcmp(client_name(w->item),waiter)) { km_item_continue(w->item); event_wait_free(w); return KM_DONE; }
        }
        km_item_error(item,"waiter %s not found",waiter); return KM_FAILED;
    }
    if(!item->client) { km_item_error(item,"not able to wait"); return KM_FAILED; }
    EventWait *wait=km_alloc(sizeof(*wait));
    *wait=(EventWait){.item=item,.name=km_strdup(name),.filter=filter?km_strdup(filter):NULL,.verbose=km_args_has(args,'v')};
    wait->watcher=km_event_watch(name,happened,wait); km_list_add(&event_waits,wait);
    return KM_WAIT;
}

/* ---- Channels */
static KmResult wake_all(Channel *c) {
    if(!c->waiters.count && !c->woken) { c->woken=true; return KM_DONE; }
    while(c->waiters.count) let_go(&c->waiters,0);
    remove_woken(c);
    /* If it was not woken before, it stays without a user, as in tmux. */
    return KM_DONE;
}
static KmResult unlock(KmItem *item, Channel *c, const char *name) {
    if(!c || !c->locked) { km_item_error(item,"channel %s not locked",name); return KM_FAILED; }
    if(c->lockers.count) let_go(&c->lockers,0); /* it has the lock now */
    else { c->locked=false; remove_woken(c); }
    return KM_DONE;
}
static KmResult wake_client(Channel *c, const char *client) {
    KmList *lists[]={c?&c->waiters:NULL,c?&c->lockers:NULL};
    for(size_t n=0;c && n<KM_COUNT(lists);++n) for(size_t i=0;i<lists[n]->count;++i)
        if(!strcmp(client_name(lists[n]->items[i]),client)) { let_go(lists[n],i); remove_unused(c); return KM_DONE; }
    return KM_DONE;
}
KmResult km_cmd_wait_for(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; const char *name=km_args_string(args,0);
    if(km_args_has(args,'E')) return wait_for_event(item,name);
    Channel *c=find(name);
    if(km_args_has(args,'l')) {
        for(size_t i=0;c && i<c->waiters.count;++i) km_item_print(item,"%s",client_name(c->waiters.items[i]));
        for(size_t i=0;c && i<c->lockers.count;++i) km_item_print(item,"%s",client_name(c->lockers.items[i]));
        return KM_DONE;
    }
    if(km_args_has(args,'w')) return wake_client(c,km_args_get(args,'w'));
    if(km_args_has(args,'S')) return wake_all(get(name));
    if(km_args_has(args,'U')) return unlock(item,c,name);
    bool lock=km_args_has(args,'L');
    if(!item->client) { km_item_error(item,lock?"not able to lock":"not able to wait"); return KM_FAILED; }
    c=get(name);
    if(lock) {
        if(c->locked) { km_list_add(&c->lockers,item); return KM_WAIT; }
        c->locked=true; return KM_DONE;
    }
    if(c->woken) { remove_woken(c); return KM_DONE; }
    km_list_add(&c->waiters,item);
    return KM_WAIT;
}
static bool concerns(const KmItem *item, const KmClient *client) { return !client || item->client==client; }
void km_waits_end(const KmClient *client) {
    for(size_t i=event_waits.count;i;--i) {
        EventWait *w=event_waits.items[i-1]; if(concerns(w->item,client)) { km_item_continue(w->item); event_wait_free(w); }
    }
    for(size_t n=channels.count;n;--n) {
        Channel *c=channels.items[n-1];
        for(size_t i=c->waiters.count;i;--i) if(concerns(c->waiters.items[i-1],client)) let_go(&c->waiters,i-1);
        for(size_t i=c->lockers.count;i;--i) if(concerns(c->lockers.items[i-1],client)) let_go(&c->lockers,i-1);
        if(!client) c->locked=c->woken=false;
        remove_unused(c);
    }
}
