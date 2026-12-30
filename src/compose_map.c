/* SPDX-License-Identifier: ISC
 *
 * Follows screen-redraw.c and window-visible.c of tmux 3.8a.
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
#include "compose_internal.h"
#include <string.h>

/* A window place, if the client shows it. One column and row after the window count too: the border of
 * the last panes is there. */
static MapCell *window_cell(Map *m, int64_t x, int64_t y) {
    const KmScene *s=m->scene;
    if(x<0 || y<0 || x>s->window_cols || y>s->window_rows || x<(int)s->view_x || y<(int)s->view_y) return NULL;
    x-=(int)s->view_x; y-=(int)s->view_y;
    if(x>=m->cols || y>=m->view_rows) return NULL;
    return &m->cells[((size_t)y+m->top)*m->cols+(size_t)x];
}
/* Cuts a run of columns or rows to what the client shows, so that huge panes cost nothing. */
static void clip(int64_t *from, int64_t *to, int64_t start, unsigned count) {
    int64_t first=start>0?start:0; /* a view can start before the window */
    if(*from<first) *from=first;
    if(*to>=start+count) *to=start+count-1;
}

static void mark_inside(Map *m, unsigned pane) {
    const KmScene *s=m->scene; const KmScenePane *p=&s->panes[pane];
    int64_t x0=p->x,x1=x0+p->cols-1,y0=p->y,y1=y0+p->rows-1;
    if(p->floating) { clip(&x0,&x1,0,s->window_cols); clip(&y0,&y1,0,s->window_rows); }
    clip(&x0,&x1,(int)s->view_x,m->cols); clip(&y0,&y1,(int)s->view_y,m->view_rows);
    if(x1>s->window_cols) x1=s->window_cols;
    for(int64_t y=y0;y<=y1;++y) {
        MapCell *c=x0<=x1?window_cell(m,x0,y):NULL; /* the rest of the row is there as well */
        if(c) for(int64_t x=x0;x<=x1;++x) *c++=(MapCell){.kind=MAP_PANE,.owner=(uint16_t)pane,.at={(int32_t)(x-p->x),(int32_t)(y-p->y)}};
    }
}
static unsigned bar_columns(const KmScenePane *p) {
    if(!p->bar.width) return 0;
    unsigned n=p->bar.width+p->bar.pad;
    if(p->bar.overlay && n>p->cols) n=p->bar.width<p->cols?p->bar.width:p->cols;
    return n;
}
static void mark_bar(Map *m, unsigned pane) {
    const KmScenePane *p=&m->scene->panes[pane]; int64_t n=bar_columns(p);
    if(!n) return;
    int64_t first=p->bar.left?(int64_t)p->x-(p->bar.overlay?0:n):p->x+(int64_t)p->cols-(p->bar.overlay?n:0);
    int64_t x0=first,x1=first+n-1,y0=p->y,y1=y0+p->rows-1;
    clip(&x0,&x1,(int)m->scene->view_x,m->cols); clip(&y0,&y1,(int)m->scene->view_y,m->view_rows);
    for(int64_t y=y0;y<=y1;++y) for(int64_t x=x0;x<=x1;++x) {
        MapCell *c=window_cell(m,x,y);
        if(c) *c=(MapCell){.kind=MAP_BAR,.owner=(uint16_t)pane,.at={(int32_t)(x-first),(int32_t)(y-p->y)}};
    }
}

/* Lines of tiled panes join. A floating pane joins only with itself and hides the rest. */
static void mark_border(Map *m, int64_t x, int64_t y, unsigned pane, unsigned lines, bool above, bool below) {
    const KmScenePane *p=&m->scene->panes[pane]; MapCell *c=window_cell(m,x,y);
    if(!c) return;
    bool border=c->kind==MAP_BORDER;
    if(!p->floating && !border && c->kind!=MAP_EMPTY && c->kind!=MAP_OUTSIDE) return;
    if(!border || (p->floating && !map_beside(c,pane)))
        *c=(MapCell){.kind=MAP_BORDER,.owner=MAP_NOBODY,.beside={MAP_NOBODY,MAP_NOBODY,MAP_NOBODY,MAP_NOBODY}};
    if(below) c->beside.top=(uint16_t)pane;
    if(above) c->beside.bottom=(uint16_t)pane;
    if(lines&(MAP_UP|MAP_DOWN)) {
        if(x<p->x) c->beside.right=(uint16_t)pane;
        else if(x>=p->x+(int64_t)p->cols) c->beside.left=(uint16_t)pane;
    }
    c->lines|=(uint8_t)lines;
}
static void mark_arrow(Map *m, int64_t x, int64_t y) {
    MapCell *c=window_cell(m,x,y);
    if(c && c->kind==MAP_BORDER) c->arrow=true;
}
static void mark_borders(Map *m, unsigned pane) {
    const KmScene *s=m->scene; const KmScenePane *p=&s->panes[pane];
    if(p->floating && p->lines==KM_LINES_NONE) return;
    int64_t bar=p->bar.overlay?0:bar_columns(p),cols=s->window_cols,rows=s->window_rows;
    int64_t left=(int64_t)p->x-1-(p->bar.left?bar:0),right=p->x+(int64_t)p->cols+(p->bar.left?0:bar);
    int64_t top=(int64_t)p->y-1,bottom=p->y+(int64_t)p->rows;
    bool at_left=left>=0,at_top=top>=0,at_right,at_bottom;
    if(p->floating) {
        at_right=right<cols; at_bottom=bottom<rows;
        if(left<0) left=0;
        if(right>=cols) right=cols-1;
        if(top<0) top=0;
        if(bottom>=rows) bottom=rows-1;
    } else {
        at_right=right<=cols; at_bottom=bottom<=rows;
        /* The status line of the pane below is there, or its own is and belongs to the one above. */
        if(p->status==KM_BORDER_STATUS_TOP && bottom<rows) at_bottom=false;
        else if(p->status==KM_BORDER_STATUS_BOTTOM) at_top=false;
    }
    int64_t x0=left,x1=right,y0=top,y1=bottom;
    clip(&x0,&x1,(int)s->view_x,m->cols); clip(&y0,&y1,(int)s->view_y,m->view_rows);
    for(int side=0;side<2;++side) for(int64_t x=x0;(side?at_bottom:at_top) && x<=x1;++x)
        mark_border(m,x,side?bottom:top,pane,(x>left?MAP_LEFT:0)|(x<right?MAP_RIGHT:0),!side,side);
    for(int side=0;side<2;++side) for(int64_t y=y0;(side?at_right:at_left) && y<=y1;++y)
        mark_border(m,side?right:left,y,pane,(y>top?MAP_UP:0)|(y<bottom?MAP_DOWN:0),false,false);

    if(p->status!=KM_BORDER_STATUS_OFF) {
        int64_t first=(int64_t)p->x+2,y=p->status==KM_BORDER_STATUS_TOP?top:bottom; x0=first; x1=right-1;
        clip(&x0,&x1,(int)s->view_x,m->cols);
        for(int64_t x=x0;x<=x1;++x) {
            MapCell *c=window_cell(m,x,y);
            if(!c || c->kind!=MAP_BORDER) continue;
            unsigned lines=c->lines;
            *c=(MapCell){.kind=MAP_STATUS,.owner=(uint16_t)pane,.lines=(uint8_t)lines,.at={(int32_t)(x-first),0}};
        }
    }
    if(s->indicators!=KM_INDICATE_ARROWS && s->indicators!=KM_INDICATE_BOTH) return;
    int64_t x=(int64_t)p->x+1,y=(int64_t)p->y+1;
    if(x>=left && x<=right) { mark_arrow(m,x,top); mark_arrow(m,x,bottom); }
    if(y>=top && y<=bottom) { mark_arrow(m,left,y); mark_arrow(m,right,y); }
}

static void mark_screen(Map *m, const KmSceneScreen *over, bool window) {
    int64_t x0=over->x,x1=x0+over->screen->cols-1,y0=over->y,y1=y0+over->screen->rows-1;
    if(window) { clip(&x0,&x1,(int)m->scene->view_x,m->cols); clip(&y0,&y1,(int)m->scene->view_y,m->view_rows); }
    else { clip(&x0,&x1,0,m->cols); clip(&y0,&y1,0,m->rows); }
    unsigned number=(unsigned)m->screen_count;
    m->screens[m->screen_count++]=*over;
    for(int64_t y=y0;y<=y1;++y) for(int64_t x=x0;x<=x1;++x) {
        MapCell *c=window?window_cell(m,x,y):&m->cells[(size_t)y*m->cols+(size_t)x];
        if(c) *c=(MapCell){.kind=MAP_SCREEN,.owner=(uint16_t)number,.at={(int32_t)(x-over->x),(int32_t)(y-over->y)}};
    }
}
static int64_t prompt_row(const Map *m, const KmScenePane *p) { return m->scene->status_top?p->y:p->y+(int64_t)p->rows-1; }
static bool has_prompt(const Map *m, const KmScenePane *p) { return p->prompt && p->cols && p->rows && prompt_row(m,p)<=INT32_MAX; }
static void mark_prompt(Map *m, const KmScenePane *p) {
    if(!has_prompt(m,p)) return;
    int64_t y=prompt_row(m,p);
    KmSceneScreen over={p->prompt,p->x,(int)y};
    mark_screen(m,&over,true);
}

/* Who gives a border its colours: with two panes and the indicator for it, half belongs to each. */
static unsigned style_owner(const KmScene *s, const MapCell *c, unsigned x, unsigned y, bool halves) {
    unsigned top=c->beside.top,bottom=c->beside.bottom,left=c->beside.left,right=c->beside.right;
    if(halves && s->halves_split==KM_SPLIT_LEFTRIGHT && left!=MAP_NOBODY && right!=MAP_NOBODY)
        return y<=s->window_rows/2?left:right;
    if(halves && s->halves_split==KM_SPLIT_TOPBOTTOM && top!=MAP_NOBODY && bottom!=MAP_NOBODY)
        return x<=s->window_cols/2?top:bottom;
    if(s->active>=0 && map_beside(c,(unsigned)s->active)) return (unsigned)s->active;
    return top!=MAP_NOBODY?top:bottom!=MAP_NOBODY?bottom:left!=MAP_NOBODY?left:right;
}

void map_build(Map *m, const KmScene *s) {
    size_t panes=s->pane_count<MAP_NOBODY?s->pane_count:MAP_NOBODY-1;
    *m=(Map){.scene=s,.cols=s->cols,.rows=s->rows};
    unsigned lines=s->status_lines<s->rows?s->status_lines:s->rows;
    m->view_rows=s->rows-lines; m->top=s->status_top?lines:0;
    m->cells=km_alloc(((size_t)m->cols*m->rows+1)*sizeof(*m->cells));
    m->screens=km_alloc((panes+s->menu_count+s->line_count+s->over_count+1)*sizeof(*m->screens));
    m->status_widths=km_alloc((panes+1)*sizeof(*m->status_widths));
    for(unsigned y=0;y<m->view_rows;++y) for(unsigned x=0;x<m->cols;++x)
        if(s->view_x+x<s->window_cols && s->view_y+y<s->window_rows)
            m->cells[(size_t)(y+m->top)*m->cols+x].kind=MAP_EMPTY;

    for(unsigned i=0;i<panes;++i) { mark_inside(m,i); mark_borders(m,i); mark_bar(m,i); }
    for(unsigned i=0;i<panes;++i) mark_prompt(m,&s->panes[i]);
    for(size_t i=0;i<s->menu_count && m->screen_count<MAP_NOBODY;++i) mark_screen(m,&s->menus[i],true);

    bool halves=s->halves && (s->indicators==KM_INDICATE_COLOUR || s->indicators==KM_INDICATE_BOTH);
    for(unsigned y=0;y<m->view_rows;++y) {
        MapCell *row=&m->cells[(size_t)(y+m->top)*m->cols]; int run=0;
        for(unsigned x=0;x<m->cols;++x) {
            MapCell *c=&row[x];
            bool same=x && c->kind==MAP_BAR && c[-1].kind==MAP_BAR && c[-1].owner==c->owner;
            run=same?run+1:0;
            /* As in tmux, padding is counted from the first column of the bar that can be seen. */
            if(c->kind==MAP_BAR) c->at.x=run;
            if(c->kind==MAP_BORDER) c->owner=(uint16_t)style_owner(s,c,(int)(s->view_x+x),(int)(s->view_y+y),halves);
            if(c->kind==MAP_STATUS && (unsigned)c->at.x>=m->status_widths[c->owner])
                m->status_widths[c->owner]=(unsigned)c->at.x+1;
        }
    }
    for(size_t i=0;i<s->line_count && m->screen_count<MAP_NOBODY;++i) mark_screen(m,&s->lines[i],false);
    for(size_t i=0;i<s->over_count && m->screen_count<MAP_NOBODY;++i) mark_screen(m,&s->over[i],false);
}
/* The same scene can come with new screens. */
void map_renew(Map *m, const KmScene *s) {
    size_t n=0; m->scene=s;
    for(size_t i=0;i<s->pane_count && n<m->screen_count;++i) if(has_prompt(m,&s->panes[i])) m->screens[n++].screen=s->panes[i].prompt;
    for(size_t i=0;i<s->menu_count && n<m->screen_count;++i) m->screens[n++].screen=s->menus[i].screen;
    for(size_t i=0;i<s->line_count && n<m->screen_count;++i) m->screens[n++].screen=s->lines[i].screen;
    for(size_t i=0;i<s->over_count && n<m->screen_count;++i) m->screens[n++].screen=s->over[i].screen;
}
void map_free(Map *m) { km_free(m->cells); km_free(m->screens); km_free(m->status_widths); }

bool map_covers(const KmScenePane *p, const KmScene *s, int x, int y) {
    bool plain=p->floating && p->lines==KM_LINES_NONE;
    int64_t cols=s->window_cols,top=p->y,bottom=top+p->rows,left=p->x,right=left+p->cols;
    int64_t bar=p->bar.overlay?0:bar_columns(p);
    if(plain) { --bottom; --right; }
    else {
        top=top>0?top-1:0;
        if(p->bar.left) left=left>bar?left-1-bar:0; else { left=left>0?left-1:0; right+=bar; }
    }
    if(y<top || y>bottom || (!p->floating && (y==top || y==bottom))) return false;
    if(right>=cols+(plain?0:1)) right=cols-1;
    return x>=left && x<=right;
}
