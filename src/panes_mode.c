/* SPDX-License-Identifier: ISC */
/* What display-panes shows, how it is scaled and which keys choose follows window-panes.c of tmux 3.8a:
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
#include "args.h"
#include "clock.h"
#include "cmd.h"
#include "loop.h"
#include "tree.h"
#include "variables.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* The panes of a window in one of its panes, or of another window, with their numbers. */
typedef struct { uint32_t pane; unsigned x,y,cols,rows; } Area;
typedef struct {
    KmPane *pane; KmTimer timer; KmDeferred *template;
    uint32_t session,source_session,source_window;
    KmScreen *before;                /* what the pane showed, because now it shows this */
    bool ignores_keys,zoomed;        /* zoomed by this mode */
    Area *areas; size_t area_count;  /* for the mouse, the top one last */
} Panes;
/* Places are made smaller if the window does not fit. */
typedef struct { Panes *data; KmScreen *screen; const KmLayout *layout; KmScope scope; unsigned cols,rows; bool fits; uint8_t *map; } Drawing;
enum { LEFT=1, RIGHT=2, UP=4, DOWN=8 };

static KmSession *session_by_number(uint32_t id) {
    for(size_t i=0;i<km_server.sessions.count;++i) { KmSession *s=km_server.sessions.items[i]; if(s->id==id) return s; }
    return NULL;
}
static KmWinlink *place_in(const KmSession *s, const KmWindow *w) {
    for(size_t i=0;s && i<w->places.count;++i) { KmWinlink *l=w->places.items[i]; if(l->session==s) return l; }
    return NULL;
}
static KmWindow *source(const Panes *d, KmScope *scope) {
    KmWindow *w=km_window_by_id(d->source_window); if(!w) return NULL;
    KmSession *s=session_by_number(d->source_session); KmWinlink *l=place_in(s,w);
    if(!l) { s=session_by_number(d->session); l=place_in(s,w); if(!l && s) l=s->current; }
    if(scope) *scope=km_scope(NULL,s,l,NULL);
    return w;
}

/* ---- Borders */
static int map_x(const Drawing *d, int64_t x) { return (int)(d->cols<=d->screen->cols?x:x*d->screen->cols/d->cols); }
static int map_y(const Drawing *d, int64_t y) { return (int)(d->rows<=d->screen->rows?y:y*d->screen->rows/d->rows); }
static uint8_t *at(const Drawing *d, int x, int y) {
    return x>=0 && y>=0 && x<(int)d->screen->cols && y<(int)d->screen->rows?&d->map[(size_t)y*d->screen->cols+(size_t)x]:NULL;
}
static void mark(const Drawing *d, int x, int y, unsigned sides) { uint8_t *cell=at(d,x,y); if(cell) *cell|=(uint8_t)sides; }
static bool marked(const Drawing *d, int x, int y, unsigned sides) { const uint8_t *cell=at(d,x,y); return cell && *cell&sides; }
static void mark_line(const Drawing *d, bool down, int where, int from, int to) {
    unsigned back=down?UP:LEFT,on=down?DOWN:RIGHT; int most=(int)(down?d->screen->rows:d->screen->cols);
    if(from<0) from=0;
    if(to>most) to=most;
    for(int i=from;i<to;++i) mark(d,down?where:i,down?i:where,to-from==1?back|on:(i>from?back:0)|(i+1<to?on:0));
}
static void draw_map(Drawing *d, const KmCell *style) {
    /* q x and so on are lines and corners in the line drawing set. */
    static const char letters[16]={[LEFT]='q',[RIGHT]='q',[LEFT|RIGHT]='q',[UP]='x',[DOWN]='x',[UP|DOWN]='x',[LEFT|UP]='j',[LEFT|DOWN]='k',[RIGHT|UP]='m',
        [RIGHT|DOWN]='l',[LEFT|RIGHT|UP]='v',[LEFT|RIGHT|DOWN]='w',[LEFT|UP|DOWN]='u',[RIGHT|UP|DOWN]='t',[LEFT|RIGHT|UP|DOWN]='n'};
    KmCell cell=*style; cell.attr|=KM_ATTR_CHARSET; cell.size=cell.width=1;
    for(unsigned y=0;y<d->screen->rows;++y) for(unsigned x=0;x<d->screen->cols;++x) {
        uint8_t *sides=&d->map[(size_t)y*d->screen->cols+x]; if(!*sides) continue;
        cell.text[0]=letters[*sides&15]; *sides=0; km_screen_move(d->screen,(int)x,(int)y); km_screen_put_cell(d->screen,&cell);
    }
}
static void draw_lines(Drawing *d, const KmWindow *w, const KmCell *style) {
    size_t most=km_layout_whole_lines(d->layout,NULL,0); KmLayoutLine *lines=km_alloc((most+1)*sizeof(*lines)); km_layout_whole_lines(d->layout,lines,most);
    for(size_t i=0;i<most;++i) {
        KmLayoutLine *l=&lines[i];
        if(l->down) { l->at=map_x(d,l->at); l->from=map_y(d,l->from); l->to=map_y(d,l->to); } else { l->at=map_y(d,l->at); l->from=map_x(d,l->from); l->to=map_x(d,l->to); }
        mark_line(d,l->down,l->at,l->from,l->to);
    }
    KmBorderStatus status=km_window_border_status(w); KmPlace p;
    for(size_t i=0;i<w->panes.count;++i) {
        uint32_t id=((KmPane *)w->panes.items[i])->id; if(!km_layout_whole_place(d->layout,id,&p) || !km_layout_whole_touches(d->layout,id,status)) continue;
        mark_line(d,false,status==KM_BORDER_STATUS_TOP?map_y(d,p.y):map_y(d,p.y+(int)p.rows)-1,map_x(d,p.x),map_x(d,p.x+(int)p.cols));
    }
    /* Where a line ends at another one. */
    for(size_t i=0;i<most;++i) {
        const KmLayoutLine *l=&lines[i]; const int back=l->from-1,on=l->to;
        if(l->down) {
            if(marked(d,l->at,back,LEFT|RIGHT)) { mark(d,l->at,back,DOWN); mark(d,l->at,l->from,UP); }
            if(marked(d,l->at,on,LEFT|RIGHT)) { mark(d,l->at,on,UP); mark(d,l->at,on-1,DOWN); }
        } else {
            if(marked(d,back,l->at,UP|DOWN)) { mark(d,back,l->at,RIGHT); mark(d,l->from,l->at,LEFT); }
            if(marked(d,on,l->at,UP|DOWN)) { mark(d,on,l->at,LEFT); mark(d,on-1,l->at,RIGHT); }
        }
    }
    km_free(lines); draw_map(d,style);
}
/* The frame of a floating pane, -1 where it is outside. */
typedef struct { int left,top,right,bottom; } Frame;
static Frame frame_of(const Drawing *d, const KmPlace *p) {
    return (Frame){p->x?map_x(d,p->x-1):-1,p->y?map_y(d,p->y-1):-1,map_x(d,p->x+(int)p->cols),map_y(d,p->y+(int)p->rows)};
}
static void draw_frame(Drawing *d, const Frame *f, const KmCell *style) {
    mark_line(d,false,f->top,f->left,f->right+1); mark_line(d,false,f->bottom,f->left,f->right+1);
    mark_line(d,true,f->left,f->top,f->bottom+1); mark_line(d,true,f->right,f->top,f->bottom+1); draw_map(d,style);
}

/* ---- Panes */
static void draw_format(const Drawing *d, const KmScope *scope, const Area *a, const KmCell *style) {
    const char *format=km_options_string(d->data->pane->window->options,"display-panes-format"); if(!*format || !a->cols) return;
    char *text=km_format_text(scope,format);
    if(*text) { km_screen_move(d->screen,(int)a->x,(int)a->y); km_styled_draw(d->screen,style,a->cols,text,NULL,false); }
    km_free(text);
}
static void put(const Drawing *d, unsigned x, unsigned y, const char *text, const KmCell *style) {
    km_screen_move(d->screen,(int)x,(int)y); km_screen_put_text(d->screen,style,text,-1);
}
static void draw_number(const Drawing *d, KmPane *p, unsigned number, const Area *a) {
    KmOptions *options=d->data->pane->window->options; bool format=*km_options_string(options,"display-panes-format")!=0; KmStyle style;
    char digits[16],letter[4]=""; unsigned length=(unsigned)snprintf(digits,sizeof(digits),"%u",number),more=0;
    if(number>9 && number<35) { letter[0]=(char)('a'+number-10); more=1; }
    if(a->cols<length) return;
    KmScope scope=d->scope; scope.pane=p; km_options_style(options,p->window->active==p?"display-panes-active-colour":"display-panes-colour",&scope,&style);
    const KmCell small=style.cell; KmCell big=KM_CELL_DEFAULT; big.bg=small.fg; unsigned width=length*KM_BIG_STEP-1;
    if(a->cols<width || a->rows<(format?7u:5u)) {
        char text[24]; bool both=more && a->cols>=length+2; width=length+(both?2:0);
        snprintf(text,sizeof(text),both?"%s %s":"%s",digits,letter);
        put(d,a->x+(a->cols-width)/2,a->y+a->rows/2,text,&small); if(format && a->rows>1) draw_format(d,&scope,a,&small);
        return;
    }
    unsigned x=a->x+(a->cols-width)/2,y=a->y+(a->rows-KM_BIG_SIZE)/2;
    for(const char *c=digits;*c;++c,x+=KM_BIG_STEP) km_big_sign(d->screen,x,y,*c,&big);
    if(a->rows<=6) return;
    draw_format(d,&scope,a,&small); if(more) put(d,x-2,y+KM_BIG_SIZE,letter,&small);
}
static bool area_of(const Drawing *d, const KmPane *p, const KmPlace *place, Area *a) {
    int cols=(int)d->screen->cols,rows=(int)d->screen->rows,x=place->x,y=place->y,x2=x+(int)place->cols,y2=y+(int)place->rows;
    if(!d->cols || !d->rows) return false;
    if(!d->fits) { /* both ways, even if only one is too large */
        x=(int)((int64_t)x*cols/d->cols); x2=(int)((int64_t)x2*cols/d->cols); y=(int)((int64_t)y*rows/d->rows); y2=(int)((int64_t)y2*rows/d->rows);
    }
    if(x<0 || y<0 || x>=cols || y>=rows) return false;
    if(x2<=x) x2=x+1;
    if(y2<=y) y2=y+1;
    if(x2>cols) x2=cols;
    if(y2>rows) y2=rows;
    KmBorderStatus status=km_window_border_status(p->window);
    if(y2-y>1 && km_layout_whole_touches(d->layout,p->id,status)) { if(status==KM_BORDER_STATUS_TOP) ++y; else --y2; }
    if(place->floating) {
        const Frame f=frame_of(d,place);
        if(f.left>=0 && x<=f.left) x=f.left+1;
        if(f.top>=0 && y<=f.top) y=f.top+1;
        if(f.right<cols && x2>f.right) x2=f.right;
        if(f.bottom<rows && y2>f.bottom) y2=f.bottom;
        if(x2<=x || y2<=y) return false;
    }
    *a=(Area){p->id,(unsigned)x,(unsigned)y,(unsigned)(x2-x),(unsigned)(y2-y)}; return true;
}
static void draw_pane(Drawing *d, KmPane *p, const KmPlace *place) {
    Panes *data=d->data; Area a; int number=km_window_pane_index(p->window,p); if(number<0 || !area_of(d,p,place,&a)) return;
    data->areas=km_realloc(data->areas,data->area_count+1,sizeof(*data->areas)); data->areas[data->area_count++]=a;
    const KmScreen *from=p!=data->pane?km_pane_shown(p):a.cols<=data->before->cols && a.rows<=data->before->rows?data->before:p->screen;
    if(d->fits) km_tree_copy(d->screen,a.x,a.y,a.cols,a.rows,from,0,km_grid_history(from->grid)); else km_tree_preview(d->screen,a.x,a.y,a.cols,a.rows,from);
    draw_number(d,p,(unsigned)number,&a);
}
static void draw(Panes *data) {
    KmScreen *s=data->pane->mode_screen; Drawing d={.data=data,.screen=s}; KmWindow *w=source(data,&d.scope);
    if(!w || !w->layout || !w->panes.count) return; /* join-pane can just have taken its last pane */
    d.layout=w->layout; km_layout_whole_size(w->layout,&d.cols,&d.rows); d.fits=d.cols<=s->cols && d.rows<=s->rows; d.map=km_alloc((size_t)s->cols*s->rows+1);
    KmPlace place; data->area_count=0; km_screen_clear(s,0,0,s->cols,s->rows,KM_COLOUR_DEFAULT);
    for(size_t i=0;i<w->panes.count;++i) { KmPane *p=w->panes.items[i]; if(km_layout_whole_place(w->layout,p->id,&place) && !place.floating) draw_pane(&d,p,&place); }
    KmSession *session=session_by_number(data->session); const KmScope scope=km_scope(NULL,session,session?session->current:NULL,data->pane); KmStyle style;
    km_options_style(data->pane->window->options,"display-panes-border-style",&scope,&style); draw_lines(&d,w,&style.cell);
    size_t n=km_layout_count(w->layout); uint32_t *order=km_alloc((n+1)*sizeof(*order)); n=km_layout_stack(w->layout,order,n);
    while(n-->0) {
        KmPane *p=km_pane_by_id(order[n]); if(!p || p->window!=w || !km_layout_whole_place(w->layout,p->id,&place) || !place.floating) continue;
        const Frame f=frame_of(&d,&place); int x=f.left<0?0:f.left,y=f.top<0?0:f.top;
        int right=f.right<(int)s->cols?f.right:(int)s->cols-1,bottom=f.bottom<(int)s->rows?f.bottom:(int)s->rows-1;
        if(right>=x && bottom>=y) km_screen_clear(s,(unsigned)x,(unsigned)y,(unsigned)(right-x+1),(unsigned)(bottom-y+1),KM_COLOUR_DEFAULT);
        draw_pane(&d,p,&place); draw_frame(&d,&f,&style.cell);
    }
    km_free(order); km_free(d.map); ++s->revision; km_pane_redraw(data->pane);
}

/* ---- The mode */
static void time_over(void *data) { km_mode_close(((Panes *)data)->pane); }
static bool panes_open(KmPane *p, KmItem *item, const KmScope *target, KmArgs *args) {
    if(!item || !item->command) return false;
    int64_t delay=km_options_number(p->window->options,"display-panes-time"); char *error=NULL;
    if(km_args_has(args,'d') && !km_args_number(args,'d',0,UINT32_MAX,&delay,&error)) { km_item_error(item,"delay %s",error); km_free(error); return false; }
    const KmScope *from=km_args_has(args,'s')?&item->source:target; const KmScreen *shown=km_mode_screen_below(p);
    Panes *d=km_alloc(sizeof(*d)); *d=(Panes){.pane=p,.session=target->session->id,.source_session=from->session->id,.source_window=from->winlink->window->id,
        .ignores_keys=km_args_has(args,'N')!=0,.template=km_deferred_new(item->command,item,0,"select-pane -t \"%%%\"",false,false)};
    d->before=km_screen_new(shown->cols,shown->rows,0); km_tree_copy(d->before,0,0,shown->cols,shown->rows,shown,0,km_grid_history(shown->grid));
    d->before->mode=shown->mode; d->before->cx=shown->cx; d->before->cy=shown->cy;
    p->mode_data=d; p->mode_screen=km_screen_new(p->cols,p->rows,0); p->mode_screen->mode&=~(uint32_t)KM_MODE_CURSOR;
    if(!km_args_has(args,'Z') && !km_window_zoomed_pane(p->window)) { d->zoomed=true; km_window_zoom(p->window,p); }
    if(delay) km_timer_start(&d->timer,(uint64_t)delay,time_over,d);
    draw(d); return true;
}
static void panes_close(KmPane *p) {
    Panes *d=p->mode_data; if(!d) return;
    if(d->zoomed) km_window_unzoom(p->window);
    km_timer_stop(&d->timer); km_deferred_free(d->template); km_screen_free(d->before); km_free(d->areas); km_free(d);
    p->mode_data=NULL; km_window_redraw(p->window);
}
static void panes_resize(KmPane *p, unsigned cols, unsigned rows) { if(p->mode_data) { km_screen_resize(p->mode_screen,cols,rows,false); draw(p->mode_data); } }
static KmPane *chosen(const Panes *d, KmKey key, const KmMouse *m) {
    if(d->ignores_keys) return NULL;
    if(km_key_is_mouse(key)) {
        unsigned x,y; if(key!=KM_KEY_MOUSE_CODE(KM_MOUSE_DOWN,KM_AT_PANE,1) || !m || !km_mouse_position(d->pane,m,false,&x,&y)) return NULL;
        for(size_t i=d->area_count;i-->0;) {
            const Area *a=&d->areas[i]; if(x>=a->x && y>=a->y && x-a->x<a->cols && y-a->y<a->rows) return km_pane_by_id(a->pane);
        }
        return NULL;
    }
    int number=key>='0' && key<='9'?(int)key-'0':key>='a' && key<='z'?(int)key-'a'+10:-1; const KmWindow *w=source(d,NULL);
    for(size_t i=0;number>=0 && w && i<w->panes.count;++i) if(km_window_pane_index(w,w->panes.items[i])==number) return w->panes.items[i];
    return NULL;
}
static void panes_key(KmPane *p, KmClient *c, KmKey key, const KmMouse *m) {
    Panes *d=p->mode_data; if(key==27 || key=='q') { km_mode_close(p); return; }
    const KmPane *choice=chosen(d,key,m);
    if(!choice) { if(!d->ignores_keys && !km_key_is_mouse(key)) km_mode_close(p); return; }
    char *name=km_printf("%%%u",choice->id),*error=NULL; km_window_unzoom(p->window);
    KmCommandList *list=km_deferred_commands(d->template,&name,1,&error);
    if(list) { km_queue_append(c,list,NULL); km_commands_free(list); } else { *error=(char)toupper((unsigned char)*error); km_client_message(c,-1,error); km_free(error); }
    km_free(name); km_mode_close(p);
}
const KmMode km_panes_mode={.name="panes-mode",.hides_border_status=true,.no_stack=true,.open=panes_open,.close=panes_close,.resize=panes_resize,.key=panes_key};
