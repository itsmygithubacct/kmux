/* SPDX-License-Identifier: ISC */
/* Copy mode with the mouse, following window-copy.c of tmux 3.8a.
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
#include "copy_internal.h"
#include "variables.h"
#include <stdlib.h>

/* The mode that the mouse is on, if it is one of ours, and where. last: where it was before. */
static Copy *under(const KmMouse *m, bool last, unsigned *x, unsigned *y, bool *inside) {
    KmScope at; Copy *c=m && km_target_from_mouse(m,true,&at)?copy_of(at.pane):NULL;
    if(!c) return NULL;
    *inside=km_mouse_position(at.pane,m,last,x,y) && *y<c->screen->rows;
    return c;
}
void copy_mouse_move(const KmMouse *m) {
    unsigned x,y; bool inside; Copy *c=under(m,false,&x,&y,&inside);
    if(c && inside) copy_set_cursor(c,copy_from_screen_x(c,x),y);
}

/* ---- dragging */
/* While the mouse is in the first or last line the text moves on. */
static void scroll_tick(void *data) {
    Copy *c=data; if(c->pane->mode_data!=c) return;
    if(!c->cy) copy_up(c,true); else if(c->cy==c->screen->rows-1) copy_down(c,true); else return;
    km_timer_start(&c->drag_timer,COPY_TICK_MS,scroll_tick,c); copy_draw(c);
}
void copy_drag_stop(Copy *c) { c->follows=FOLLOWS_NOTHING; km_timer_stop(&c->drag_timer); }
static void drag(KmClient *client, const KmMouse *m) {
    unsigned x,y; bool inside; Copy *c=under(m,false,&x,&y,&inside); (void)client;
    if(!c) return;
    km_timer_stop(&c->drag_timer); if(!inside) return;
    unsigned cx=c->cx,cy=c->cy;
    copy_set_cursor(c,copy_from_screen_x(c,x),y); copy_select_update(c,false);
    if((cy!=c->cy || cx==c->cx) && (!y || y==c->screen->rows-1)) {
        km_timer_start(&c->drag_timer,COPY_TICK_MS,scroll_tick,c);
        if(!y) copy_up(c,true); else copy_down(c,true);
    }
    copy_draw(c);
}
static void drag_end(KmClient *client, const KmMouse *m) {
    unsigned x,y; bool inside; Copy *c=under(m,false,&x,&y,&inside);
    if(!c) return;
    if(copy_numbers(c)!=NUMBERS_OFF) drag(client,m);
    copy_drag_stop(c);
}
/* If the mouse took hold of the selection, and nearer to which end. Cells of the screen. */
typedef struct { bool selection,start,end; } Hold;
static Hold hold(const Copy *c, unsigned x, unsigned y) {
    unsigned top=copy_top(c),cols=c->screen->cols;
    if(!c->selected) return (Hold){0};
    if(c->start.line==top+y && copy_to_screen_x(c,c->start.x)==x) return (Hold){true,true,false};
    if(c->end.line==top+y && copy_to_screen_x(c,c->end.x)==x) return (Hold){true,false,true};
    if((x!=copy_to_screen_x(c,c->cx) || y!=c->cy) && !copy_is_selected(c,x,y)) return (Hold){0};
    int64_t line=(int64_t)cols+1,at=(top+y)*line+copy_from_screen_x(c,x);
    bool start=llabs(at-(c->start.line*line+c->start.x))<=llabs(at-(c->end.line*line+c->end.x));
    return (Hold){true,start,!start};
}
void km_copy_start_drag(KmClient *client, const KmMouse *m) {
    unsigned x,y; bool inside; Copy *c=client?under(m,true,&x,&y,&inside):NULL;
    if(!c || !inside) return;
    client->drag=drag; client->drag_end=drag_end;
    Hold held=hold(c,x,y); unsigned line=copy_top(c)+y; x=copy_from_screen_x(c,x);
    /* Words and lines go on only inside the first one. */
    if(held.start || held.end || !held.selection || x<c->first_start.x || x>c->first_end.x || line!=c->first_start.line) {
        c->lines=LINES_NONE; c->by=SELECT_CHAR;
    }
    switch(c->by) {
    case SELECT_WORD:
        copy_set_cursor(c,x,y);
        if(c->separators) {
            Place word=copy_word_start(c,c->separators); unsigned top=copy_top(c);
            copy_set_cursor(c,word.x,word.line<top?0:word.line-top);
        }
        break;
    case SELECT_LINE: copy_set_cursor(c,0,y); break;
    case SELECT_CHAR:
        copy_set_cursor(c,x,y);
        if(!held.selection) { copy_select_start(c); break; }
        if(held.start) c->follows=FOLLOWS_START; else if(held.end) c->follows=FOLLOWS_END;
        copy_select_update(c,false); break;
    }
    drag(client,m);
}

/* ---- the scroll bar */
void km_copy_scroll_to_mouse(KmPane *p, KmClient *client, const KmMouse *m, bool leave) {
    Copy *c=copy_of(p); if(!c || !client) return;
    km_window_select_pane(p->window,p);
    /* Rows of the window. The slider was taken at a row of its own, and cannot leave the bar. */
    int64_t top=p->y,held=client->slider_at,at=(int64_t)m->y+client->view_y,row; unsigned height=p->rows;
    if(held<0 || at<=top+held) row=0;
    else if(at-held>top+(int64_t)height-(int64_t)p->bar.rows) row=(int64_t)height-(int64_t)p->bar.rows;
    else row=at-top-held;
    if(row<0) row=0; /* the pane got smaller than the slider was */
    unsigned history=copy_history(c),wanted=(unsigned)((float)row*((float)(history+height)/(float)height));
    copy_slide(c,(int64_t)copy_top(c)-(int64_t)wanted);
    if(leave && !c->oy && !c->selected) { km_mode_close(p); return; }
    copy_marks_scrolled(c); copy_select_update_view(c); km_pane_show_bar(p); copy_draw(c);
}
