/* SPDX-License-Identifier: MIT */
#include "mode.h"
#include "control.h"
#include "events.h"
#include "queue.h"
#include <string.h>

/* Modes below the top one, for example copy mode under choose-tree. */
typedef struct KmModeSaved { struct KmModeSaved *below; const KmMode *mode; void *data; KmScreen *screen; bool kills; } Saved;

/* before and now: names of modes, or NULL for none */
static void tell(const char *event, KmPane *p, const char *before, const char *now, bool entered) {
    KmScope scope; if(!km_target_from_pane(p,&scope)) scope=(KmScope){0};
    km_control_event(event,NULL,p->window,p,NULL);
    KmFormat *values=km_format_new(&scope);
    km_event_describe(values,NULL,p->window,-1,p,NULL);
    if(now) km_format_add(values,"hook_current_mode","%s",now);
    if(before) km_format_add(values,"hook_previous_mode","%s",before);
    km_format_add(values,"hook_mode_entered","%d",entered);
    km_event_fire(event,&scope,values); km_format_free(values);
}
static void changed(KmPane *p, const char *before, bool entered) {
    const char *now=p->mode?p->mode->name:NULL;
    tell(entered?"pane-mode-entered":"pane-mode-exited",p,before,now,entered);
    tell("pane-mode-changed",p,before,now,entered);
}

bool km_mode_open(KmPane *p, const KmMode *mode, KmItem *item, const KmScope *target, KmArgs *args) {
    if(p->mode==mode) return false;
    const char *before=p->mode?p->mode->name:NULL;
    Saved *below=NULL,*previous=NULL;
    for(Saved *s=p->mode_below;s;previous=s,s=s->below) if(s->mode==mode) { below=s; break; }
    if(p->mode) {
        Saved *s=km_alloc(sizeof(*s)); *s=(Saved){p->mode_below,p->mode,p->mode_data,p->mode_screen,p->mode_kills}; p->mode_below=s;
        if(below && !previous) previous=s;
    }
    if(below) { /* open further down: bring it to the top */
        previous->below=below->below;
        p->mode=below->mode; p->mode_data=below->data; p->mode_screen=below->screen; km_free(below);
        if(mode->resize) mode->resize(p,p->cols,p->rows);
    } else {
        p->mode=mode; p->mode_data=NULL; p->mode_screen=NULL;
        p->mode_kills=false;
        if(!mode->open(p,item,target,args)) { km_mode_close(p); return false; }
    }
    p->mode_kills=args && km_args_has(args,'k');
    p->style_changed=true; km_pane_redraw(p); km_window_redraw_status(p->window);
    changed(p,before,true);
    return true;
}
static void leave(KmPane *p) {
    const char *before=p->mode->name;
    if(p->mode->close) p->mode->close(p);
    km_screen_free(p->mode_screen);
    p->mode=NULL; p->mode_data=NULL; p->mode_screen=NULL; p->mode_kills=false;
    Saved *s=p->mode_below;
    if(s) {
        p->mode_below=s->below; p->mode=s->mode; p->mode_data=s->data; p->mode_screen=s->screen; p->mode_kills=s->kills; km_free(s);
        if(p->mode->resize) p->mode->resize(p,p->cols,p->rows);
    }
    km_pane_redraw(p); km_window_redraw_status(p->window);
    changed(p,before,false);
}
void km_mode_close(KmPane *p) {
    if(!p->mode) return;
    bool kills=p->mode_kills;
    leave(p);
    if(kills) { km_window_remove_pane(p->window,p); km_windows_fit(); }
}
void km_mode_close_all(KmPane *p) { while(p->mode) leave(p); } /* the pane is on its way out already */
void km_modes_update(const KmClient *c) {
    if(!c->session || !c->session->current || c->flags&(KM_CLIENT_CONTROL|KM_CLIENT_SUSPENDED)) return;
    const KmList *panes=&c->session->current->window->panes;
    for(size_t i=0;i<panes->count;++i) { KmPane *p=panes->items[i]; if(p->mode && p->mode->update) p->mode->update(p); }
}
size_t km_mode_depth(const KmPane *p) {
    size_t n=p->mode!=NULL;
    for(const Saved *s=p->mode_below;s;s=s->below) ++n;
    return n;
}
