/* SPDX-License-Identifier: MIT */
#include "mode.h"
#include <string.h>

/* Modes below the top one, for example copy mode under choose-tree. */
typedef struct KmModeSaved { struct KmModeSaved *below; const KmMode *mode; void *data; KmScreen *screen; } Saved;

bool km_mode_open(KmPane *p, const KmMode *mode, KmItem *item, const KmScope *target, KmArgs *args) {
    if(p->mode==mode) return false;
    Saved *below=NULL,*previous=NULL;
    for(Saved *s=p->mode_below;s;previous=s,s=s->below) if(s->mode==mode) { below=s; break; }
    if(p->mode) {
        Saved *s=km_alloc(sizeof(*s)); *s=(Saved){p->mode_below,p->mode,p->mode_data,p->mode_screen}; p->mode_below=s;
        if(below && !previous) previous=s;
    }
    if(below) { /* open further down: bring it to the top */
        previous->below=below->below;
        p->mode=below->mode; p->mode_data=below->data; p->mode_screen=below->screen; km_free(below);
        if(mode->resize) mode->resize(p,p->cols,p->rows);
    } else {
        p->mode=mode; p->mode_data=NULL; p->mode_screen=NULL;
        if(!mode->open(p,item,target,args)) { km_mode_close(p); return false; }
    }
    p->style_changed=true; km_pane_redraw(p); km_window_redraw_status(p->window);
    km_notify("pane-mode-changed",NULL,p->window,p,NULL);
    return true;
}
void km_mode_close(KmPane *p) {
    if(!p->mode) return;
    if(p->mode->close) p->mode->close(p);
    km_screen_free(p->mode_screen);
    p->mode=NULL; p->mode_data=NULL; p->mode_screen=NULL;
    Saved *s=p->mode_below;
    if(s) {
        p->mode_below=s->below; p->mode=s->mode; p->mode_data=s->data; p->mode_screen=s->screen; km_free(s);
        if(p->mode->resize) p->mode->resize(p,p->cols,p->rows);
    }
    km_pane_redraw(p); km_window_redraw_status(p->window);
    km_notify("pane-mode-changed",NULL,p->window,p,NULL);
}
void km_mode_close_all(KmPane *p) { while(p->mode) km_mode_close(p); }
size_t km_mode_depth(const KmPane *p) {
    size_t n=p->mode!=NULL;
    for(const Saved *s=p->mode_below;s;s=s->below) ++n;
    return n;
}
