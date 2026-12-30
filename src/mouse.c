/* SPDX-License-Identifier: MIT */
/* From a raw mouse report to a key. So far only presses, releases, drags and the wheel over panes. */
#include "model.h"

bool km_client_mouse(KmClient *c, KmKey *key, KmMouse *m) {
    if((*key&KM_KEY_CODE)!=KM_KEY_MOUSE) return true;
    KmWindow *w=c->session->current->window; int row=km_status_row(c); unsigned lines=km_client_status_lines(c);
    m->valid=true; m->status_at=row; m->status_lines=lines; m->offset_x=c->view_x; m->offset_y=c->view_y;
    m->session=c->session->id+1; m->window=w->id+1; m->pane=0;
    unsigned raw=m->button;
    if((raw&32) && (raw&3)!=3 && !(raw&64)) {
        if(!c->dragging) { c->drag_x=m->x+m->offset_x; c->drag_y=m->y+m->offset_y-(row==0 && m->y>=lines?lines:0); }
        c->dragging=true;
        if(c->drag) { c->mouse=*m; c->drag(c,m); return false; }
    } else if(!(raw&64)) { c->dragging=false; c->drag=NULL; }
    KmMouseWhere where=KM_AT_PANE; KmPane *p=NULL;
    if(row>=0 && m->y>=(unsigned)row && m->y<(unsigned)row+lines) where=KM_AT_STATUS;
    else {
        int y=(int)m->y+(int)m->offset_y-(row==0?(int)lines:0),x=(int)m->x+(int)m->offset_x; p=km_window_pane_at(w,x,y);
        if(!p) return false;
        m->pane=p->id+1; if(x>=p->x+(int)p->cols || y>=p->y+(int)p->rows) where=KM_AT_BORDER;
    }
    unsigned button=(raw&3)+1; KmMouseWhat what; KmKey extra=0;
    if(raw&4) extra|=KM_KEY_SHIFT;
    if(raw&8) extra|=KM_KEY_META;
    if(raw&16) extra|=KM_KEY_CTRL;
    if(raw&64) { what=raw&1?KM_MOUSE_WHEEL_DOWN:KM_MOUSE_WHEEL_UP; button=0; }
    else if(raw&32) { if((raw&3)==3) { what=KM_MOUSE_MOVE; button=0; } else what=KM_MOUSE_DRAG; }
    else if(m->release || (!m->sgr && (raw&3)==3)) { what=KM_MOUSE_UP; if(!m->sgr) button=(m->last_button&3)+1; }
    else what=KM_MOUSE_DOWN;
    *key=KM_KEY_MOUSE_CODE(what,where,button)|extra; c->mouse=*m;
    return true;
}
