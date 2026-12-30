/* SPDX-License-Identifier: MIT */
/* The clipboard (OSC 52) and questions about colours, between programs in panes and the clients' terminals. */
#define _GNU_SOURCE
#include "buffers.h"
#include "model.h"
#include <string.h>

void km_pane_clipboard(KmPane *p, const char *targets, const void *bytes, size_t n) {
    if(strcmp(km_options_choice(km_server.options,"set-clipboard"),"on")) return;
    km_buffers_add(NULL,bytes,n); km_notify("pane-set-clipboard",NULL,p->window,p,NULL);
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i];
        if(c->tty && c->session && c->session->current && c->session->current->window==p->window) km_tty_clipboard(c->tty,targets,bytes,n);
    }
}

/* What the server does not know is asked from the terminal that was used last and can show the pane. */
static KmClient *ask_whom(const KmPane *p) {
    KmClient *best=NULL;
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i];
        if(!c->started || !c->session || !km_window_place_in(p->window,c->session)) continue;
        if(!best || c->activity_point>best->activity_point) best=c;
    }
    return best;
}
static void remember(KmClient *c, const KmPane *p, bool clipboard, unsigned index) {
    enum { MOST=64 };
    if(c->asked_count==MOST) memmove(c->asked,c->asked+1,--c->asked_count*sizeof(*c->asked));
    c->asked=km_realloc(c->asked,c->asked_count+1,sizeof(*c->asked));
    c->asked[c->asked_count++]=(KmAsked){.pane=p->id,.clipboard=clipboard,.index=index};
}
/* The pane whose question this answers. Terminals answer in order, so older questions will get no answer. */
static KmPane *who_asked(KmClient *c, bool clipboard, unsigned index) {
    for(size_t i=0;i<c->asked_count;++i) {
        KmAsked a=c->asked[i]; if(a.clipboard!=clipboard || (!clipboard && a.index!=index)) continue;
        c->asked_count-=i+1; memmove(c->asked,c->asked+i+1,c->asked_count*sizeof(*c->asked)); return km_pane_by_id(a.pane);
    }
    c->asked_count=0; return NULL;
}
void km_client_forget_questions(KmClient *c) {
    for(size_t i=0;i<c->asked_count;++i) { KmPane *p=km_pane_by_id(c->asked[i].pane); if(p) km_vt_cancel_waiting(p->vt); }
    km_free(c->asked); c->asked=NULL; c->asked_count=0;
}
void km_pane_clipboard_query(KmPane *p, const char *targets, bool bel) {
    const char *from=km_options_choice(km_server.options,"get-clipboard");
    if(!strcmp(from,"off")) return;
    if(!strcmp(from,"buffer")) {
        const KmBuffer *top=km_buffers_top(); if(top) km_vt_send_clipboard(p->vt,*targets,top->data,top->size,bel);
        return;
    }
    KmClient *c=ask_whom(p); if(!c) return;
    remember(c,p,true,0); km_vt_wait_clipboard(p->vt,bel); km_tty_ask_clipboard(c->tty); km_client_flush(c);
}
void km_client_clipboard(KmClient *c, char target, const void *bytes, size_t n) {
    const char *from=km_options_choice(km_server.options,"get-clipboard"); KmPane *p=who_asked(c,true,0);
    if(!p) { km_buffers_add(NULL,bytes,n); return; } /* refresh-client -l */
    if(!strcmp(from,"off") || !strcmp(from,"buffer")) { km_vt_cancel_waiting(p->vt); return; } /* no longer allowed */
    if(!strcmp(from,"both")) km_buffers_add(NULL,bytes,n);
    km_vt_answer_clipboard(p->vt,target,bytes,n);
}
void km_client_palette(KmClient *c, unsigned index, int32_t colour) {
    KmPane *p=who_asked(c,false,index); if(p) km_vt_answer_palette(p->vt,index,colour);
}
bool km_pane_answer(KmPane *p, const char *what, unsigned index, bool bel) {
    const KmClient *from=NULL;
    for(size_t i=0;i<km_server.clients.count && !from;++i) {
        const KmClient *c=km_server.clients.items[i];
        if(c->session && c->session->current && c->session->current->window==p->window) from=c;
    }
    if(!strcmp(what,"theme")) {
        p->theme=km_pane_theme(p); p->style_changed=false; if(p->theme==KM_THEME_UNKNOWN) return false;
        km_vt_send_theme(p->vt,p->theme==KM_THEME_LIGHT); return true;
    }
    if(!strcmp(what,"palette")) {
        KmClient *c=ask_whom(p); if(!c) return false;
        remember(c,p,false,index); km_vt_wait_palette(p->vt,index,bel); km_tty_ask_palette(c->tty,index); km_client_flush(c); return true;
    }
    int32_t colour=KM_COLOUR_NONE;
    if(!strcmp(what,"fg")) { colour=p->control_fg; if(colour==KM_COLOUR_NONE) { colour=km_pane_style(p).fg; if(km_colour_is_default(colour) && from) colour=from->fg; } }
    else if(!strcmp(what,"bg")) { colour=km_pane_background(p); }
    else if(!strcmp(what,"cursor")) colour=p->screen->cursor_colour;
    if(colour==KM_COLOUR_NONE || km_colour_is_default(colour)) return false;
    km_vt_send_colour(p->vt,what,index,colour,bel); return true;
}
