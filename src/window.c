/* SPDX-License-Identifier: ISC */
/* Windows: sizes, zoom, neighbours and alerts, following window.c, resize.c, alerts.c
 * and names.c of tmux 3.8a.
 *
 * Copyright (c) 2007 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "control.h"
#include "events.h"
#include "menu.h"
#include "mode.h"
#include "model.h"
#include "queue.h"
#include "utf8.h"
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t next_window; static uint64_t next_active=1;
static KmList alert_windows; static KmTimer alert_timer;

KmWindow *km_window_new(unsigned cols, unsigned rows) {
    KmWindow *w=km_alloc(sizeof(*w));
    w->id=next_window++; w->references=1; w->name=km_strdup(""); w->cell_width=16; w->cell_height=32; /* until a terminal tells */
    w->options=km_options_new(km_server.window_options);
    w->cols=cols; w->rows=rows; w->manual_cols=cols; w->manual_rows=rows; w->layout_index=-1;
    w->created=km_time(); km_list_add(&km_server.windows,w);
    km_window_alert(w,KM_ALERT_ACTIVITY); /* a new window counts as active */
    return w;
}
KmWindow *km_window_ref(KmWindow *w) { ++w->references; return w; }
void km_window_unref(KmWindow *w) {
    if(!w) return;
    if(--w->references) return;
    ++w->references; /* closing panes must not come back here */
    km_menu_drop(w);
    km_notify("window-closed",NULL,w,NULL,NULL);
    /* Without a layout, so that a mode that closes with its pane does not arrange the others again. */
    km_layout_free(w->layout); w->layout=NULL;
    while(w->panes.count) { KmPane *p=km_list_last(&w->panes); --w->panes.count; km_pane_free(p); }
    km_list_remove(&km_server.windows,w);
    km_timer_stop(&w->silence_timer); km_timer_stop(&w->name_timer);
    km_options_free(w->options);
    km_list_free(&w->panes); km_list_free(&w->last); km_list_free(&w->places);
    km_free(w->name); km_free(w->old_layout); km_free(w);
}
KmWindow *km_window_by_id(uint32_t id) {
    for(size_t i=0;i<km_server.windows.count;++i) { KmWindow *w=km_server.windows.items[i]; if(w->id==id) return w; }
    return NULL;
}
KmWinlink *km_window_place_in(const KmWindow *w, const KmSession *s) {
    if(s->current && s->current->window==w) return s->current;
    for(size_t i=0;i<w->places.count;++i) { KmWinlink *l=w->places.items[i]; if(l->session==s) return l; }
    return NULL;
}
void km_window_set_name(KmWindow *w, const char *name, bool fixed) {
    char *clean=km_utf8_sanitise(name);
    if(fixed) { w->fixed_name=true; km_options_set_number(w->options,"automatic-rename",0); }
    if(!strcmp(clean,w->name)) { km_free(clean); return; }
    KmFormat *names=km_event_details(); km_format_add(names,"hook_old_name","%s",w->name); km_format_add(names,"hook_new_name","%s",clean);
    km_free(w->name); w->name=clean;
    km_window_redraw_status(w); km_notify_with("window-renamed",NULL,w,NULL,NULL,names);
}
/* The name from a command line: its first word without folder or a leading "exec". */
char *km_window_name_from(const char *command) {
    char *copy=km_strdup(command),*name=copy;
    if(*name=='"') ++name;
    name[strcspn(name,"\"")]=0;
    if(!strncmp(name,"exec ",5)) name+=5;
    while(*name==' ' || *name=='-') ++name;
    name[strcspn(name," ")]=0;
    for(size_t n=strlen(name);n>1 && !isalnum((unsigned char)name[n-1]) && !ispunct((unsigned char)name[n-1]);--n) name[n-1]=0;
    if(*name=='/' && strrchr(name,'/')[1]) name=strrchr(name,'/')+1;
    char *clean=km_utf8_sanitise(name); km_free(copy);
    return clean;
}
static void rename_now(void *data) {
    KmWindow *w=data;
    if(!w->active || !km_options_number(w->options,"automatic-rename")) return;
    KmScope scope=km_scope(NULL,NULL,w->places.count?w->places.items[0]:NULL,w->active);
    char *name=km_format_text(&scope,km_options_string(w->options,"automatic-rename-format"));
    km_window_set_name(w,name,false); km_free(name);
}
/* The program in front may have changed. Looked at no more than twice a second. */
void km_window_check_name(KmWindow *w) {
    if(!km_timer_running(&w->name_timer) && km_options_number(w->options,"automatic-rename"))
        km_timer_start(&w->name_timer,500,rename_now,w);
}

/* Panes and places. */
KmBorderStatus km_window_border_status(const KmWindow *w) {
    const char *at=km_options_choice(w->options,"pane-border-status");
    return !strcmp(at,"top")?KM_BORDER_STATUS_TOP:!strcmp(at,"bottom")?KM_BORDER_STATUS_BOTTOM:KM_BORDER_STATUS_OFF;
}
static KmPane *pane_in(const KmWindow *w, uint32_t id) {
    for(size_t i=0;i<w->panes.count;++i) { KmPane *p=w->panes.items[i]; if(p->id==id) return p; }
    return NULL;
}
/* Some modes want all of the window while their pane is zoomed. */
static bool only_a_mode(const KmWindow *w) { const KmPane *p=km_window_zoomed_pane(w); return p && p->mode && p->mode->hides_border_status; }
/* What the options say about borders and scroll bars. */
static void layout_rules(KmWindow *w) {
    bool hidden=only_a_mode(w);
    KmLayoutRules rules={.border_status=km_window_border_status(w),
        .bars=!strcmp(km_options_choice(w->options,"pane-scrollbars"),"on"),
        .bars_left=!strcmp(km_options_choice(w->options,"pane-scrollbars-position"),"left")};
    km_layout_set_rules(w->layout,&rules);
    for(size_t i=0;i<w->panes.count;++i) {
        KmPane *p=w->panes.items[i]; KmStyle bar; unsigned width=1;
        if(km_options_style(p->options,"pane-scrollbars-style",NULL,&bar)) width=(unsigned)((bar.width>0?bar.width:1)+(bar.pad>0?bar.pad:0));
        KmLayoutTraits traits={.borderless=!strcmp(km_options_choice(p->options,"pane-border-lines"),"none"),
                               .over_zoom=p->over_zoom,.bar_hidden=hidden || p->screen->saved_grid,.bar=width};
        km_layout_set_traits(w->layout,p->id,&traits);
    }
}
/* The numbers of the layout in its order become the order of the panes. */
static void follow_order(KmWindow *w) {
    size_t n=w->panes.count,known=0; uint32_t *ids=km_alloc((n+1)*sizeof(*ids)); size_t count=km_layout_order(w->layout,ids,n);
    KmList ordered={0};
    for(size_t i=0;i<count;++i) { KmPane *p=pane_in(w,ids[i]); if(p) { km_list_add(&ordered,p); ++known; } }
    for(size_t i=0;i<n && known<n;++i) if(km_list_index(&ordered,w->panes.items[i])==ordered.count) { km_list_add(&ordered,w->panes.items[i]); ++known; }
    km_list_free(&w->panes); w->panes=ordered; km_free(ids);
}
void km_window_apply_layout(KmWindow *w) {
    if(!w->layout) return;
    layout_rules(w); follow_order(w);
    size_t n=km_layout_count(w->layout); KmPlace *places=km_alloc((n+1)*sizeof(*places));
    n=km_layout_places(w->layout,only_a_mode(w)?KM_BORDER_STATUS_OFF:km_window_border_status(w),places,n);
    for(size_t i=0;i<w->panes.count;++i) { KmPane *p=w->panes.items[i]; p->visible=p->floating=false; }
    for(size_t i=0;i<n;++i) {
        KmPane *p=pane_in(w,places[i].pane); if(!p) continue;
        p->visible=true; km_pane_place(p,places[i].x,places[i].y,places[i].cols,places[i].rows,places[i].floating);
    }
    km_free(places); km_window_redraw(w);
}
void km_window_resize(KmWindow *w, unsigned cols, unsigned rows) {
    KmPane *zoomed=km_window_zoomed_pane(w);
    if(zoomed) km_window_unzoom(w);
    unsigned old_cols=w->cols,old_rows=w->rows,least_cols=cols,least_rows=rows;
    if(w->layout) { km_layout_resize(w->layout,cols,rows); km_layout_size(w->layout,&least_cols,&least_rows); }
    /* It can be no smaller than its layout. */
    w->cols=cols>least_cols?cols:least_cols; w->rows=rows>least_rows?rows:least_rows;
    if(zoomed) { km_window_apply_layout(w); km_window_zoom(w,zoomed); } /* the panes that it hides have the new sizes too */
    km_window_apply_layout(w); km_menu_fit(w);
    km_notify("window-layout-changed",NULL,w,NULL,NULL);
    if(w->cols!=old_cols || w->rows!=old_rows) km_notify_with("window-resized",NULL,w,NULL,NULL,km_event_sizes(w->cols,w->rows,old_cols,old_rows));
}
static void pane_changed(KmWindow *w, KmPane *p, const KmPane *old) {
    KmFormat *panes=km_event_details(); km_event_pane(panes,"new_pane",p); km_event_pane(panes,"old_pane",old);
    km_notify_with("window-pane-changed",NULL,w,p,NULL,panes);
}
bool km_window_select_pane(KmWindow *w, KmPane *p) {
    if(w->active==p || (w->modal && p!=w->modal)) return false;
    /* A pane that is hidden by the zoomed one ends the zoom. */
    if(!p->visible) km_window_unzoom(w);
    KmPane *old=w->active;
    km_list_remove(&w->last,p); if(old) { km_list_remove(&w->last,old); km_list_insert(&w->last,0,old); }
    w->active=p; p->active_point=next_active++;
    if(w->layout) km_layout_set_active(w->layout,p->id);
    km_pane_focus(old); km_pane_focus(p);
    km_window_check_name(w); km_window_redraw(w);
    if(old) pane_changed(w,p,old);
    return true;
}
/* A pane's area with the borders that belong to it, for finding neighbours. */
static bool touches(int from, int to, int start, int end) {
    return (from<start && to>end) || (from>=start && from<=end) || (to>=start && to<=end);
}
KmPane *km_window_neighbour(const KmWindow *w, const KmPane *p, int dx, int dy) {
    if(!p) return NULL;
    KmBorderStatus status=km_window_border_status(w); KmPane *best=NULL;
    int cols=(int)w->cols,rows=(int)w->rows,edge;
    int x=p->x,y=p->y,right=p->x+(int)p->cols,bottom=p->y+(int)p->rows;
    /* From the edge of the window it goes round to the other side. */
    if(dx<0) edge=x?x:cols+1;
    else if(dx>0) edge=right+1>=cols?0:right+1;
    else if(dy<0) edge=status==KM_BORDER_STATUS_TOP?(y==1?rows+1:y):status==KM_BORDER_STATUS_BOTTOM?(y?y:rows):(y?y:rows+1);
    else edge=status==KM_BORDER_STATUS_TOP?(bottom+1>=rows?1:bottom+1):
              status==KM_BORDER_STATUS_BOTTOM?(bottom+1>=rows-1?0:bottom+1):(bottom+1>=rows?0:bottom+1);
    for(size_t i=0;i<w->panes.count;++i) {
        KmPane *o=w->panes.items[i]; int ox=o->x,oy=o->y,oright=ox+(int)o->cols,obottom=oy+(int)o->rows;
        if(o==p) continue;
        bool at=dx<0?oright+1==edge:dx>0?ox==edge:dy<0?obottom+1==edge:oy==edge;
        bool beside=dx?touches(oy,obottom-1,y,bottom):touches(ox,oright-1,x,right);
        if(at && beside && (!best || o->active_point>best->active_point)) best=o;
    }
    return best;
}
bool km_window_focus_pane(KmWindow *w, KmPane *p) {
    if(w->active!=p && (!w->modal || p==w->modal) && p->visible && p->floating) km_layout_raise(w->layout,p->id);
    return km_window_select_pane(w,p);
}
int km_window_pane_index(const KmWindow *w, const KmPane *p) {
    size_t at=km_list_index(&w->panes,p);
    return at==w->panes.count?-1:(int)at+(int)km_options_number(w->options,"pane-base-index");
}
void km_window_release_pane(KmWindow *w, KmPane *p) {
    size_t at=km_list_index(&w->panes,p);
    if(km_server.marked==p) { km_server.marked=NULL; km_server.marked_place=NULL; }
    if(w->modal==p) w->modal=NULL;
    km_list_remove(&w->last,p); km_list_remove(&w->panes,p);
    if(w->active!=p) return;
    w->active=NULL;
    KmPane *next=w->last.count?w->last.items[0]:w->panes.count?w->panes.items[at?at-1:0]:NULL;
    if(next) { km_window_select_pane(w,next); pane_changed(w,next,p); }
}
void km_window_adopt_pane(KmWindow *w, KmPane *p) {
    p->window=w; km_options_set_parent(p->options,w->options);
    if(km_list_index(&w->panes,p)==w->panes.count) km_list_add(&w->panes,p);
    km_pane_options(p); km_window_apply_layout(w);
}
void km_window_remove_pane(KmWindow *w, KmPane *p) {
    /* The zoom ends, unless the pane only floated above it. */
    KmPane *zoomed=km_window_zoomed_pane(w); bool again=zoomed && zoomed!=p && p->over_zoom;
    km_window_unzoom(w);
    if(w->layout && w->panes.count>1) km_layout_remove(w->layout,p->id);
    km_window_release_pane(w,p);
    km_pane_free(p);
    if(!w->panes.count) { km_window_close(w); return; }
    if(again && w->active) km_window_zoom(w,w->active->over_zoom && w->active->floating?zoomed:w->active);
    km_window_apply_layout(w); km_notify("window-layout-changed",NULL,w,NULL,NULL);
}
/* Takes the window out of every session. */
void km_window_close(KmWindow *w) {
    km_window_ref(w);
    while(w->places.count) {
        KmWinlink *l=km_list_last(&w->places); KmSession *s=l->session;
        bool renumber=km_options_number(s->options,"renumber-windows")!=0;
        km_session_ref(s);
        if(!km_session_unlink(s,l) && renumber) km_session_renumber(s);
        km_session_unref(s);
    }
    km_window_unref(w);
}
KmPane *km_window_zoomed_pane(const KmWindow *w) {
    uint32_t id=w->layout?km_layout_zoomed(w->layout):KM_PANE_NONE; return id==KM_PANE_NONE?NULL:pane_in(w,id);
}
void km_window_zoom(KmWindow *w, KmPane *p) {
    if(w->panes.count<2 || km_window_zoomed_pane(w)) return;
    if(w->active!=p && !(w->active && w->active->over_zoom && w->active->floating)) km_window_select_pane(w,p);
    if(!km_layout_zoom(w->layout,p->id)) return;
    km_window_apply_layout(w);
    km_notify("window-zoomed",NULL,w,NULL,NULL); km_notify("window-layout-changed",NULL,w,NULL,NULL);
}
bool km_window_unzoom(KmWindow *w) {
    if(!w->layout || !km_layout_unzoom(w->layout)) return false;
    km_window_apply_layout(w);
    km_notify("window-unzoomed",NULL,w,NULL,NULL); km_notify("window-layout-changed",NULL,w,NULL,NULL);
    return true;
}

/* Alerts. Collected, and passed on once before the loop sleeps. */
static const struct { unsigned alert; const char *monitor,*action,*visual,*hook,*text; } alert_kinds[]={
    {KM_ALERT_BELL,"monitor-bell","bell-action","visual-bell","alert-bell","Bell"},
    {KM_ALERT_ACTIVITY,"monitor-activity","activity-action","visual-activity","alert-activity","Activity"},
    {KM_ALERT_SILENCE,"monitor-silence","silence-action","visual-silence","alert-silence","Silence"},
};
static void tell_clients(KmWinlink *l, const char *text, const char *option) {
    const char *visual=km_options_choice(l->session->options,option);
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i];
        if(c->session!=l->session || c->flags&KM_CLIENT_CONTROL) continue;
        if(strcmp(visual,"on") && c->tty) km_tty_bell(c->tty);
        if(!strcmp(visual,"off")) continue;
        char *message=c->session->current==l?km_printf("%s in current window",text):km_printf("%s in window %d",text,l->index);
        km_client_message(c,-1,message); km_free(message);
    }
}
static void pass_on_alerts(void *unused) {
    (void)unused; KmList windows=alert_windows; alert_windows=(KmList){0};
    for(size_t i=0;i<windows.count;++i) {
        KmWindow *w=windows.items[i]; unsigned alerts=w->alerting; w->alerting=0; /* the list holds it */
        for(size_t k=0;k<KM_COUNT(alert_kinds);++k) {
            if(!(alerts&alert_kinds[k].alert) || !km_options_number(w->options,alert_kinds[k].monitor)) continue;
            KmList told={0};
            for(size_t j=0;j<w->places.count;++j) {
                KmWinlink *l=w->places.items[j]; KmSession *s=l->session;
                if(alert_kinds[k].alert!=KM_ALERT_BELL && l->alerts&alert_kinds[k].alert) continue;
                if(s->current!=l || !s->attached) { l->alerts|=alert_kinds[k].alert; km_window_redraw_status(w); }
                const char *when=km_options_choice(s->options,alert_kinds[k].action);
                if(!strcmp(when,"none") || (!strcmp(when,"current") && l!=s->current) || (!strcmp(when,"other") && l==s->current)) continue;
                km_notify(alert_kinds[k].hook,s,w,NULL,NULL);
                if(km_list_index(&told,s)==told.count) { km_list_add(&told,s); tell_clients(l,alert_kinds[k].text,alert_kinds[k].visual); }
            }
            km_list_free(&told);
        }
        km_window_unref(w);
    }
    km_list_free(&windows);
}
static void silent(void *data) { km_window_alert(data,KM_ALERT_SILENCE); }
void km_window_watch_silence(KmWindow *w) {
    int64_t seconds=km_options_number(w->options,"monitor-silence");
    km_timer_stop(&w->silence_timer);
    if(seconds) km_timer_start(&w->silence_timer,(uint64_t)seconds*1000,silent,w);
}
void km_window_alert(KmWindow *w, unsigned alert) {
    if(alert==KM_ALERT_ACTIVITY) { w->activity_time=km_time(); w->activity_point=km_activity_next(); }
    km_window_watch_silence(w);
    bool wanted=false;
    for(size_t k=0;k<KM_COUNT(alert_kinds);++k)
        wanted=wanted || (alert&alert_kinds[k].alert && km_options_number(w->options,alert_kinds[k].monitor));
    if(!wanted) return;
    w->alerting|=alert;
    if(km_list_index(&alert_windows,w)==alert_windows.count) km_list_add(&alert_windows,km_window_ref(w));
    if(!km_timer_running(&alert_timer)) km_timer_start(&alert_timer,0,pass_on_alerts,NULL);
}
void km_window_clear_alerts(KmWindow *w) {
    for(size_t i=0;i<w->places.count;++i) ((KmWinlink *)w->places.items[i])->alerts=0;
    km_window_redraw_status(w);
}

/* Sizes. */
enum { NO_SIZE=KM_CLIENT_DEAD|KM_CLIENT_SUSPENDED|KM_CLIENT_EXITING };
static bool ignored(const KmClient *c) {
    if(!c->session || c->flags&NO_SIZE) return true;
    if(c->flags&KM_CLIENT_IGNORE_SIZE) for(size_t i=0;i<km_server.clients.count;++i) {
        const KmClient *o=km_server.clients.items[i];
        if(o->session && !(o->flags&(NO_SIZE|KM_CLIENT_IGNORE_SIZE))) return true;
    }
    return c->flags&KM_CLIENT_CONTROL && !c->changed_size && !c->window_sizes;
}
static bool shows(const KmClient *c, const KmWindow *w, bool only_current) {
    return only_current?c->session->current && c->session->current->window==w:km_window_place_in(w,c->session)!=NULL;
}
unsigned km_client_view_rows(const KmClient *c) {
    unsigned lines=c->flags&KM_CLIENT_CONTROL?0:km_client_status_lines(c);
    return c->rows>lines?c->rows-lines:c->rows;
}
/* No window is larger than a control client asked for it (refresh-client -C @N:XxY). */
static void at_most(const KmWindow *w, bool only_current, unsigned *cols, unsigned *rows) {
    for(size_t i=0;i<km_server.clients.count;++i) {
        const KmClient *c=km_server.clients.items[i]; unsigned x,y;
        if(!c->window_sizes || ignored(c) || !shows(c,w,only_current) || !km_control_size(c,w->id,&x,&y)) continue;
        if(x && x<*cols) *cols=x;
        if(y && y<*rows) *rows=y;
    }
}
/* What window-size makes of the clients. add counts as attached to s already. */
static bool wanted_size(const char *type, bool only_current, const KmClient *add, const KmSession *s,
                        const KmWindow *w, unsigned *cols, unsigned *rows, unsigned *cell_w, unsigned *cell_h) {
    if(!strcmp(type,"manual")) { if(w) { *cols=w->manual_cols; *rows=w->manual_rows; at_most(w,only_current,cols,rows); } return w!=NULL; }
    bool largest=!strcmp(type,"largest"),latest=!strcmp(type,"latest"),any=false; unsigned with=0;
    if(latest && w) for(size_t i=0;i<km_server.clients.count;++i) {
        const KmClient *c=km_server.clients.items[i]; if(!ignored(c) && km_window_place_in(w,c->session)) ++with;
    }
    for(size_t i=0;i<km_server.clients.count;++i) {
        const KmClient *c=km_server.clients.items[i];
        if(c!=add && (ignored(c) || (w?!shows(c,w,only_current):c->session!=s))) continue;
        if(latest && with>1 && c!=w->latest) continue;
        unsigned x,y;
        if(!w || !km_control_size(c,w->id,&x,&y) || !x || !y) { x=c->cols; y=km_client_view_rows(c); }
        if(!any) { *cols=x; *rows=y; any=true; }
        else if(largest) { if(x>*cols) *cols=x; if(y>*rows) *rows=y; }
        else { if(x<*cols) *cols=x; if(y<*rows) *rows=y; }
        if(c->cell_width>*cell_w && c->cell_height>*cell_h) { *cell_w=c->cell_width; *cell_h=c->cell_height; }
    }
    if(any && w) at_most(w,only_current,cols,rows);
    return any && *cols && *rows;
}
void km_window_default_size(KmClient *c, KmSession *s, unsigned *cols, unsigned *rows, unsigned *cell_w, unsigned *cell_h) {
    const char *type=km_options_choice(km_server.window_options,"window-size");
    *cell_w=*cell_h=0;
    if(!strcmp(type,"latest") && c && !ignored(c)) {
        *cols=c->cols; *rows=km_client_view_rows(c); *cell_w=c->cell_width; *cell_h=c->cell_height;
    } else {
        if(c && (c->flags&KM_CLIENT_CONTROL || !c->tty)) c=NULL;
        if(!wanted_size(type,false,c,s,NULL,cols,rows,cell_w,cell_h) &&
           sscanf(km_options_string(s->options,"default-size"),"%ux%u",cols,rows)!=2) { *cols=80; *rows=24; }
    }
    if(!*cols) *cols=1;
    if(!*rows) *rows=1;
    if(*cols>KM_LAYOUT_MAXIMUM) *cols=KM_LAYOUT_MAXIMUM;
    if(*rows>KM_LAYOUT_MAXIMUM) *rows=KM_LAYOUT_MAXIMUM;
}
void km_window_client_size(const KmWindow *w, const KmSession *s, bool largest, unsigned *cols, unsigned *rows) {
    unsigned cell_w=0,cell_h=0;
    if(!wanted_size(largest?"largest":"smallest",false,NULL,s,w,cols,rows,&cell_w,&cell_h) &&
       sscanf(km_options_string(s->options,"default-size"),"%ux%u",cols,rows)!=2) { *cols=80; *rows=24; }
}
static void fit(bool all) {
    for(size_t i=0;i<km_server.sessions.count;++i) ((KmSession *)km_server.sessions.items[i])->attached=0;
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i]; if(c->session && !(c->flags&NO_SIZE)) ++c->session->attached;
    }
    for(size_t i=0;i<km_server.windows.count;++i) {
        KmWindow *w=km_server.windows.items[i]; unsigned cols=0,rows=0,cell_w=0,cell_h=0;
        if(!w->active || !w->places.count) continue;
        if(!wanted_size(km_options_choice(w->options,"window-size"),km_options_number(w->options,"aggressive-resize")!=0,
                        NULL,NULL,w,&cols,&rows,&cell_w,&cell_h)) continue;
        if(cell_w) { w->cell_width=cell_w; w->cell_height=cell_h; }
        if(all || cols!=w->cols || rows!=w->rows) km_window_resize(w,cols,rows);
    }
}
void km_windows_fit(void) { fit(false); }
void km_windows_fit_now(void) { fit(true); }

/* Redrawing. */
void km_window_redraw(KmWindow *w) {
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i];
        if(c->session && c->session->current && c->session->current->window==w) km_client_redraw(c);
    }
}
void km_window_redraw_status(KmWindow *w) {
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i]; if(c->session && km_window_place_in(w,c->session)) km_client_redraw_status(c);
    }
}
