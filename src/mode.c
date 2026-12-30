/* SPDX-License-Identifier: MIT */
#include "mode.h"
#include "args.h"
#include "events.h"
#include <string.h>

/* Modes below the top one, for example copy mode under choose-tree. */
typedef struct KmModeSaved { struct KmModeSaved *below; const KmMode *mode; void *data; KmScreen *screen; bool kills; } Saved;

static void changed(KmPane *p, const char *before, bool entered) {
    /* The pane has left its window and is being freed: nobody hears of it, and the window may be going too. */
    if(km_list_index(&p->window->panes,p)==p->window->panes.count) return;
    p->style_changed=true;
    if(p->window->layout) km_window_apply_layout(p->window); /* scroll bars can come and go with a mode */
    km_pane_redraw(p); km_window_redraw_status(p->window);
    for(int i=0;i<2;++i) {
        KmFormat *f=km_event_details();
        if(p->mode) km_format_add(f,"hook_current_mode","%s",p->mode->name);
        if(before) km_format_add(f,"hook_previous_mode","%s",before);
        km_format_add(f,"hook_mode_entered","%d",entered);
        km_notify_with(i?"pane-mode-changed":entered?"pane-mode-entered":"pane-mode-exited",NULL,p->window,p,NULL,f);
    }
}

/* Back to the mode below, without telling anybody. */
static void leave(KmPane *p) {
    if(p->mode->close) p->mode->close(p);
    km_screen_free(p->mode_screen);
    p->mode=NULL; p->mode_data=NULL; p->mode_screen=NULL; p->mode_kills=false;
    Saved *s=p->mode_below; if(!s) { p->unseen=false; return; }
    p->mode_below=s->below; p->mode=s->mode; p->mode_data=s->data; p->mode_screen=s->screen; p->mode_kills=s->kills; km_free(s);
    if(p->mode->resize) p->mode->resize(p,p->cols,p->rows);
}
bool km_mode_open(KmPane *p, const KmMode *mode, KmItem *item, const KmScope *target, KmArgs *args) {
    if(p->mode==mode) return false;
    /* It is replaced, so its -k does not count: the new mode needs the pane. tmux frees the pane here and goes on using it. */
    if(p->mode && p->mode->no_stack) { p->mode_kills=false; km_mode_close(p); }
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
        if(!mode->open(p,item,target,args)) { leave(p); return false; }
    }
    p->mode_kills=args && km_args_has(args,'k'); changed(p,before,true);
    return true;
}
void km_mode_close(KmPane *p) {
    if(!p->mode) return;
    const char *before=p->mode->name; bool kills=p->mode_kills; uint32_t id=p->id;
    leave(p); changed(p,before,false);
    if(kills && km_pane_by_id(id)==p) km_window_remove_pane(p->window,p); /* opened with -k */
}
/* The pane starts again, so -k no longer matters. */
void km_mode_close_all(KmPane *p) {
    while(p->mode) { p->mode_kills=false; for(Saved *s=p->mode_below;s;s=s->below) s->kills=false; km_mode_close(p); }
}
/* The pane is being freed: no events, and nothing is drawn. */
void km_mode_free_all(KmPane *p) { while(p->mode) leave(p); }
void km_modes_update(const KmClient *c) {
    if(!c->session || !c->session->current || c->flags&(KM_CLIENT_CONTROL|KM_CLIENT_SUSPENDED)) return;
    const KmList *panes=&c->session->current->window->panes;
    for(size_t i=0;i<panes->count;++i) { KmPane *p=panes->items[i]; if(p->mode && p->mode->update) p->mode->update(p); }
}
const KmScreen *km_mode_screen_below(const KmPane *p) { return p->mode_below && p->mode_below->screen?p->mode_below->screen:p->screen; }
size_t km_mode_depth(const KmPane *p) {
    size_t n=p->mode!=NULL;
    for(const Saved *s=p->mode_below;s;s=s->below) ++n;
    return n;
}
