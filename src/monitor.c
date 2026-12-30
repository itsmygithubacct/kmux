/* SPDX-License-Identifier: ISC */
/* Watching formats, following monitor.c of tmux 3.8a.
 *
 * Copyright (c) 2026 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "monitor.h"
#include <string.h>

typedef struct { uint32_t id; int index; char *last; unsigned round; } Seen; /* one pane or window in one place */
typedef struct {
    char *name,*format; KmMonitorKind kind; uint32_t id; unsigned flags;
    KmList seen; unsigned count; int64_t time;
} Watch;
struct KmMonitor {
    KmClient *client; KmSession *session; void (*changed)(void *, const KmMonitorChange *); void *data;
    KmList watches; KmTimer timer; unsigned round; /* watches by name */
};

static void seen_free(Seen *s) { km_free(s->last); km_free(s); }
static void watch_free(Watch *w) {
    for(size_t i=0;i<w->seen.count;++i) seen_free(w->seen.items[i]);
    km_list_free(&w->seen); km_free(w->name); km_free(w->format); km_free(w);
}
static KmSession *session_of(const KmMonitor *m) {
    if(m->client) return m->client->session;
    if(!m->session) return km_server.sessions.count?km_server.sessions.items[0]:NULL;
    return km_session_alive(m->session)?m->session:NULL;
}
static void check(KmMonitor *m, Watch *w, KmSession *s, KmWinlink *l, KmPane *p) {
    uint32_t id=p?p->id:l?l->window->id:0; int index=l?l->index:0; Seen *seen=NULL;
    for(size_t i=0;i<w->seen.count && !seen;++i) { Seen *one=w->seen.items[i]; if(one->id==id && one->index==index) seen=one; }
    if(!seen) { seen=km_alloc(sizeof(*seen)); seen->id=id; seen->index=index; km_list_add(&w->seen,seen); }
    seen->round=m->round;
    KmScope scope=km_scope(m->client,s,l,p); KmFormat *f=km_format_new(&scope); km_format_no_jobs(f);
    char *value=km_format_expand(f,w->format),*before=seen->last; km_format_free(f);
    if(before && !strcmp(before,value)) { km_free(value); return; }
    seen->last=value;
    if((before || w->flags&KM_MONITOR_FIRST) && (!(w->flags&KM_MONITOR_TRUE) || km_format_true(value))) {
        ++w->count; w->time=km_time();
        KmMonitorChange change={w->name,value,before,m->client,s,l,p}; m->changed(m->data,&change);
    }
    km_free(before);
}
static void check_window(KmMonitor *m, Watch *w, KmSession *s, KmWindow *window, KmPane *p) {
    if(window) for(size_t i=0;i<window->places.count;++i) {
        KmWinlink *l=window->places.items[i]; if(l->session==s) check(m,w,s,l,p);
    }
}
static void tick(void *data) {
    KmMonitor *m=data; KmSession *s=session_of(m);
    km_timer_start(&m->timer,1000,tick,m);
    if(!s || !s->current) return;
    ++m->round;
    for(size_t i=0;i<m->watches.count;++i) { Watch *w=m->watches.items[i]; if(w->kind==KM_MONITOR_SESSION) check(m,w,s,NULL,NULL); }
    for(size_t i=0;i<m->watches.count;++i) {
        Watch *w=m->watches.items[i];
        if(w->kind==KM_MONITOR_PANE) { KmPane *p=km_pane_by_id(w->id); if(p && p->io) check_window(m,w,s,p->window,p); }
        else if(w->kind==KM_MONITOR_WINDOW) check_window(m,w,s,km_window_by_id(w->id),NULL);
    }
    for(int panes=1;panes>=0;--panes) for(size_t k=0;k<s->places.count;++k) {
        KmWinlink *l=s->places.items[k];
        for(size_t j=0;j<(panes?l->window->panes.count:1);++j) for(size_t i=0;i<m->watches.count;++i) {
            Watch *w=m->watches.items[i];
            if(w->kind==(panes?KM_MONITOR_PANES:KM_MONITOR_WINDOWS)) check(m,w,s,l,panes?l->window->panes.items[j]:NULL);
        }
    }
    /* Forget those that are gone. */
    for(size_t i=0;i<m->watches.count;++i) {
        Watch *w=m->watches.items[i]; if(w->kind!=KM_MONITOR_PANES && w->kind!=KM_MONITOR_WINDOWS) continue;
        for(size_t j=w->seen.count;j-->0;) {
            Seen *seen=w->seen.items[j]; if(seen->round!=m->round) { km_list_remove(&w->seen,seen); seen_free(seen); }
        }
    }
}
KmMonitor *km_monitor_new(KmClient *c, KmSession *s, void (*changed)(void *, const KmMonitorChange *), void *data) {
    KmMonitor *m=km_alloc(sizeof(*m)); m->client=c; m->session=s?km_session_ref(s):NULL; m->changed=changed; m->data=data; return m;
}
void km_monitor_free(KmMonitor *m) {
    if(!m) return;
    km_timer_stop(&m->timer); for(size_t i=0;i<m->watches.count;++i) watch_free(m->watches.items[i]);
    km_list_free(&m->watches); if(m->session) km_session_unref(m->session);
    km_free(m);
}
bool km_monitor_parse(const char *text, char **name, KmMonitorKind *kind, uint32_t *id, char **format) {
    const char *what=strchr(text,':'),*end=what?strchr(what+1,':'):NULL; if(!end) return false;
    char *word=km_strndup(what+1,(size_t)(end-what-1)); int64_t n=0; bool known=true; *id=0;
    if(!*word) *kind=KM_MONITOR_SESSION;
    else if(!strcmp(word,"%*")) *kind=KM_MONITOR_PANES;
    else if(!strcmp(word,"@*")) *kind=KM_MONITOR_WINDOWS;
    else if((*word=='%' || *word=='@') && km_number(word+1,0,INT32_MAX,&n,NULL)) *kind=*word=='%'?KM_MONITOR_PANE:KM_MONITOR_WINDOW;
    else known=false;
    km_free(word); if(!known) return false;
    *id=(uint32_t)n; *name=km_strndup(text,(size_t)(what-text)); *format=km_strdup(end+1); return true;
}
static Watch *find(const KmMonitor *m, const char *name) {
    for(size_t i=0;i<m->watches.count;++i) { Watch *w=m->watches.items[i]; if(!strcmp(w->name,name)) return w; }
    return NULL;
}
void km_monitor_add(KmMonitor *m, const char *name, KmMonitorKind kind, uint32_t id, const char *format, unsigned flags) {
    Watch *w=km_alloc(sizeof(*w)),*old=find(m,name); size_t at=0;
    w->name=km_strdup(name); w->format=km_strdup(format); w->kind=kind; w->id=id; w->flags=flags;
    if(old) { km_list_remove(&m->watches,old); watch_free(old); }
    while(at<m->watches.count && strcmp(((Watch *)m->watches.items[at])->name,name)<0) ++at;
    km_list_insert(&m->watches,at,w);
    if(!km_timer_running(&m->timer)) km_timer_start(&m->timer,1000,tick,m);
}
void km_monitor_remove(KmMonitor *m, const char *name) {
    Watch *w=find(m,name); if(w) { km_list_remove(&m->watches,w); watch_free(w); }
    if(!m->watches.count) km_timer_stop(&m->timer);
}
bool km_monitor_fired(const KmMonitor *m, const char *name, unsigned *count, int64_t *time) {
    const Watch *w=find(m,name); if(!w) return false;
    *count=w->count; *time=w->time; return true;
}
