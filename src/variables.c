/* SPDX-License-Identifier: ISC */
/*
 * The names and their meaning follow format.c in tmux 3.8a.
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
#include "variables.h"
#include "choose.h"
#include "cmd.h"
#include "copy.h"
#include "mode.h"
#include "utf8.h"
#include <ctype.h>
#include <fnmatch.h>
#include <limits.h>
#include <pwd.h>
#include <regex.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* What a format refers to, with the missing parts filled in. given says what the caller named. */
typedef struct {
    const KmScope *given; KmClient *client; KmSession *session; KmWinlink *place; KmWindow *window; KmPane *pane;
} View;
static View view_of(const KmScope *scope) {
    View v={.given=scope,.client=scope->client,.session=scope->session,.place=scope->winlink,.pane=scope->pane};
    if(!v.session && v.client) v.session=v.client->session;
    if(!v.place && v.session) v.place=v.session->current;
    if(!v.pane && v.place) v.pane=v.place->window->active;
    v.window=v.place?v.place->window:v.pane?v.pane->window:NULL;
    return v;
}
/* The item of a loop that is being expanded: loops say more about it than a scope can. */
typedef struct { const KmWinlink *place,*next,*previous; } Around;
static Around around;

static char *flag(bool on) { return km_strdup(on?"1":"0"); }
static char *text_of(const char *text) { return text?km_strdup(text):NULL; }
static bool marked_place(const KmWinlink *place) { KmScope marked; return km_target_marked(&marked) && marked.winlink==place; }

/* A list with commas between the items. NULL if it is empty. */
static void list_add(KmBuf *out, const char *item) {
    if(km_buf_length(out)) km_buf_add_byte(out,',');
    km_buf_add_string(out,item?item:"");
}
static void list_add_number(KmBuf *out, int number) { char *text=km_printf("%d",number); list_add(out,text); km_free(text); }
static char *list_done(KmBuf *out) { return km_buf_length(out)?km_buf_take(out):NULL; }

/* ---- Server */
static char *host(const View *v) { (void)v; char name[HOST_NAME_MAX+1]; return km_strdup(gethostname(name,sizeof(name))?"":name); }
static char *host_short(const View *v) { char *name=host(v); name[strcspn(name,".")]=0; return name; }
static char *process(const View *v) { (void)v; return km_printf("%ld",(long)getpid()); }
static char *user_id(const View *v) { (void)v; return km_printf("%ld",(long)getuid()); }
static char *user_name(uid_t id) { struct passwd *user=getpwuid(id); return user?km_strdup(user->pw_name):NULL; }
static char *user(const View *v) {
    (void)v; static char *name;
    if(!name) name=user_name(getuid());
    return text_of(name);
}
static char *version(const View *v) { (void)v; return km_strdup(KMUX_TMUX_VERSION); }
static char *kmux_version(const View *v) { (void)v; return km_strdup(KMUX_VERSION); } /* empty in tmux, so a file for both can ask */
static char *socket_path(const View *v) { (void)v; return text_of(km_server.socket_path); }
static char *start_time(const View *v) { (void)v; return km_printf("%lld",(long long)km_server.started); }
static char *sixel(const View *v) { (void)v; return flag(true); }
static char *config_files(const View *v) {
    (void)v; KmBuf out={0};
    for(size_t i=0;i<km_server.config_files.count;++i) list_add(&out,km_server.config_files.items[i]);
    return km_buf_take(&out);
}
static char *next_session_id(const View *v) { (void)v; return km_printf("$%u",km_server.next_session); }
static char *server_sessions(const View *v) { (void)v; return km_printf("%zu",km_server.sessions.count); }
static char *buffer_mode_format(const View *v) { (void)v; return km_strdup(km_choose_buffer_mode.default_format); }
static char *client_mode_format(const View *v) { (void)v; return km_strdup(km_choose_client_mode.default_format); }
static char *tree_mode_format(const View *v) { (void)v; return km_strdup(km_choose_tree_mode.default_format); }

/* ---- Buffers */
static const KmBuffer *buffer_of(const View *v) { return v->given->buffer?v->given->buffer:km_buffers_top(); }
static char *buffer_name(const View *v) { const KmBuffer *b=buffer_of(v); return b?km_strdup(b->name):NULL; }
static char *buffer_sample(const View *v) { const KmBuffer *b=buffer_of(v); return b?km_buffers_sample(b):NULL; }
static char *buffer_full(const View *v) { const KmBuffer *b=buffer_of(v); return b?km_strndup((const char *)b->data,b->size):NULL; }
static char *buffer_size(const View *v) { const KmBuffer *b=buffer_of(v); return b?km_printf("%zu",b->size):NULL; }
static char *buffer_created(const View *v) { const KmBuffer *b=buffer_of(v); return b?km_printf("%lld",(long long)b->created):NULL; }

void km_variables_add_buffer(KmFormat *format, const KmBuffer *buffer) { km_format_set_buffer(format,buffer); }

/* ---- Client */
static char *client_cell_height(const View *v) { return v->client && v->client->tty?km_printf("%u",v->client->cell_height):NULL; }
static char *client_cell_width(const View *v) { return v->client && v->client->tty?km_printf("%u",v->client->cell_width):NULL; }
static char *client_colours(const View *v) {
    if(!v->client || !v->client->tty) return NULL;
    unsigned n=km_tty_colours(v->client->tty);
    return km_printf("%u",n>=1u<<24?1u<<24:n>=256?256:n>=16?16:n>=8?8:2);
}
static char *client_flags(const View *v) { return v->client?km_client_flags_text(v->client):NULL; }
static char *client_height(const View *v) { return v->client && v->client->tty?km_printf("%u",v->client->rows):NULL; }
static const char *first_table(const KmClient *client) {
    const char *name=client->session?km_options_string(client->session->options,"key-table"):"root";
    return *name?name:"root";
}
static char *client_key_table(const View *v) { return v->client?km_strdup(v->client->key_table?v->client->key_table:first_table(v->client)):NULL; }
static char *client_prefix(const View *v) {
    return v->client?flag(v->client->key_table && strcmp(v->client->key_table,first_table(v->client))):NULL;
}
static char *client_last_session(const View *v) {
    KmSession *last=v->client?v->client->last_session:NULL;
    return last && km_session_alive(last)?km_strdup(last->name):NULL;
}
static char *client_session(const View *v) { return v->client && v->client->session?km_strdup(v->client->session->name):NULL; }
static char *client_features(const View *v) {
    if(!v->client) return NULL;
    return v->client->tty?km_tty_feature_names(v->client->tty):km_strdup(v->client->features?v->client->features:"");
}
static char *client_type(const View *v) {
    const char *type=v->client && v->client->tty?km_tty_type(v->client->tty):NULL;
    return v->client?km_strdup(type?type:""):NULL;
}
static char *client_theme(const View *v) {
    if(!v->client || v->client->theme==KM_THEME_UNKNOWN) return NULL;
    return km_strdup(v->client->theme==KM_THEME_DARK?"dark":"light");
}
static char *client_uid(const View *v) { return v->client && v->client->user!=(uid_t)-1?km_printf("%ld",(long)v->client->user):NULL; }
static char *client_user(const View *v) { return v->client && v->client->user!=(uid_t)-1?user_name(v->client->user):NULL; }
static bool bigger(const KmClient *client) {
    if(!client->session || !client->session->current) return false;
    const KmWindow *window=client->session->current->window;
    return client->cols<window->cols || km_client_view_rows(client)<window->rows;
}
static char *window_bigger(const View *v) { return v->client?flag(bigger(v->client)):NULL; }
static char *window_offset_x(const View *v) { return v->client && bigger(v->client)?km_printf("%u",v->client->view_x):NULL; }
static char *window_offset_y(const View *v) { return v->client && bigger(v->client)?km_printf("%u",v->client->view_y):NULL; }

/* ---- Session */
static char *session_id(const View *v) { return v->session?km_printf("$%u",v->session->id):NULL; }
static char *session_active(const View *v) { return v->session && v->client?flag(v->client->session==v->session):NULL; }
static char *session_format(const View *v) { return flag(v->given->session && !v->given->winlink && !v->given->pane); }
static char *session_attached_list(const View *v) {
    KmBuf out={0};
    for(size_t i=0;v->session && i<km_server.clients.count;++i) {
        const KmClient *client=km_server.clients.items[i];
        if(client->session==v->session) list_add(&out,client->name);
    }
    return list_done(&out);
}
static const struct { unsigned alert; char mark; } marks[]={{KM_ALERT_ACTIVITY,'#'},{KM_ALERT_BELL,'!'},{KM_ALERT_SILENCE,'~'}};
static char *session_alert(const View *v) {
    if(!v->session) return NULL;
    KmBuf out={0}; unsigned seen=0;
    for(size_t i=0;i<v->session->places.count;++i) {
        const KmWinlink *place=v->session->places.items[i];
        for(size_t m=0;m<KM_COUNT(marks);++m)
            if(place->alerts&marks[m].alert && !(seen&marks[m].alert)) { km_buf_add_byte(&out,(uint8_t)marks[m].mark); seen|=marks[m].alert; }
    }
    return km_buf_take(&out);
}
static char *session_alerts(const View *v) {
    if(!v->session) return NULL;
    KmBuf out={0};
    for(size_t i=0;i<v->session->places.count;++i) {
        const KmWinlink *place=v->session->places.items[i];
        if(!place->alerts) continue;
        list_add_number(&out,place->index);
        for(size_t m=0;m<KM_COUNT(marks);++m) if(place->alerts&marks[m].alert) km_buf_add_byte(&out,(uint8_t)marks[m].mark);
    }
    return km_buf_take(&out);
}
static char *session_has(const View *v, unsigned alert) {
    if(!v->session) return NULL;
    bool found=false;
    for(size_t i=0;i<v->session->places.count;++i) found=found || ((KmWinlink *)v->session->places.items[i])->alerts&alert;
    return flag(found);
}
static char *session_activity_flag(const View *v) { return session_has(v,KM_ALERT_ACTIVITY); }
static char *session_bell_flag(const View *v) { return session_has(v,KM_ALERT_BELL); }
static char *session_silence_flag(const View *v) { return session_has(v,KM_ALERT_SILENCE); }
static char *session_stack(const View *v) {
    if(!v->session || !v->session->current) return NULL;
    KmBuf out={0}; list_add_number(&out,v->session->current->index);
    for(size_t i=0;i<v->session->last.count;++i) list_add_number(&out,((KmWinlink *)v->session->last.items[i])->index);
    return km_buf_take(&out);
}
static char *session_windows(const View *v) { return v->session?km_printf("%zu",v->session->places.count):NULL; }
static char *session_marked(const View *v) { KmScope marked; return v->session?flag(km_target_marked(&marked) && marked.session==v->session):NULL; }
static char *session_many_attached(const View *v) { return v->session?flag(v->session->attached>1):NULL; }
static const KmGroup *group(const View *v) { return v->session?v->session->group:NULL; }
static unsigned group_clients(const KmGroup *g) {
    unsigned count=0;
    for(size_t i=0;i<g->sessions.count;++i) count+=((KmSession *)g->sessions.items[i])->attached;
    return count;
}
static char *session_group(const View *v) { return group(v)?km_strdup(group(v)->name):NULL; }
static char *session_grouped(const View *v) { return v->session?flag(group(v)!=NULL):NULL; }
static char *session_group_size(const View *v) { return group(v)?km_printf("%zu",group(v)->sessions.count):NULL; }
static char *session_group_attached(const View *v) { return group(v)?km_printf("%u",group_clients(group(v))):NULL; }
static char *session_group_many(const View *v) { return group(v)?flag(group_clients(group(v))>1):NULL; }
static char *session_group_list(const View *v) {
    KmBuf out={0}; const KmGroup *g=group(v);
    for(size_t i=0;g && i<g->sessions.count;++i) list_add(&out,((KmSession *)g->sessions.items[i])->name);
    return list_done(&out);
}
static char *session_group_attached_list(const View *v) {
    KmBuf out={0}; const KmGroup *g=group(v);
    for(size_t i=0;g && i<km_server.clients.count;++i) {
        const KmClient *client=km_server.clients.items[i];
        if(client->session && client->session->group==g) list_add(&out,client->name);
    }
    return list_done(&out);
}
static char *active_window_index(const View *v) { return v->session && v->session->current?km_printf("%d",v->session->current->index):NULL; }
static char *last_window_index(const View *v) {
    const KmWinlink *last=v->session?km_list_last(&v->session->places):NULL;
    return last?km_printf("%d",last->index):NULL;
}

/* ---- Window */
static bool current(const KmWinlink *place) { return place->session->current==place; }
static bool previous(const KmWinlink *place) { return place->session->last.count && place->session->last.items[0]==place; }
static char *window_active(const View *v) { return v->place?flag(current(v->place)):NULL; }
static char *window_last_flag(const View *v) { return v->place?flag(previous(v->place)):NULL; }
static char *window_index(const View *v) { return v->place?km_printf("%d",v->place->index):NULL; }
static char *window_id(const View *v) { return v->window?km_printf("@%u",v->window->id):NULL; }
static char *window_format(const View *v) { return flag(v->given->winlink && !v->given->pane); }
static char *window_panes(const View *v) { return v->window?km_printf("%zu",v->window->panes.count):NULL; }
static char *window_activity_flag(const View *v) { return v->place?flag(v->place->alerts&KM_ALERT_ACTIVITY):NULL; }
static char *window_bell_flag(const View *v) { return v->place?flag(v->place->alerts&KM_ALERT_BELL):NULL; }
static char *window_silence_flag(const View *v) { return v->place?flag(v->place->alerts&KM_ALERT_SILENCE):NULL; }
static char *window_start_flag(const View *v) { return v->place?flag(v->place->session->places.items[0]==v->place):NULL; }
static char *window_end_flag(const View *v) { return v->place?flag(km_list_last(&v->place->session->places)==v->place):NULL; }
static char *window_marked_flag(const View *v) { return v->place?flag(marked_place(v->place)):NULL; }
static char *window_modal_pane(const View *v) { return v->window && v->window->modal?km_printf("%%%u",v->window->modal->id):NULL; }
static char *window_zoomed_flag(const View *v) { return v->window?flag(km_window_zoomed_pane(v->window)!=NULL):NULL; }
static char *place_flags(const KmWinlink *place, bool escaped) {
    if(!place) return NULL;
    KmBuf out={0};
    if(place->alerts&KM_ALERT_ACTIVITY) km_buf_add_string(&out,escaped?"##":"#");
    if(place->alerts&KM_ALERT_BELL) km_buf_add_byte(&out,'!');
    if(place->alerts&KM_ALERT_SILENCE) km_buf_add_byte(&out,'~');
    if(current(place)) km_buf_add_byte(&out,'*');
    if(previous(place)) km_buf_add_byte(&out,'-');
    if(marked_place(place)) km_buf_add_byte(&out,'M');
    if(place->window->modal) km_buf_add_byte(&out,'O');
    if(km_window_zoomed_pane(place->window)) km_buf_add_byte(&out,'Z');
    return km_buf_take(&out);
}
static char *window_flags(const View *v) { return place_flags(v->place,true); }
static char *window_raw_flags(const View *v) { return place_flags(v->place,false); }
static char *layout_text(const View *v, unsigned flags) {
    const KmWindow *window=v->window; const KmClient *client=v->given->asker?v->given->asker:v->client;
    if(!window) return NULL;
    uint32_t *last=km_alloc((window->last.count+1)*sizeof(*last));
    for(size_t i=0;i<window->last.count;++i) last[i]=((const KmPane *)window->last.items[i])->id;
    if(client && client->flags&KM_CLIENT_CONTROL && !(client->flags&KM_CLIENT_NEW_LAYOUTS)) flags|=KM_LAYOUT_OLD;
    char *text=km_layout_print(window->layout,flags,(unsigned)km_options_number(window->options,"pane-base-index"),last,window->last.count);
    km_free(last);
    return text;
}
static char *window_layout(const View *v) { return layout_text(v,0); }
static char *window_visible_layout(const View *v) { return layout_text(v,KM_LAYOUT_VISIBLE); }
static bool manual(const KmWindow *window) {
    char *size=km_options_text(window->options,"window-size"); bool yes=size && !strcmp(size,"manual");
    km_free(size); return yes;
}
static char *window_manual_width(const View *v) { return !v->window?NULL:manual(v->window)?km_printf("%u",v->window->manual_cols):km_strdup(""); }
static char *window_manual_height(const View *v) { return !v->window?NULL:manual(v->window)?km_printf("%u",v->window->manual_rows):km_strdup(""); }
static char *window_stack_index(const View *v) {
    if(!v->place) return NULL;
    const KmList *last=&v->place->session->last; size_t at=km_list_index(last,v->place);
    return km_printf("%zu",at<last->count?at+1:0);
}
static char *window_linked(const View *v) { return v->place?flag(v->place->window->places.count>1):NULL; }
static char *window_linked_sessions(const View *v) {
    if(!v->place) return NULL;
    unsigned count=0; const KmWindow *window=v->place->window;
    /* A group counts once, for its first session. */
    for(size_t i=0;i<km_server.groups.count;++i) {
        const KmGroup *g=km_server.groups.items[i];
        count+=g->sessions.count && km_window_place_in(window,g->sessions.items[0]);
    }
    for(size_t i=0;i<km_server.sessions.count;++i) {
        const KmSession *session=km_server.sessions.items[i];
        count+=!session->group && km_window_place_in(window,session);
    }
    return km_printf("%u",count);
}
static char *linked_list(const View *v, bool only_current, bool count) {
    if(!v->place) return NULL;
    KmBuf out={0}; const KmList *places=&v->place->window->places; unsigned n=0;
    for(size_t i=0;i<places->count;++i) {
        const KmWinlink *place=places->items[i];
        if(only_current && !current(place)) continue;
        ++n; if(!count) list_add(&out,place->session->name);
    }
    return count?km_printf("%u",n):list_done(&out);
}
static char *window_linked_sessions_list(const View *v) { return linked_list(v,false,false); }
static char *window_active_sessions(const View *v) { return linked_list(v,true,true); }
static char *window_active_sessions_list(const View *v) { return linked_list(v,true,false); }
static char *viewers(const View *v, bool count) {
    if(!v->place) return NULL;
    KmBuf out={0}; unsigned n=0;
    for(size_t i=0;i<km_server.clients.count;++i) {
        const KmClient *client=km_server.clients.items[i];
        if(!client->session || !client->session->current || client->session->current->window!=v->place->window) continue;
        ++n; if(!count) list_add(&out,client->name);
    }
    return count?km_printf("%u",n):list_done(&out);
}
static char *window_active_clients(const View *v) { return viewers(v,true); }
static char *window_active_clients_list(const View *v) { return viewers(v,false); }

/* ---- Pane */
static char *pane_id(const View *v) { return v->pane?km_printf("%%%u",v->pane->id):NULL; }
static char *pane_index(const View *v) { return v->pane?km_printf("%d",km_window_pane_index(v->pane->window,v->pane)):NULL; }
static char *pane_format(const View *v) { return flag(v->given->pane!=NULL); }
static char *pane_active(const View *v) { return v->pane?flag(v->pane->window->active==v->pane):NULL; }
static bool last_pane(const KmPane *pane) { return pane->window->last.count && pane->window->last.items[0]==pane; }
static bool zoomed(const KmPane *pane) { return km_window_zoomed_pane(pane->window)==pane; }
static char *pane_last(const View *v) { return v->pane?flag(last_pane(v->pane)):NULL; }
static char *pane_zoomed_flag(const View *v) { return v->pane?flag(zoomed(v->pane)):NULL; }
static char *pane_modal_flag(const View *v) { return v->pane?flag(v->pane->window->modal==v->pane):NULL; }
static char *pane_flags(const View *v) {
    if(!v->pane) return NULL;
    KmBuf out={0};
    if(v->pane->window->active==v->pane) km_buf_add_byte(&out,'*');
    if(last_pane(v->pane)) km_buf_add_byte(&out,'-');
    if(zoomed(v->pane)) km_buf_add_byte(&out,'Z');
    if(v->pane->floating) km_buf_add_byte(&out,'F');
    if(v->pane->over_zoom) km_buf_add_byte(&out,'A');
    if(v->pane->window->modal==v->pane) km_buf_add_byte(&out,'O');
    return km_buf_take(&out);
}
static char *pane_marked(const View *v) { KmScope marked; return v->pane?flag(km_target_marked(&marked) && marked.pane==v->pane):NULL; }
static char *pane_marked_set(const View *v) { KmScope marked; return v->pane?flag(km_target_marked(&marked)):NULL; }
/* The border that takes a row of this pane. The floating variants are for floating panes only. */
static KmBorderStatus border_status(const KmPane *pane) {
    int64_t status=km_options_number(pane->floating?pane->options:pane->window->options,"pane-border-status");
    if(status>KM_BORDER_STATUS_BOTTOM) status=pane->floating?status-2:KM_BORDER_STATUS_OFF;
    return (KmBorderStatus)status;
}
static char *pane_at_top(const View *v) { return v->pane?flag(v->pane->y==(border_status(v->pane)==KM_BORDER_STATUS_TOP)):NULL; }
static char *pane_at_bottom(const View *v) {
    if(!v->pane) return NULL;
    int bottom=(int)v->pane->window->rows-(border_status(v->pane)==KM_BORDER_STATUS_BOTTOM);
    return flag(v->pane->y+(int)v->pane->rows==bottom);
}
static char *pane_at_left(const View *v) { return v->pane?flag(!v->pane->x):NULL; }
static char *pane_at_right(const View *v) { return v->pane?flag(v->pane->x+(int)v->pane->cols==(int)v->pane->window->cols):NULL; }
static char *pane_bottom(const View *v) { return v->pane?km_printf("%d",v->pane->y+(int)v->pane->rows-1):NULL; }
static char *pane_right(const View *v) { return v->pane?km_printf("%d",v->pane->x+(int)v->pane->cols-1):NULL; }
static char *pane_z(const View *v) { return v->pane?km_printf("%d",km_pane_level(v->pane)):NULL; }
/* The size without zoom. As in tmux a mode that hides the status on the border does not count while zoomed. */
static bool unzoomed_place(const KmPane *pane, KmPlace *out) { return km_layout_whole_place(pane->window->layout,pane->id,out); }
static char *pane_unzoomed_height(const View *v) {
    KmPlace place; if(!v->pane || !unzoomed_place(v->pane,&place)) return NULL;
    KmBorderStatus status=km_window_zoomed_pane(v->pane->window)?km_window_border_status(v->pane->window):km_pane_border_status(v->pane);
    return km_printf("%u",place.rows-(!place.floating && place.rows>1 && km_layout_whole_touches(v->pane->window->layout,v->pane->id,status)));
}
static char *pane_unzoomed_width(const View *v) {
    KmPlace place; if(!v->pane || !unzoomed_place(v->pane,&place)) return NULL;
    KmStyle style; int cols=(int)place.cols,bar;
    if(!v->pane->screen->saved_grid && !strcmp(km_options_choice(v->pane->window->options,"pane-scrollbars"),"on")) {
        km_options_style(v->pane->options,"pane-scrollbars-style",NULL,&style); bar=(style.width>0?style.width:1)+(style.pad>0?style.pad:0);
        cols=cols-bar<KM_PANE_MINIMUM?KM_PANE_MINIMUM:cols-bar;
    }
    return km_printf("%d",cols);
}
static char *pane_colour(const KmPane *pane, bool background) {
    if(!pane) return NULL;
    static const char *const names[]={"window-active-style","window-style"};
    KmScope scope={.pane=(KmPane *)(uintptr_t)pane}; int32_t colour=KM_COLOUR_DEFAULT;
    for(size_t i=pane->window->active==pane?0:1;i<KM_COUNT(names) && colour==KM_COLOUR_DEFAULT;++i) {
        KmStyle style; km_options_style(pane->options,names[i],&scope,&style);
        colour=background?style.cell.bg:style.cell.fg;
        int32_t own=background?pane->palette.bg:pane->palette.fg;
        if(colour==KM_COLOUR_DEFAULT && own!=KM_COLOUR_NONE) colour=own;
    }
    return km_strdup(km_colour_name(colour));
}
static char *pane_fg(const View *v) { return pane_colour(v->pane,false); }
static char *pane_bg(const View *v) { return pane_colour(v->pane,true); }
static char *pane_dead_signal(const View *v) {
    return v->pane && v->pane->dead && WIFSIGNALED(v->pane->exit_status)?km_printf("%d",WTERMSIG(v->pane->exit_status)):NULL;
}
static char *pane_dead_status(const View *v) {
    return v->pane && v->pane->dead && WIFEXITED(v->pane->exit_status)?km_printf("%d",WEXITSTATUS(v->pane->exit_status)):NULL;
}
static char *pane_pid(const View *v) { return v->pane && v->pane->io?km_printf("%ld",(long)v->pane->pid):NULL; }
static char *pane_pipe(const View *v) { return v->pane?flag(v->pane->pipe!=NULL):NULL; }
static char *pane_pipe_pid(const View *v) { return v->pane && v->pane->pipe?km_printf("%ld",(long)v->pane->pipe_pid):NULL; }
static char *pane_command_duration(const View *v) {
    if(!v->pane || !v->pane->command_start) return NULL;
    int64_t end=v->pane->command_running?km_time():v->pane->command_end;
    return km_printf("%lld",(long long)(end>v->pane->command_start?end-v->pane->command_start:0));
}
static char *pane_command_status(const View *v) { return v->pane && v->pane->command_status!=-1?km_printf("%d",v->pane->command_status):NULL; }
static char *pane_current_command(const View *v) {
    if(!v->pane || !v->pane->shell) return NULL;
    char *command=km_pane_current_command(v->pane);
    if(!command || !*command) { km_free(command); command=km_words_text(&v->pane->command); }
    if(!*command) { km_free(command); command=km_strdup(v->pane->shell); }
    char *name=km_window_name_from(command); km_free(command);
    return name;
}
static char *pane_current_path(const View *v) { return v->pane?km_pane_current_path(v->pane):NULL; }
static char *pane_start_command(const View *v) { return v->pane?km_words_text(&v->pane->command):NULL; }
static char *pane_start_command_list(const View *v) {
    if(!v->pane) return NULL;
    KmBuf out={0};
    for(size_t i=0;i<v->pane->command.count;++i) {
        km_buf_add_string(&out,i?" '":"'");
        for(const char *p=v->pane->command.items[i];*p;++p) if(*p=='\'') km_buf_add_string(&out,"'\\''"); else km_buf_add_byte(&out,(uint8_t)*p);
        km_buf_add_byte(&out,'\'');
    }
    return km_buf_take(&out);
}
static char *pane_start_path(const View *v) { return v->pane?km_strdup(v->pane->start_path?v->pane->start_path:""):NULL; }
static char *pane_search_string(const View *v) { return v->pane?km_strdup(v->pane->search?v->pane->search:""):NULL; }
static char *pane_synchronized(const View *v) { return v->pane?flag(km_options_number(v->pane->options,"synchronize-panes")):NULL; }
static char *pane_in_mode(const View *v) { return v->pane?km_printf("%zu",km_mode_depth(v->pane)):NULL; }
static char *pane_mode(const View *v) { return v->pane && v->pane->mode?km_strdup(v->pane->mode->name):NULL; }
static char *pane_tty(const View *v) { return v->pane?km_strdup(v->pane->tty):NULL; }

/* ---- The pane's screen. Most are about what the program draws, some about what is shown. */
static const KmScreen *own(const View *v) { return v->pane?v->pane->screen:NULL; }
static const KmScreen *shown(const View *v) { return v->pane?km_pane_shown(v->pane):NULL; }
static char *alternate_on(const View *v) { return own(v)?flag(own(v)->saved_grid!=NULL):NULL; }
static char *mouse_any_flag(const View *v) { return own(v)?flag(own(v)->mode&KM_MODES_MOUSE):NULL; }
static char *cursor_character(const View *v) {
    const KmScreen *s=own(v); KmCell cell;
    if(!s) return NULL;
    km_grid_get(s->grid,s->cx,km_grid_history(s->grid)+s->cy,&cell);
    return cell.flags&KM_CELL_PADDING?NULL:km_strndup(cell.text,cell.size);
}
static char *cursor_colour(const View *v) {
    if(!shown(v)) return NULL;
    int32_t colour=shown(v)->cursor_colour;
    if(colour==KM_COLOUR_NONE) { char *text=km_options_text(v->pane->options,"cursor-colour"); if(text) return text; }
    return km_strdup(km_colour_name(colour));
}
static char *cursor_shape(const View *v) {
    static const char *const names[]={"default","block","underline","bar"};
    return shown(v)?km_strdup(names[shown(v)->cursor_style]):NULL;
}
static char *pane_key_mode(const View *v) {
    if(!shown(v)) return NULL;
    uint32_t mode=shown(v)->mode;
    return km_strdup(mode&KM_MODE_KEYS_EXTENDED_2?"Ext 2":mode&KM_MODE_KEYS_EXTENDED?"Ext 1":"VT10x");
}
static char *pane_pb_state(const View *v) {
    static const char *const names[]={"hidden","normal","error","indeterminate","paused"};
    return own(v)?km_strdup(names[own(v)->progress]):NULL;
}
static char *pane_private_modes(const View *v) {
    static const struct { uint32_t mode; int number; } modes[]={
        {KM_MODE_KCURSOR,1},{KM_MODE_ORIGIN,6},{KM_MODE_WRAP,7},{KM_MODE_CURSOR_BLINKING,12},{KM_MODE_CURSOR,25},
        {KM_MODE_MOUSE_STANDARD,1000},{KM_MODE_MOUSE_BUTTON,1002},{KM_MODE_MOUSE_ALL,1003},{KM_MODE_FOCUSON,1004},
        {KM_MODE_MOUSE_UTF8,1005},{KM_MODE_MOUSE_SGR,1006},{KM_MODE_BRACKETPASTE,2004},{KM_MODE_SYNC,2026},{KM_MODE_THEME_UPDATES,2031}};
    if(!own(v)) return NULL;
    KmBuf out={0}; uint32_t mode=own(v)->mode;
    /* Blinking only counts if the program asked for it, not the cursor-style option. */
    if(!(mode&KM_MODE_CURSOR_BLINKING_SET)) mode&=~(uint32_t)KM_MODE_CURSOR_BLINKING;
    for(size_t i=0;i<KM_COUNT(modes);++i) if(mode&modes[i].mode) list_add_number(&out,modes[i].number);
    return km_buf_take(&out);
}
static char *pane_tabs(const View *v) {
    KmBuf out={0}; const KmScreen *s=own(v);
    for(unsigned i=0;s && s->tabs && i<s->cols;++i) if(s->tabs[i/64]>>(i%64)&1) list_add_number(&out,(int)i);
    return list_done(&out);
}
static char *history_size(const View *v) { return own(v)?km_printf("%u",km_grid_history(own(v)->grid)):NULL; }
static char *history_limit(const View *v) { return own(v)?km_printf("%u",km_grid_history_limit(own(v)->grid)):NULL; }
static char *history_added(const View *v) { return own(v)?km_printf("%u",km_grid_counters(own(v)->grid).added):NULL; }
static char *history_collected(const View *v) { return own(v)?km_printf("%u",km_grid_counters(own(v)->grid).collected):NULL; }
static char *history_generation(const View *v) { return own(v)?km_printf("%u",km_grid_counters(own(v)->grid).generation):NULL; }
static char *history_bytes(const View *v) { return own(v)?km_printf("%zu",km_grid_bytes(own(v)->grid)):NULL; }
/* Lines, their bytes, cells, their bytes, larger cells, their bytes. kmux has no second kind of cell, and
 * counts all memory with the cells. */
static char *history_all_bytes(const View *v) {
    if(!own(v)) return NULL;
    const KmGrid *grid=own(v)->grid; unsigned lines=km_grid_history(grid)+km_grid_rows(grid),cells=0;
    for(unsigned i=0;i<lines;++i) cells+=km_grid_line_cells(grid,i);
    return km_printf("%u,0,%u,%zu,0,0",lines,cells,km_grid_bytes(grid));
}

/* What the last command wrote, or has written so far, from the marks of its shell (OSC 133): from the cell start to the one
 * before end. Rows count from the oldest line. cut: the start is no longer there. False if there is no such text. */
typedef struct { unsigned row,col; } Cell;
static unsigned line_after(const KmGrid *grid, unsigned row, unsigned last) {
    while(row<last && km_grid_line_flags(grid,row)&KM_LINE_WRAPPED) ++row;
    return row<last?row+1:last;
}
static bool command_output(const KmPane *pane, Cell *start, Cell *end, bool *cut) {
    enum { STOPS=KM_LINE_PROMPT|KM_LINE_SECOND_PROMPT|KM_LINE_OUTPUT_END };
    const KmScreen *s=pane->screen; const KmGrid *grid=s->grid; unsigned row=km_grid_history(grid)+s->cy;
    if(s->saved_grid || (!pane->command_running && !pane->command_end)) return false;
    *cut=false; *start=(Cell){0}; *end=(Cell){row,s->cx};
    if(!pane->command_running) {
        enum { ENDS=KM_LINE_OUTPUT_END|KM_LINE_OUTPUT_ABOVE, STARTS=KM_LINE_OUTPUT|KM_LINE_OUTPUT_BELOW };
        while(!(km_grid_line_flags(grid,row)&(ENDS|STARTS))) if(!row--) return false;
        KmLineMarks m=km_grid_line_marks(grid,row); unsigned flags=km_grid_line_flags(grid,row);
        /* A prompt that starts in the same line takes the place of the other marks. */
        if(flags&KM_LINE_OUTPUT_ABOVE) *end=(Cell){line_after(grid,row,end->row),0};
        else if(flags&KM_LINE_OUTPUT_END) *end=(Cell){row,m.output_end?m.output_end:m.prompt};
        /* A resize lost the end, as it does if text of the command wrapped into that line. Then this ends at the cursor, and
         * not with what an earlier command wrote. */
        row=end->row;
    }
    for(;;--row) {
        unsigned flags=km_grid_line_flags(grid,row);
        if(row<end->row && flags&KM_LINE_OUTPUT_BELOW) { *start=(Cell){line_after(grid,row,end->row),0}; break; }
        if(flags&KM_LINE_OUTPUT) {
            unsigned col=km_grid_line_marks(grid,row).output;
            if(row<end->row || col<=end->col) { *start=(Cell){row,col}; break; }
        }
        /* A program that clears the first line of its output takes the mark away. Then the output starts after the prompt. */
        if(row<end->row && flags&STOPS) { *start=(Cell){line_after(grid,row,end->row),0}; break; }
        /* The same if the prompt has no mark: it is what follows the output of the command before. */
        unsigned prompt=flags&KM_LINE_OUTPUT_ABOVE?line_after(grid,row,end->row):end->row;
        if(prompt<end->row) { *start=(Cell){line_after(grid,prompt,end->row),0}; break; }
        if(!row) { *cut=true; break; }
    }
    return start->row<end->row || (start->row==end->row && start->col<end->col);
}
/* As capture-pane takes them for -S and -E. */
static char *output_cell(const KmPane *pane, Cell cell) {
    int row=(int)cell.row-(int)km_grid_history(pane->screen->grid);
    return cell.col?km_printf("%d.%u",row,cell.col):km_printf("%d",row);
}
static char *pane_command_output_start(const View *v) {
    Cell start,end; bool cut;
    if(!v->pane || !command_output(v->pane,&start,&end,&cut)) return NULL;
    return cut?km_strdup("-"):output_cell(v->pane,start);
}
static char *pane_command_output_end(const View *v) {
    Cell start,end; bool cut;
    if(!v->pane || !command_output(v->pane,&start,&end,&cut)) return NULL;
    if(!end.col) --end.row; /* all of the line before */
    return output_cell(v->pane,end);
}

/* ---- The table. Plain members need no function. */
typedef enum { CALL, BOOL, UNSIGNED, INT, U64, I64, STRING, TIME, FLAG, MODE } Kind;
typedef enum { NOTHING, CLIENT, SESSION, WINDOW, PANE, OWN, SHOWN } Owner;
typedef struct { const char *name; Kind kind; Owner owner; size_t offset; uint32_t mask; char *(*call)(const View *); } Variable;
#define C(name) {#name,CALL,NOTHING,0,0,name}
#define CALLED(text,function) {text,CALL,NOTHING,0,0,function}
#define SECONDS(name) {#name,TIME,NOTHING,0,0,name}
#define M(text,kind,owner,type,member) {text,kind,owner,offsetof(type,member),0,NULL}
#define F(text,bit) {text,FLAG,CLIENT,offsetof(KmClient,flags),bit,NULL}
#define S(text,owner,bit) {text,MODE,owner,offsetof(KmScreen,mode),bit,NULL}
static const Variable variables[]={
    C(active_window_index), C(alternate_on),
    M("alternate_saved_x",UNSIGNED,OWN,KmScreen,saved_cx), M("alternate_saved_y",UNSIGNED,OWN,KmScreen,saved_cy),
    S("bracket_paste_flag",SHOWN,KM_MODE_BRACKETPASTE),
    SECONDS(buffer_created), C(buffer_full), C(buffer_mode_format), C(buffer_name), C(buffer_sample), C(buffer_size),
    M("client_activity",TIME,CLIENT,KmClient,activity_time), C(client_cell_height), C(client_cell_width), C(client_colours),
    F("client_control_mode",KM_CLIENT_CONTROL), M("client_created",TIME,CLIENT,KmClient,created),
    M("client_discarded",U64,CLIENT,KmClient,discarded), C(client_flags), C(client_height), C(client_key_table),
    C(client_last_session), C(client_mode_format), M("client_name",STRING,CLIENT,KmClient,name),
    M("client_pid",INT,CLIENT,KmClient,pid), C(client_prefix), F("client_readonly",KM_CLIENT_READONLY), C(client_session),
    CALLED("client_termfeatures",client_features), M("client_termname",STRING,CLIENT,KmClient,term),
    CALLED("client_termtype",client_type), C(client_theme), M("client_tty",STRING,CLIENT,KmClient,ttyname), C(client_uid),
    C(client_user), F("client_utf8",KM_CLIENT_UTF8), M("client_width",UNSIGNED,CLIENT,KmClient,cols),
    M("client_written",U64,CLIENT,KmClient,written), C(config_files),
    S("cursor_blinking",SHOWN,KM_MODE_CURSOR_BLINKING), C(cursor_character), C(cursor_colour), S("cursor_flag",OWN,KM_MODE_CURSOR),
    C(cursor_shape), S("cursor_very_visible",SHOWN,KM_MODE_CURSOR_VERY_VISIBLE), M("cursor_x",UNSIGNED,OWN,KmScreen,cx),
    M("cursor_y",UNSIGNED,OWN,KmScreen,cy),
    C(history_added), C(history_all_bytes), C(history_bytes), C(history_collected), C(history_generation), C(history_limit), C(history_size), C(host), C(host_short),
    S("insert_flag",OWN,KM_MODE_INSERT), S("keypad_cursor_flag",OWN,KM_MODE_KCURSOR), S("keypad_flag",OWN,KM_MODE_KKEYPAD), C(kmux_version),
    C(last_window_index), S("mouse_all_flag",OWN,KM_MODE_MOUSE_ALL), C(mouse_any_flag), S("mouse_button_flag",OWN,KM_MODE_MOUSE_BUTTON),
    S("mouse_sgr_flag",OWN,KM_MODE_MOUSE_SGR), S("mouse_standard_flag",OWN,KM_MODE_MOUSE_STANDARD),
    S("mouse_utf8_flag",OWN,KM_MODE_MOUSE_UTF8), C(next_session_id), S("origin_flag",OWN,KM_MODE_ORIGIN),
    C(pane_active), C(pane_at_bottom), C(pane_at_left), C(pane_at_right), C(pane_at_top), C(pane_bg), C(pane_bottom),
    M("pane_command_count",UNSIGNED,PANE,KmPane,command_count), C(pane_command_duration), M("pane_command_end_time",TIME,PANE,KmPane,command_end),
    C(pane_command_output_end), C(pane_command_output_start),
    M("pane_command_running",BOOL,PANE,KmPane,command_running), M("pane_command_start_time",TIME,PANE,KmPane,command_start),
    C(pane_command_status), C(pane_current_command), C(pane_current_path), M("pane_dead",BOOL,PANE,KmPane,dead),
    C(pane_dead_signal), C(pane_dead_status), M("pane_dead_time",TIME,PANE,KmPane,dead_time), C(pane_fg), C(pane_flags),
    M("pane_floating_flag",BOOL,PANE,KmPane,floating), C(pane_format), M("pane_height",UNSIGNED,PANE,KmPane,rows), C(pane_id),
    C(pane_in_mode), C(pane_index), M("pane_input_off",BOOL,PANE,KmPane,input_off), C(pane_key_mode), C(pane_last),
    M("pane_last_output_time",TIME,PANE,KmPane,output_time), M("pane_last_prompt_time",TIME,PANE,KmPane,prompt_time),
    M("pane_left",INT,PANE,KmPane,x), C(pane_marked), C(pane_marked_set), C(pane_modal_flag),
    C(pane_mode), M("pane_output_generation",U64,PANE,KmPane,output_count), M("pane_path",STRING,OWN,KmScreen,path),
    M("pane_pb_progress",UNSIGNED,OWN,KmScreen,progress_value), C(pane_pb_state), C(pane_pid), C(pane_pipe), C(pane_pipe_pid),
    C(pane_private_modes), C(pane_right), C(pane_search_string), C(pane_start_command), C(pane_start_command_list),
    C(pane_start_path), C(pane_synchronized), C(pane_tabs), M("pane_title",STRING,OWN,KmScreen,title), M("pane_top",INT,PANE,KmPane,y),
    C(pane_tty), M("pane_unseen_changes",BOOL,PANE,KmPane,unseen), C(pane_unzoomed_height), C(pane_unzoomed_width),
    M("pane_width",UNSIGNED,PANE,KmPane,cols), M("pane_x",INT,PANE,KmPane,x), M("pane_y",INT,PANE,KmPane,y), C(pane_z),
    C(pane_zoomed_flag), CALLED("pid",process),
    M("scroll_region_lower",UNSIGNED,OWN,KmScreen,bottom), M("scroll_region_upper",UNSIGNED,OWN,KmScreen,top), C(server_sessions),
    C(session_active), M("session_activity",TIME,SESSION,KmSession,activity_time), C(session_activity_flag), C(session_alert),
    C(session_alerts), M("session_attached",UNSIGNED,SESSION,KmSession,attached), C(session_attached_list), C(session_bell_flag),
    M("session_created",TIME,SESSION,KmSession,created), C(session_format), C(session_group), C(session_group_attached),
    C(session_group_attached_list), C(session_group_list), CALLED("session_group_many_attached",session_group_many),
    C(session_group_size), C(session_grouped), C(session_id), M("session_last_attached",TIME,SESSION,KmSession,attached_time),
    C(session_many_attached), C(session_marked), M("session_name",STRING,SESSION,KmSession,name), M("session_path",STRING,SESSION,KmSession,cwd),
    C(session_silence_flag), C(session_stack), C(session_windows), CALLED("sixel_support",sixel), C(socket_path), SECONDS(start_time),
    S("synchronized_output_flag",OWN,KM_MODE_SYNC), C(tree_mode_format), CALLED("uid",user_id), C(user), C(version),
    C(window_active), C(window_active_clients), C(window_active_clients_list), C(window_active_sessions),
    C(window_active_sessions_list), M("window_activity",TIME,WINDOW,KmWindow,activity_time), C(window_activity_flag),
    C(window_bell_flag), C(window_bigger), M("window_cell_height",UNSIGNED,WINDOW,KmWindow,cell_height),
    M("window_cell_width",UNSIGNED,WINDOW,KmWindow,cell_width), C(window_end_flag), C(window_flags), C(window_format),
    M("window_height",UNSIGNED,WINDOW,KmWindow,rows), C(window_id), C(window_index), C(window_last_flag), C(window_layout),
    C(window_linked), C(window_linked_sessions), C(window_linked_sessions_list), C(window_manual_height), C(window_manual_width),
    C(window_marked_flag), C(window_modal_pane), M("window_name",STRING,WINDOW,KmWindow,name), C(window_offset_x), C(window_offset_y),
    C(window_panes), C(window_raw_flags), C(window_silence_flag), C(window_stack_index), C(window_start_flag),
    C(window_visible_layout), M("window_width",UNSIGNED,WINDOW,KmWindow,cols), C(window_zoomed_flag), S("wrap_flag",OWN,KM_MODE_WRAP),
};
static const void *owner_of(const View *v, Owner owner) {
    switch(owner) {
        case CLIENT: return v->client;
        case SESSION: return v->session;
        case WINDOW: return v->window;
        case PANE: return v->pane;
        case OWN: return own(v);
        case SHOWN: return shown(v);
        case NOTHING: break;
    }
    return NULL;
}
static char *value_of(const Variable *variable, const View *v) {
    if(variable->call) return variable->call(v);
    const uint8_t *base=owner_of(v,variable->owner);
    if(!base) return NULL;
    const void *at=base+variable->offset;
    switch(variable->kind) {
        case BOOL: return flag(*(const bool *)at);
        case UNSIGNED: return km_printf("%u",*(const unsigned *)at);
        case INT: return km_printf("%d",*(const int *)at);
        case U64: return km_printf("%llu",(unsigned long long)*(const uint64_t *)at);
        case I64: return km_printf("%lld",(long long)*(const int64_t *)at);
        case TIME: return *(const int64_t *)at?km_printf("%lld",(long long)*(const int64_t *)at):NULL;
        case STRING: return text_of(*(char *const *)at);
        case FLAG: return flag(*(const unsigned *)at&variable->mask);
        case MODE: return flag(*(const uint32_t *)at&variable->mask);
        case CALL: break;
    }
    return NULL;
}

/* ---- Variables that only exist inside a loop */
static char *neighbour(const char *name) {
    const KmWinlink *place;
    if(!strcmp(name,"window_after_active")) return flag(around.previous && current(around.previous));
    if(!strcmp(name,"window_before_active")) return flag(around.next && current(around.next));
    if(!strncmp(name,"next_",5)) place=around.next; else if(!strncmp(name,"prev_",5)) place=around.previous; else return NULL;
    if(!place) return NULL;
    name+=5;
    if(!strcmp(name,"window_index")) return km_printf("%d",place->index);
    if(!strcmp(name,"window_active")) return flag(current(place));
    const KmOption *option=*name=='@'?km_options_get_only(place->window->options,name):NULL;
    return option?km_option_text(option,NULL,true):NULL;
}
/* A mode adds its variables to a format, so ask one that has nothing else. The name must be exactly one of them: it
   can also be a whole expression, as a condition is looked up as a name first. */
static char *mode_variable(KmPane *pane, const char *name) {
    static bool busy;
    if(busy || !pane || !pane->mode || !pane->mode->formats) return NULL;
    KmFormat *format=km_format_new(NULL); char *value=NULL;
    km_format_only(format,name); busy=true; pane->mode->formats(pane,format);
    const char *found=km_format_added(format,name); busy=false; /* the name can be the text of a whole condition */
    if(found && *found) value=km_strdup(found);
    km_format_free(format);
    return value;
}
static char *variable(const KmScope *scope, const char *name, bool *is_time) {
    size_t low=0,high=KM_COUNT(variables); View v=view_of(scope);
    *is_time=false;
    while(low<high) {
        size_t middle=(low+high)/2; int order=strcmp(name,variables[middle].name);
        if(!order) { *is_time=variables[middle].kind==TIME; return value_of(&variables[middle],&v); }
        if(order<0) high=middle; else low=middle+1;
    }
    char *value=around.place && around.place==scope->winlink && !scope->pane?neighbour(name):NULL;
    return value?value:mode_variable(v.pane,name);
}

void km_variables_each(const KmScope *scope, void (*each)(void *, const char *, const char *), void *data) {
    View v=view_of(scope);
    for(size_t i=0;i<KM_COUNT(variables);++i) { char *value=value_of(&variables[i],&v); if(value) each(data,variables[i].name,value); km_free(value); }
}
static bool known(const char *name) {
    if(!strncmp(name,"mouse_",6)) return false; /* km_variables_add_mouse() may have added it */
    for(size_t low=0,high=KM_COUNT(variables);low<high;) {
        size_t middle=(low+high)/2; int order=strcmp(name,variables[middle].name);
        if(!order) return true;
        if(order<0) high=middle; else low=middle+1;
    }
    return false;
}

/* ---- Options and environment */
static KmOptions *options(const KmScope *scope, char kind) {
    View v=view_of(scope);
    switch(kind) {
        case 'v': return km_server.options;
        case 'S': return km_server.session_options;
        case 'W': return km_server.window_options;
        case 's': return v.session?v.session->options:NULL;
        case 'w': return v.window?v.window->options:NULL;
        case 'p': return v.pane?v.pane->options:NULL;
    }
    return NULL;
}
static KmEnviron *environment(const KmScope *scope, char kind) {
    View v=view_of(scope);
    return kind=='g'?km_server.environ:kind=='c'?v.client?v.client->environ:NULL:v.session?v.session->environ:NULL;
}

/* ---- Loops */
typedef void Each(void *, const KmScope *, bool);
static bool has(const char *flags, char letter) { return flags && strchr(flags,letter); }
static KmSort loop_order(char kind, const char *flags) {
    KmSort sort={.reversed=has(flags,'r')};
    if(kind=='P') sort.order=has(flags,'i')?KM_SORT_INDEX:has(flags,'z')?KM_SORT_Z:KM_SORT_CREATION;
    else sort.order=has(flags,'i') || !(has(flags,'n') || has(flags,'t'))?(kind=='S'?KM_SORT_INDEX:KM_SORT_ORDER):
                    has(flags,'n')?KM_SORT_NAME:KM_SORT_ACTIVITY;
    return sort;
}
static void loop(const KmScope *scope, char kind, const char *flags, Each *each, void *data) {
    View v=view_of(scope); KmSort sort=loop_order(kind,flags); KmList list={0};
    Around before=around; around=(Around){0};
    if(kind=='S') list=km_sorted_sessions(&sort);
    else if(kind=='W' && v.session) list=km_sorted_places(v.session,&sort);
    else if(kind=='P' && v.window) list=km_sorted_panes(NULL,v.window,&sort);
    else if(kind=='L') list=km_sorted_clients(&sort);
    for(size_t i=0;i<list.count;++i) {
        KmScope item={.client=v.client,.session=v.session,.winlink=v.place,.pane=v.pane}; bool active=false;
        if(kind=='S') {
            item=(KmScope){.client=v.client,.session=list.items[i]};
            active=v.client && v.client->session==item.session;
        } else if(kind=='W') {
            item.winlink=list.items[i]; item.pane=NULL; active=current(item.winlink);
            around.place=item.winlink; around.previous=i?list.items[i-1]:NULL; around.next=i+1<list.count?list.items[i+1]:NULL;
        } else if(kind=='P') { item.pane=list.items[i]; active=v.window->active==item.pane; }
        else item.client=list.items[i];
        each(data,&item,active);
    }
    km_list_free(&list);
    around=before;
}
static bool name_exists(const KmScope *scope, char kind, const char *name) {
    if(kind=='s') return km_session_find(name)!=NULL;
    View v=view_of(scope);
    for(size_t i=0;v.session && i<v.session->places.count;++i)
        if(!strcmp(((KmWinlink *)v.session->places.items[i])->window->name,name)) return true;
    return false;
}

/* ---- Text on the screen */
static unsigned search(const KmScope *scope, const char *pattern, bool regex, bool ignore) {
    View v=view_of(scope); const KmScreen *s=own(&v); regex_t compiled; unsigned found=0;
    if(!s || (regex && regcomp(&compiled,pattern,REG_EXTENDED|(ignore?REG_ICASE:0)))) return 0;
    char *glob=km_printf("*%s*",pattern);
    for(unsigned y=0;y<s->rows && !found;++y) {
        char *line=km_grid_text(s->grid,s->links,0,km_grid_history(s->grid)+y,s->cols,0,NULL); size_t length=strlen(line);
        while(length && isspace((uint8_t)line[length-1])) line[--length]=0;
        if(regex?!regexec(&compiled,line,0,NULL,0):!fnmatch(glob,line,ignore?FNM_CASEFOLD:0)) found=y+1;
        km_free(line);
    }
    km_free(glob);
    if(regex) regfree(&compiled);
    return found;
}

/* ---- The client's terminal */
static bool attached(const KmScope *scope) { return scope->client && scope->client->tty; }
static bool terminal(const KmScope *scope, char kind, const char *name) {
    const KmClient *client=scope->client; size_t length=strlen(name); bool found=false;
    if(!attached(scope) || !length) return false;
    if(kind=='c') {
        for(size_t i=0;i<client->capabilities.count && !found;++i) {
            const char *item=client->capabilities.items[i]; found=!strncmp(item,name,length) && (!item[length] || item[length]=='=');
        }
        return found;
    }
    char *features=km_tty_feature_names(client->tty);
    for(const char *p=features;p && *p && !found;) {
        size_t n=strcspn(p,","); found=n==length && !strncmp(p,name,n); p+=n; p+=*p==',';
    }
    km_free(features);
    return found;
}
bool km_mouse_position(const KmPane *pane, const KmMouse *mouse, bool last, unsigned *x, unsigned *y) {
    unsigned px=(last?mouse->last_x:mouse->x)+mouse->offset_x,py=(last?mouse->last_y:mouse->y)+mouse->offset_y;
    if(!mouse->status_at && py>=mouse->status_lines) py-=mouse->status_lines;
    if((int)px<pane->x || (int)px>=pane->x+(int)pane->cols || (int)py<pane->y || (int)py>=pane->y+(int)pane->rows) return false;
    *x=(unsigned)((int)px-pane->x); *y=(unsigned)((int)py-pane->y);
    return true;
}
static bool separator(const char *separators, const KmCell *cell) {
    if(cell->flags&KM_CELL_TAB || (cell->size==1 && *cell->text==' ')) return true;
    KmCell other;
    for(size_t left=strlen(separators),used;left && (used=km_utf8_next(separators,left,&other))>0;separators+=used,left-=used)
        if(other.size==cell->size && !memcmp(other.text,cell->text,cell->size)) return true;
    return false;
}
char *km_grid_word_at(const KmGrid *grid, unsigned x, unsigned row) {
    const char *separators=km_options_string(km_server.session_options,"word-separators");
    unsigned rows=km_grid_history(grid)+km_grid_rows(grid); KmCell cell; KmBuf out={0}; bool before=false;
    /* Back to the separator before the word, over wrapped lines. */
    for(;;) {
        km_grid_get(grid,x,row,&cell);
        if(!(cell.flags&KM_CELL_PADDING) && separator(separators,&cell)) { before=true; break; }
        if(x) { --x; continue; }
        if(!row || !(km_grid_line_flags(grid,row-1)&KM_LINE_WRAPPED)) break;
        x=km_grid_line_length(grid,--row);
        if(!x) break;
        --x;
    }
    for(;;before=true) {
        if(before) {
            unsigned end=km_grid_line_length(grid,row);
            if(end && x+1<end) ++x;
            else if(x+1==end || !end) {
                if(row+1>=rows || !(km_grid_line_flags(grid,row)&KM_LINE_WRAPPED)) break;
                ++row; x=0;
            } else break;
        }
        km_grid_get(grid,x,row,&cell);
        if(cell.flags&KM_CELL_PADDING) continue;
        if(separator(separators,&cell)) break;
        km_buf_add(&out,cell.text,cell.size);
    }
    return list_done(&out);
}
char *km_grid_line_at(const KmGrid *grid, unsigned row) {
    KmBuf out={0}; KmCell cell;
    for(unsigned x=0,end=km_grid_line_length(grid,row);x<end;++x) {
        km_grid_get(grid,x,row,&cell);
        if(cell.flags&KM_CELL_PADDING) continue;
        if(cell.flags&KM_CELL_TAB) km_buf_add_byte(&out,'\t'); else km_buf_add(&out,cell.text,cell.size);
    }
    return list_done(&out);
}
char *km_link_at(const KmScreen *screen, unsigned x, unsigned row) {
    KmCell cell; const char *address=NULL;
    for(;;--x) { km_grid_get(screen->grid,x,row,&cell); if(!(cell.flags&KM_CELL_PADDING)) break; if(!x) return NULL; }
    if(!cell.link || !screen->links || !km_links_get(screen->links,cell.link,&address,NULL,NULL)) return NULL;
    return text_of(address);
}
static void add_text(KmFormat *format, const char *name, char *value) { if(value) km_format_add(format,name,"%s",value); km_free(value); }
/* A place on the status line, if the mouse is there. */
static bool on_status(const KmMouse *mouse, unsigned *line) {
    if(!mouse->status_at && mouse->y<mouse->status_lines) { *line=mouse->y; return true; }
    if(mouse->status_at>0 && mouse->y>=(unsigned)mouse->status_at) { *line=mouse->y-(unsigned)mouse->status_at; return true; }
    return false;
}
void km_variables_add_mouse(KmFormat *format, const KmMouse *mouse, const KmClient *client) {
    KmScope at; unsigned x,y;
    if(!mouse->valid) return;
    bool pane=km_target_from_mouse(mouse,true,&at),inside=pane && km_mouse_position(at.pane,mouse,false,&x,&y);
    if(pane) km_format_add(format,"mouse_pane","%%%u",at.pane->id);
    if(inside) {
        km_format_add(format,"mouse_x","%u",x); km_format_add(format,"mouse_y","%u",y);
        if(!at.pane->mode) {
            const KmScreen *screen=at.pane->screen; unsigned row=km_grid_history(screen->grid)+y;
            add_text(format,"mouse_word",km_grid_word_at(screen->grid,x,row));
            add_text(format,"mouse_line",km_grid_line_at(screen->grid,row));
            add_text(format,"mouse_hyperlink",km_link_at(screen,x,row));
        } else if(km_copy_screen(at.pane)) {
            add_text(format,"mouse_word",km_copy_word_at(at.pane,x,y));
            add_text(format,"mouse_line",km_copy_line_at(at.pane,y));
            add_text(format,"mouse_hyperlink",km_link_at(km_copy_screen(at.pane),x,y));
        }
    }
    if(!client || !client->tty || !on_status(mouse,&y)) return;
    if(!inside) { km_format_add(format,"mouse_x","%u",mouse->x); km_format_add(format,"mouse_y","%u",y); }
    km_format_add(format,"mouse_status_line","%u",y);
    const KmStyleRange *range=y<KM_COUNT(client->status_ranges)?km_style_range_at(&client->status_ranges[y],mouse->x):NULL;
    static const char *const names[]={NULL,"left","right","pane","window","session",NULL,"control"};
    const char *name=!range?NULL:range->type==KM_RANGE_USER?range->string:names[range->type];
    if(name) km_format_add(format,"mouse_status_range","%s",name);
}

static int32_t client_colour(const KmScope *scope, int32_t c) {
    KmClient *client=scope->client; const KmTty *t=client?client->tty:NULL; unsigned count=t?km_tty_colours(t):1u<<24;
    if(c&KM_COLOUR_THEME) {
        int32_t theme[KM_THEME_COLOURS]; unsigned n=(unsigned)c&0xff; if(client) km_client_theme_colours(client,theme);
        c=client && n<KM_THEME_COLOURS?theme[n]:km_colour_theme_terminal(n);
    }
    if(c!=KM_COLOUR_NONE && c&KM_COLOUR_RGB && count<1u<<24) c=km_colour_find_rgb((uint8_t)(c>>16),(uint8_t)(c>>8),(uint8_t)c);
    if(c!=KM_COLOUR_NONE && c&KM_COLOUR_256 && count<256) { c=km_colour_256_to_16(c); if(c>7) c+=82; }
    return c;
}
void km_variables_init(void) {
    static const KmFormatHost host_functions={.variable=variable,.known=known,.options=options,.environment=environment,.loop=loop,
        .job=km_format_job,.animate=km_status_animate,.name_exists=name_exists,.search=search,.terminal=terminal,.attached=attached,.client_colour=client_colour};
    km_format_host(&host_functions);
}
