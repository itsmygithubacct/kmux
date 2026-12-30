/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "events.h"
#include "model.h"
#include "queue.h"
#include "utf8.h"
#include <stdlib.h>
#include <string.h>
#include <termios.h>

static int by_name(const KmSession *a, const char *name) { return strcmp(a->name,name); }
static void insert_by_name(KmSession *s) {
    size_t at=0;
    while(at<km_server.sessions.count && by_name(km_server.sessions.items[at],s->name)<0) ++at;
    km_list_insert(&km_server.sessions,at,s);
}
char *km_session_clean_name(const char *name) {
    if(!*name || !km_utf8_valid(name)) return NULL;
    char *copy=km_strdup(name);
    for(char *p=copy;*p;++p) if(*p==':' || *p=='.') *p='_';
    char *clean=km_utf8_visible(copy,strlen(copy)); km_free(copy);
    return clean;
}
KmSession *km_session_find(const char *name) {
    for(size_t i=0;i<km_server.sessions.count;++i) {
        KmSession *s=km_server.sessions.items[i]; if(!strcmp(s->name,name)) return s;
    }
    return NULL;
}
KmSession *km_session_by_id(const char *text) {
    int64_t id; if(*text!='$' || !km_number(text+1,0,UINT32_MAX,&id,NULL)) return NULL;
    for(size_t i=0;i<km_server.sessions.count;++i) {
        KmSession *s=km_server.sessions.items[i]; if(s->id==(uint32_t)id) return s;
    }
    return NULL;
}
bool km_session_alive(const KmSession *s) { return s && !s->destroyed; }
KmSession *km_session_ref(KmSession *s) { ++s->references; return s; }
void km_session_unref(KmSession *s) {
    if(!s || --s->references) return;
    km_options_free(s->options); km_environ_free(s->environ);
    km_list_free(&s->places); km_list_free(&s->last);
    km_free(s->name); km_free(s->cwd); km_free(s->termios); km_free(s);
}
KmSession *km_session_new(const char *name, const char *cwd, KmEnviron *environ, const char *prefix) {
    KmSession *s=km_alloc(sizeof(*s));
    s->references=1; s->cwd=km_strdup(cwd); s->environ=environ;
    s->options=km_options_new(km_server.session_options);
    if(name) { s->name=km_strdup(name); s->id=km_server.next_session++; }
    else do {
        s->id=km_server.next_session++; km_free(s->name);
        s->name=prefix?km_printf("%s-%u",prefix,s->id):km_printf("%u",s->id);
    } while(km_session_find(s->name));
    s->created=km_time(); insert_by_name(s); km_session_touch(s);
    return s;
}
void km_session_touch(KmSession *s) { s->activity_time=km_time(); s->activity_point=km_activity_next(); }
void km_session_style_changed(KmSession *s) {
    if(!s) return;
    for(size_t i=0;i<s->places.count;++i) {
        const KmList *panes=&((KmWinlink *)s->places.items[i])->window->panes;
        for(size_t n=0;n<panes->count;++n) ((KmPane *)panes->items[n])->style_changed=true;
    }
}
void km_session_rename(KmSession *s, const char *clean) {
    km_list_remove(&km_server.sessions,s);
    KmFormat *names=km_event_details(); km_format_add(names,"hook_old_name","%s",s->name); km_format_add(names,"hook_new_name","%s",clean);
    char *copy=km_strdup(clean); km_free(s->name); s->name=copy; insert_by_name(s);
    km_session_redraw(s); km_notify_with("session-renamed",s,NULL,NULL,NULL,names);
}
static void free_place(KmWinlink *l) {
    if(km_server.marked_place==l) { km_server.marked_place=NULL; km_server.marked=NULL; }
    km_list_remove(&l->window->places,l); km_window_unref(l->window); km_free(l);
}
static void group_changed(const char *event, const KmGroup *g, KmSession *s) {
    KmFormat *f=km_event_details(); km_format_add(f,"hook_group","%s",g->name); km_format_add(f,"hook_group_size","%zu",g->sessions.count);
    km_notify_with(event,s,NULL,NULL,NULL,f);
}
void km_session_destroy(KmSession *s, bool notify) {
    if(s->destroyed) return;
    s->destroyed=true; km_list_remove(&km_server.sessions,s); km_timer_stop(&s->lock_timer);
    if(notify) km_notify("session-closed",s,NULL,NULL,NULL);
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i]; if(c->last_session==s) c->last_session=NULL;
    }
    if(s->group) {
        KmGroup *g=s->group; group_changed("session-removed-from-group",g,s); s->group=NULL; km_list_remove(&g->sessions,s);
        if(!g->sessions.count) { km_list_remove(&km_server.groups,g); km_list_free(&g->sessions); km_free(g->name); km_free(g); }
    }
    s->current=NULL;
    while(s->places.count) {
        KmWinlink *l=km_list_last(&s->places); --s->places.count;
        km_notify("window-unlinked",s,l->window,NULL,NULL); free_place(l);
    }
    s->last.count=0;
    km_session_unref(s);
}

KmWinlink *km_session_place(const KmSession *s, int index) {
    for(size_t i=0;i<s->places.count;++i) { KmWinlink *l=s->places.items[i]; if(l->index==index) return l; }
    return NULL;
}
static int free_index(const KmSession *s, int from) {
    int index=from;
    do { if(!km_session_place(s,index)) return index; index=index==INT32_MAX?0:index+1; } while(index!=from);
    return -1;
}
KmWinlink *km_session_link(KmSession *s, KmWindow *w, int index, char **error) {
    int at=index;
    if(index<0) at=free_index(s,(int)km_options_number(s->options,"base-index"));
    if(at<0 || km_session_place(s,at)) { *error=km_printf(index<0?"couldn't add window %d":"index in use: %d",index); return NULL; }
    KmWinlink *l=km_alloc(sizeof(*l));
    l->index=at; l->session=s; l->window=km_window_ref(w);
    size_t place=0; while(place<s->places.count && ((KmWinlink *)s->places.items[place])->index<at) ++place;
    km_list_insert(&s->places,place,l); km_list_add(&w->places,l);
    return l;
}
KmWinlink *km_session_last(const KmSession *s) { return s->last.count?s->last.items[0]:NULL; }
bool km_session_select(KmSession *s, KmWinlink *l) {
    if(!l || l==s->current) return false;
    KmWinlink *old=s->current;
    if(old) { km_list_remove(&s->last,old); km_list_insert(&s->last,0,old); }
    km_list_remove(&s->last,l);
    s->current=l; l->visited=true;
    /* Choosing it counts as activity, so if nobody sees the session it can be marked again. */
    km_window_clear_alerts(l->window); km_window_alert(l->window,KM_ALERT_ACTIVITY);
    km_session_touch(s); km_windows_fit(); km_session_redraw(s);
    KmFormat *windows=km_event_details();
    km_event_window(windows,"new_window",l->window); km_format_add(windows,"hook_new_window_index","%d",l->index);
    if(old) { km_event_window(windows,"old_window",old->window); km_format_add(windows,"hook_old_window_index","%d",old->index); }
    km_notify_with("session-window-changed",s,l->window,NULL,NULL,windows);
    return true;
}
KmWinlink *km_session_next(KmSession *s, KmWinlink *from, int step, bool with_alert) {
    size_t n=s->places.count,at=from?km_list_index(&s->places,from):n;
    if(!n || at==n) return NULL;
    for(size_t i=0;i<n;++i) {
        at=(at+(size_t)((int)n+step))%n; KmWinlink *l=s->places.items[at];
        if(!with_alert || l->alerts) return l;
    }
    return NULL;
}
bool km_session_unlink(KmSession *s, KmWinlink *l) {
    if(s->places.count==1) { km_session_end(s); return true; } /* its last window goes with it, after session-closed */
    if(s->current==l) {
        KmWinlink *next=km_session_last(s);
        if(!next) next=km_session_next(s,l,-1,false);
        if(next && next!=l) km_session_select(s,next);
    }
    km_list_remove(&s->last,l); km_list_remove(&s->places,l);
    if(s->current==l) s->current=NULL;
    km_notify("window-unlinked",s,l->window,NULL,NULL); free_place(l);
    if(s->group) km_group_synchronise(s);
    km_session_redraw(s);
    return false;
}
/* The last window is gone: where its clients go is up to detach-on-destroy. */
void km_session_end(KmSession *s) {
    if(s->destroyed) return;
    const char *choice=km_options_choice(s->options,"detach-on-destroy");
    KmSession *next=NULL; bool off=!strcmp(choice,"off"),loose=!strcmp(choice,"no-detached");
    size_t at=km_list_index(&km_server.sessions,s),n=km_server.sessions.count;
    if(off || loose) {
        for(size_t i=0;i<n;++i) {
            KmSession *other=km_server.sessions.items[i];
            if(other==s || (loose && other->attached)) continue;
            if(!next || other->activity_point>next->activity_point) next=other;
        }
    } else if(!strcmp(choice,"previous") && n>1) next=km_server.sessions.items[(at+n-1)%n];
    else if(!strcmp(choice,"next") && n>1) next=km_server.sessions.items[(at+1)%n];
    /* A client can ask to stay even if the session says to detach. */
    KmSession *newest=NULL;
    for(size_t i=0;i<n;++i) { KmSession *o=km_server.sessions.items[i];
        if(o!=s && (!newest || o->activity_point>newest->activity_point)) newest=o; }
    KmList clients={0};
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i]; if(c->session==s) km_list_add(&clients,km_client_ref(c));
    }
    for(size_t i=0;i<clients.count;++i) {
        KmClient *c=clients.items[i]; KmSession *to=next?next:c->flags&KM_CLIENT_NO_DETACH?newest:NULL;
        if(to) km_client_set_session(c,to); else { c->session=NULL; km_client_exit(c,0,"exited"); }
        km_client_unref(c);
    }
    km_list_free(&clients);
    km_session_destroy(s,true); km_windows_fit(); km_server_check_exit();
}
void km_session_renumber(KmSession *s) {
    int index=(int)km_options_number(s->options,"base-index");
    if(s->places.count>(size_t)INT32_MAX-(size_t)index+1) return; /* they do not fit */
    for(size_t i=0;i<s->places.count;++i) ((KmWinlink *)s->places.items[i])->index=index++;
    km_session_redraw(s);
}

KmGroup *km_group_find(const char *name) {
    for(size_t i=0;i<km_server.groups.count;++i) { KmGroup *g=km_server.groups.items[i]; if(!strcmp(g->name,name)) return g; }
    return NULL;
}
KmGroup *km_group_new(const char *name) {
    KmGroup *g=km_group_find(name); if(g) return g;
    g=km_alloc(sizeof(*g)); g->name=km_strdup(name);
    size_t at=0; while(at<km_server.groups.count && strcmp(((KmGroup *)km_server.groups.items[at])->name,name)<0) ++at;
    km_list_insert(&km_server.groups,at,g); return g;
}
void km_group_add(KmGroup *g, KmSession *s) {
    if(s->group==g) return;
    s->group=g; km_list_add(&g->sessions,s); group_changed("session-added-to-group",g,s);
}
static void copy_places(KmSession *from, KmSession *to) {
    int current=to->current?to->current->index:-1; KmList old=to->places,last=to->last;
    to->places=(KmList){0}; to->last=(KmList){0}; to->current=NULL;
    for(size_t i=0;i<from->places.count;++i) {
        KmWinlink *source=from->places.items[i]; char *error=NULL;
        KmWinlink *l=km_session_link(to,source->window,source->index,&error); km_free(error);
        if(!l) continue;
        l->alerts=source->alerts;
    }
    to->current=km_session_place(to,current);
    for(size_t i=0;i<last.count;++i) {
        KmWinlink *l=km_session_place(to,((KmWinlink *)last.items[i])->index);
        if(l && l!=to->current) km_list_add(&to->last,l);
    }
    if(!to->current) to->current=km_session_last(to);
    if(!to->current && from->current) to->current=km_session_place(to,from->current->index);
    if(!to->current && to->places.count) to->current=to->places.items[0];
    if(to->current) km_list_remove(&to->last,to->current);
    for(size_t i=0;i<old.count;++i) free_place(old.items[i]);
    km_list_free(&old); km_list_free(&last); km_session_redraw(to);
}
void km_group_synchronise(KmSession *from) {
    if(!from->group || !from->places.count) return;
    for(size_t i=0;i<from->group->sessions.count;++i) {
        KmSession *s=from->group->sessions.items[i]; if(s!=from) copy_places(from,s);
    }
}
void km_group_follow(KmSession *s) {
    for(size_t i=0;s->group && i<s->group->sessions.count;++i) {
        KmSession *from=s->group->sessions.items[i]; if(from!=s) { copy_places(from,s); return; }
    }
}
void km_session_redraw(KmSession *s) {
    for(size_t i=0;i<km_server.clients.count;++i) { KmClient *c=km_server.clients.items[i]; if(c->session==s) km_client_redraw(c); }
}
