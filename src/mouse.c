/* SPDX-License-Identifier: ISC */
/* From a raw mouse report to a key such as MouseDown1Pane, following server-client.c and window.c of tmux 3.8a.
 *
 * Copyright (c) 2009 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "mode.h"
#include "model.h"
#include <string.h>

enum { CLICK_MS=300, NOWHERE=-1, BUTTON_BITS=0xc3, DRAG_BIT=0x20 };

/* Places in a window. */
static bool bars_left(const KmWindow *w) { return !strcmp(km_options_choice(w->options,"pane-scrollbars-position"),"left"); }
static int beside(const KmPane *p) { return p->bar.on && !p->bar.over?(int)(p->bar.width+p->bar.pad):0; } /* columns taken from it */
bool km_pane_borderless(const KmPane *p) { return p->floating && !strcmp(km_options_choice(p->options,"pane-border-lines"),"none"); }
KmBorderStatus km_pane_border_status(const KmPane *p) {
    if(p->mode && p->mode->hides_border_status && km_window_zoomed_pane(p->window)==p) return KM_BORDER_STATUS_OFF;
    if(!p->floating) return km_window_border_status(p->window);
    if(km_pane_borderless(p)) return KM_BORDER_STATUS_OFF;
    const char *choice=km_options_choice(p->options,"pane-border-status");
    return !strncmp(choice,"top",3)?KM_BORDER_STATUS_TOP:!strncmp(choice,"bottom",6)?KM_BORDER_STATUS_BOTTOM:KM_BORDER_STATUS_OFF;
}
bool km_pane_contains(const KmPane *p, int x, int y) {
    if(!p->visible) return false;
    int left=p->x-(bars_left(p->window)?beside(p):0),right=left+(int)p->cols+beside(p),bottom=p->y+(int)p->rows;
    if(!p->floating) return x>=left && x<=right && y>=p->y && y<=bottom; /* it owns the border on its right and below */
    if(km_pane_borderless(p)) return x>=left && x<right && y>=p->y && y<bottom;
    return x>=left-1 && x<=right && y>=p->y-1 && y<=bottom;
}
KmPane *km_window_pane_at(const KmWindow *w, int x, int y) {
    if(w->modal) return km_pane_contains(w->modal,x,y)?w->modal:NULL;
    if(!w->layout) return NULL;
    size_t n=km_layout_count(w->layout); uint32_t *order=km_alloc((n+1)*sizeof(*order)); n=km_layout_stack(w->layout,order,n);
    KmPane *found=NULL; bool top=km_window_border_status(w)==KM_BORDER_STATUS_TOP;
    /* Floating panes lie above everything. Then a line on top of a pane belongs to it, not to the pane above. */
    for(int pass=0;pass<3 && !found;++pass) for(size_t i=0;i<n && !found;++i) {
        KmPane *p=km_pane_by_id(order[i]); if(!p || !p->visible || p->window!=w || p->floating!=(pass==0)) continue;
        if(pass==1) { if(top && y==p->y-1 && km_pane_contains(p,x,p->y)) found=p; }
        else if(km_pane_contains(p,x,y)) found=p;
    }
    km_free(order); return found;
}
static KmMouseWhere on_bar(const KmPane *p, int y, int *slider_at) {
    int first=p->y+(int)p->bar.y; if(y<first) return KM_AT_SCROLLBAR_UP;
    if(y>=first+(int)p->bar.rows) return KM_AT_SCROLLBAR_DOWN;
    *slider_at=y-first; return KM_AT_SCROLLBAR_SLIDER;
}
static int where_in(const KmPane *p, int x, int y, int *slider_at) {
    const KmWindow *w=p->window; KmBorderStatus status=km_pane_border_status(p); bool left=bars_left(w),shown=p->bar.on && (!p->bar.over || p->bar.shown);
    int width=shown?(int)p->bar.width:0,pad=shown?(int)p->bar.pad:0,right=p->x+(int)p->cols,bottom=p->y+(int)p->rows;
    if(p->bar.over && width>(int)p->cols) width=(int)p->cols;
    if(p->bar.over && width && y>=p->y && y<bottom && x>=p->x && x<right) {
        int from=left?p->x:right-width; return x>=from && x<from+width?on_bar(p,y,slider_at):KM_AT_PANE;
    }
    int line=status==KM_BORDER_STATUS_TOP?p->y-1:status==KM_BORDER_STATUS_BOTTOM?bottom:NOWHERE;
    bool rows_fit=(status!=KM_BORDER_STATUS_OFF && y!=line && y!=bottom) || (y>=p->y && y<bottom);
    if(rows_fit && x<(left?right-pad-width:right+pad+width)) {
        int from=left?p->x-pad-width:right+pad; if(x>=from && x<from+width) return on_bar(p,y,slider_at);
        int edge=p->x-1-(left && !p->bar.over?pad+width:0);
        return p->floating && !km_pane_borderless(p) && (x==edge || y==p->y-1 || y==bottom)?KM_AT_BORDER:KM_AT_PANE;
    }
    for(size_t i=0;i<w->panes.count;++i) {
        const KmPane *o=w->panes.items[i]; if(!o->visible || km_pane_borderless(o)) continue;
        int bar=beside(o),first=o->x-1-(left?bar:0),end=o->x+(int)o->cols+(left?0:bar),below=o->y+(int)o->rows;
        if(y>=o->y-1 && y<=below && (x==end || (p->floating && x==first))) return KM_AT_BORDER;
        if(x>=first && x<=o->x+(int)o->cols && (y==below || y==o->y-1)) return KM_AT_BORDER;
    }
    return NOWHERE;
}

/* Scroll bars that hide by themselves. */
static void hide_bar(void *data) { KmPane *p=data; p->bar.hover=false; if(p->bar.shown) { p->bar.shown=false; km_pane_redraw(p); } }
static void hide_bar_later(KmPane *p) {
    if(p->bar.over && p->bar.shown) km_timer_start(&p->bar.timer,(uint64_t)km_options_number(p->window->options,"pane-scrollbars-timeout"),hide_bar,p);
}
void km_pane_show_bar(KmPane *p) {
    if(!p->bar.on || !p->bar.over) return;
    if(!p->bar.shown) { p->bar.shown=true; km_pane_redraw(p); }
    hide_bar_later(p);
}
static void hover(KmWindow *w, int x, int y) {
    bool left=bars_left(w);
    for(size_t i=0;i<w->panes.count;++i) {
        KmPane *p=w->panes.items[i]; if(!p->visible) continue;
        unsigned all=p->bar.width+p->bar.pad; if(!all || all>p->cols) all=p->cols;
        int from=left?p->x:p->x+(int)(p->cols-all);
        p->bar.hover=p->bar.on && p->bar.over && y>=p->y && y<p->y+(int)p->rows && x>=from && x<from+(int)all;
        if(p->bar.hover) km_pane_show_bar(p); else hide_bar_later(p);
    }
}

static void end_drag(KmClient *c) { c->drag=NULL; c->drag_end=NULL; c->dragging=c->drag_slider=false; c->slider_at=-1; c->mouse_pane=0; }
/* The timer after a second press: there was no third one, so it was a double click. */
static void click_ended(void *data) {
    KmClient *c=data; bool twice=c->click.count==2; c->click.count=0;
    if(twice) km_client_key(c,KM_KEY_MOUSE_CODE(KM_MOUSE_DOUBLE_CLICK,0,0),&c->click.event);
}
static KmMouseWhat kind_of_press(KmClient *c) {
    km_timer_stop(&c->click_timer);
    if(c->click.count==1) { c->click.count=2; return KM_MOUSE_SECOND_CLICK; }
    if(c->click.count==2) { c->click.count=0; return KM_MOUSE_TRIPLE_CLICK; }
    c->click.count=1; return KM_MOUSE_DOWN;
}
/* On the status line. NOWHERE if it means nothing. */
static int on_status(KmClient *c, KmMouse *m, unsigned x, unsigned line) {
    const KmStyleRange *r=km_style_range_at(&c->status_ranges[line],x); if(!r) return KM_AT_STATUS_DEFAULT;
    switch(r->type) {
    case KM_RANGE_NONE: return NOWHERE;
    case KM_RANGE_LEFT: return KM_AT_STATUS_LEFT;
    case KM_RANGE_RIGHT: return KM_AT_STATUS_RIGHT;
    case KM_RANGE_PANE: if(!km_pane_by_id(r->argument)) return NOWHERE; m->pane=r->argument+1; break;
    case KM_RANGE_WINDOW: {
        const KmWinlink *l=km_session_place(c->session,(int)r->argument); if(!l) return NOWHERE;
        m->window=l->window->id+1; break; }
    case KM_RANGE_SESSION: {
        bool known=false; for(size_t i=0;i<km_server.sessions.count;++i) known=known || ((KmSession *)km_server.sessions.items[i])->id==r->argument;
        if(!known) return NOWHERE;
        m->session=r->argument+1; break; }
    case KM_RANGE_USER: break;
    case KM_RANGE_CONTROL: return KM_AT_CONTROL0+(int)r->argument;
    }
    return KM_AT_STATUS;
}
bool km_client_mouse(KmClient *c, KmKey *key, KmMouse *m) {
    bool timer=(*key&KM_KEY_CODE)==KM_KEY_MOUSE_CODE(KM_MOUSE_DOUBLE_CLICK,0,0);
    if((*key&KM_KEY_CODE)!=KM_KEY_MOUSE && !timer) return true; /* ready already, from send-keys */
    KmSession *s=c->session; KmWindow *w=s->current->window; KmPane *last=c->mouse_pane?km_pane_by_id(c->mouse_pane-1):NULL,*p=NULL;
    unsigned raw=m->button,b=m->release?3:raw,x=m->x,y=m->y; int px=-1,py=-1; KmMouseWhat what;

    if(timer) what=KM_MOUSE_DOUBLE_CLICK;
    else if((raw&DRAG_BIT) && (raw&3)==3 && !(raw&0xc0) && (m->sgr || (m->last_button&BUTTON_BITS)==3)) { what=KM_MOUSE_MOVE; b=0; }
    else if(b&DRAG_BIT) {
        what=KM_MOUSE_DRAG;
        if(c->dragging) {
            if(x==m->last_x && y==m->last_y) return false;
            if(c->drag_on_status) { x=c->drag_x; y=c->drag_y; }
        } else { x=m->last_x; y=m->last_y; b=m->last_button; c->drag_on_status=false; }
    }
    else if((b&BUTTON_BITS)==64) what=KM_MOUSE_WHEEL_UP;
    else if((b&BUTTON_BITS)==65) what=KM_MOUSE_WHEEL_DOWN;
    else if((b&BUTTON_BITS)==3) { what=KM_MOUSE_UP; b=m->release?raw:m->last_button; }
    else what=kind_of_press(c);

    int row=km_status_row(c),where=NOWHERE,slider_at=0; unsigned lines=km_client_status_lines(c); bool modal=false,status=false;
    m->session=s->id+1; m->window=m->pane=0; m->status_at=row; m->status_lines=lines;
    if(row>=0 && y>=(unsigned)row && y<(unsigned)row+lines) {
        if(what==KM_MOUSE_DRAG && !c->dragging) c->drag_on_status=true;
        status=true; where=on_status(c,m,x,y-(unsigned)row); if(where==NOWHERE) return false;
        if(what==KM_MOUSE_MOVE) hover(w,-1,-1);
    } else if(c->drag_slider) {
        if(last) { where=KM_AT_SCROLLBAR_SLIDER; p=last; m->pane=p->id+1; m->window=p->window->id+1; }
    } else {
        unsigned at=row==0 && y>=lines?y-lines:row>0 && y>=(unsigned)row?(unsigned)row-1:y,rows=km_client_view_rows(c);
        bool all=c->cols>=w->cols && rows>=w->rows; m->offset_x=c->view_x; m->offset_y=c->view_y;
        if(x>(all?w->cols:c->cols) || at>(all?w->rows:rows)) { if(what==KM_MOUSE_MOVE) hover(w,-1,-1); return false; }
        px=(int)(x+m->offset_x); py=(int)(at+m->offset_y);
        if(w->modal && !km_pane_contains(w->modal,px,py)) {
            if(what==KM_MOUSE_MOVE) hover(w,-1,-1);
            if(last!=w->modal || !c->dragging || (what!=KM_MOUSE_DRAG && what!=KM_MOUSE_UP)) {
                bool press=what==KM_MOUSE_DOWN || what==KM_MOUSE_SECOND_CLICK || what==KM_MOUSE_TRIPLE_CLICK;
                end_drag(c); if(press && w->modal->close_on_click) km_window_remove_pane(w,w->modal);
                return false;
            }
            modal=true; p=last; where=KM_AT_PANE; /* the drag stays with it */
        } else {
            if(what==KM_MOUSE_MOVE) hover(w,px,py);
            p=what==KM_MOUSE_DRAG && last?last:km_window_pane_at(w,px,py);
        }
        m->window=w->id+1;
        if(!p) where=KM_AT_EMPTY;
        else {
            if(!modal) where=where_in(p,px,py,&slider_at);
            if(where==KM_AT_BORDER) {
                KmBorderStatus at_line=km_pane_border_status(p);
                int line=at_line==KM_BORDER_STATUS_TOP?p->y-1:at_line==KM_BORDER_STATUS_BOTTOM?p->y+(int)p->rows:NOWHERE;
                const KmStyleRange *r=line==py && px>=p->x+2?km_style_range_at(&p->border_ranges,(unsigned)(px-p->x-2)):NULL;
                if(r) where=KM_AT_CONTROL0+(int)(r->argument<=9?r->argument:9);
            }
            m->pane=p->id+1; m->window=p->window->id+1;
        }
    }

    if(what==KM_MOUSE_DOWN || what==KM_MOUSE_SECOND_CLICK || what==KM_MOUSE_TRIPLE_CLICK) {
        /* A press somewhere else, or with another button, is a first one again. */
        if(what!=KM_MOUSE_DOWN && (b!=c->click.button || where!=c->click.where || m->pane!=c->click.pane)) { what=KM_MOUSE_DOWN; c->click.count=1; }
        if(what!=KM_MOUSE_TRIPLE_CLICK) {
            c->click.event=*m; c->click.button=b; c->click.where=where; c->click.pane=m->pane;
            km_timer_start(&c->click_timer,CLICK_MS,click_ended,c);
        }
    }
    if(c->dragging && what!=KM_MOUSE_DRAG && what!=KM_MOUSE_WHEEL_UP && what!=KM_MOUSE_WHEEL_DOWN && what!=KM_MOUSE_DOUBLE_CLICK && what!=KM_MOUSE_TRIPLE_CLICK) {
        if(c->drag_end) c->drag_end(c,m);
        end_drag(c); what=KM_MOUSE_DRAG_END;
    }
    if(what==KM_MOUSE_MOVE && where==KM_AT_PANE && p && p!=w->active && km_options_number(s->options,"focus-follows-mouse")) km_window_select_pane(w,p);
    m->valid=true; c->mouse=*m;
    if(what==KM_MOUSE_DRAG) {
        bool follows=c->drag!=NULL;
        if(!c->dragging) { c->drag_x=status?x:(unsigned)(px<0?0:px); c->drag_y=status?y:(unsigned)(py<0?0:py); c->slider_at=-1; }
        c->dragging=true;
        if(!c->drag_on_status && !last && px>=0) { p=km_window_pane_at(w,px,py); if(p) c->mouse_pane=p->id+1; }
        if(!c->drag_slider && where==KM_AT_SCROLLBAR_SLIDER) { c->drag_slider=true; c->slider_at=slider_at+(row==0?(int)lines:0); }
        if(follows) { c->drag(c,m); return false; }
    }
    if(where==NOWHERE) return false;
    unsigned bits=b&BUTTON_BITS,button=bits<3?bits+1:bits==66 || bits==67?bits-60:bits>=128 && bits<=131?bits-120:0;
    *key=KM_KEY_MOUSE_CODE(what,where,button)|(b&4?KM_KEY_SHIFT:0)|(b&8?KM_KEY_META:0)|(b&16?KM_KEY_CTRL:0);
    return true;
}
