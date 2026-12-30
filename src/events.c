/* SPDX-License-Identifier: MIT */
#include "events.h"
#include "options.h"
#include "queue.h"
#include <stdio.h>
#include <string.h>

struct KmWatcher { char *name; void (*tell)(void *, const KmScope *, const KmFormat *); void *data; bool dead; uint64_t number; };
static KmList watchers; static KmStrings user_events; static unsigned telling; static uint64_t next_number;

KmWatcher *km_event_watch(const char *name, void (*tell)(void *, const KmScope *, const KmFormat *), void *data) {
    KmWatcher *w=km_alloc(sizeof(*w));
    *w=(KmWatcher){.name=km_strdup(name),.tell=tell,.data=data,.number=next_number++};
    km_list_add(&watchers,w);
    return w;
}
static void forget(KmWatcher *w) { km_list_remove(&watchers,w); km_free(w->name); km_free(w); }
void km_event_unwatch(KmWatcher *w) {
    if(!w) return;
    if(telling) w->dead=true; else forget(w);
}
void km_event_tell(const char *name, const KmScope *scope, KmFormat *values) {
    uint64_t end=next_number; /* those that come meanwhile are for the next event */
    ++telling;
    for(size_t i=0;i<watchers.count;++i) {
        KmWatcher *w=watchers.items[i];
        if(!w->dead && w->number<end && !strcmp(w->name,name)) w->tell(w->data,scope,values);
    }
    if(--telling) return;
    for(size_t i=watchers.count;i;--i) { KmWatcher *w=watchers.items[i-1]; if(w->dead) forget(w); }
}
void km_event_fire(const char *name, const KmScope *scope, KmFormat *values) {
    km_format_add(values,"hook_event","%s",name);
    km_event_tell(name,scope,values);
    const KmItem *running=km_queue_running(NULL);
    if((running && km_item_is_hook(running)) || (*name=='@' && !km_event_is_user(name))) return;
    km_hook_run(NULL,name,scope,values);
}
void km_event_describe(KmFormat *values, const KmSession *session, const KmWindow *window, int index, const KmPane *pane, const KmClient *client) {
    if(client) km_format_add(values,"hook_client","%s",client->name?client->name:"");
    if(session) { km_format_add(values,"hook_session","$%u",session->id); km_format_add(values,"hook_session_name","%s",session->name); }
    if(window) { km_format_add(values,"hook_window","@%u",window->id); km_format_add(values,"hook_window_name","%s",window->name); }
    if(index>=0) km_format_add(values,"hook_window_index","%d",index);
    if(pane) km_format_add(values,"hook_pane","%%%u",pane->id);
}
KmFormat *km_event_details(void) { return km_format_new(NULL); }
static void detail(KmFormat *f, const char *name, const char *end, const char *value) {
    char *full=km_printf("hook_%s%s",name,end); km_format_add(f,full,"%s",value); km_free(full);
}
static void numbered(KmFormat *f, const char *name, char kind, uint32_t id) {
    char value[16]; snprintf(value,sizeof(value),"%c%u",kind,id); detail(f,name,"",value);
}
void km_event_session(KmFormat *f, const char *name, const KmSession *s) { if(s) { numbered(f,name,'$',s->id); detail(f,name,"_name",s->name); } }
void km_event_window(KmFormat *f, const char *name, const KmWindow *w) { if(w) { numbered(f,name,'@',w->id); detail(f,name,"_name",w->name); } }
void km_event_pane(KmFormat *f, const char *name, const KmPane *p) { if(p) numbered(f,name,'%',p->id); }
KmFormat *km_event_sizes(unsigned cols, unsigned rows, unsigned old_cols, unsigned old_rows) {
    KmFormat *f=km_event_details();
    km_format_add(f,"hook_width","%u",cols); km_format_add(f,"hook_height","%u",rows);
    km_format_add(f,"hook_old_width","%u",old_cols); km_format_add(f,"hook_old_height","%u",old_rows);
    return f;
}
bool km_event_valid(const char *name) {
    const KmOptionEntry *entry=*name=='@'?NULL:km_option_find(name);
    return *name=='@' || (entry && entry->flags&KM_OPTION_HOOK);
}
bool km_event_is_user(const char *name) {
    for(size_t i=0;i<user_events.count;++i) if(!strcmp(user_events.items[i],name)) return true;
    return false;
}
void km_event_add_user(const char *name) { if(!km_event_is_user(name)) km_strings_add(&user_events,name); }
