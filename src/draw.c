/* SPDX-License-Identifier: MIT */
/* Puts together what a client shows. This first version knows panes, plain borders, the status
 * line and messages; compose.c takes over the rest. */
#include "model.h"
#include "prompt.h"
#include <string.h>

static void copy_screen(KmFrame *f, const KmScreen *s, const KmPalette *palette, int x, int y, unsigned cols, unsigned rows) {
    unsigned top=km_grid_history(s->grid);
    for(unsigned r=0;r<rows && r<s->rows;++r) for(unsigned i=0;i<cols && i<s->cols;++i) {
        int fx=x+(int)i,fy=y+(int)r; if(fx<0 || fy<0 || fx>=(int)f->cols || fy>=(int)f->rows) continue;
        KmCell c; km_grid_get(s->grid,i,top+r,&c); c.link=0;
        if(palette) {
            c.fg=c.fg==KM_COLOUR_DEFAULT?palette->fg:km_palette_get(palette,c.fg)==KM_COLOUR_NONE?c.fg:km_palette_get(palette,c.fg);
            c.bg=c.bg==KM_COLOUR_DEFAULT?palette->bg:km_palette_get(palette,c.bg)==KM_COLOUR_NONE?c.bg:km_palette_get(palette,c.bg);
        }
        *km_frame_cell(f,(unsigned)fx,(unsigned)fy)=c;
    }
}
void km_client_draw(KmClient *c) {
    KmWindow *w=c->session->current->window; KmPane *active=w->active; if(!active) return;
    if(!c->frame) { c->frame=km_frame_new(c->cols,c->rows); c->redraw=true; }
    /* Under a prompt or message that freezes the panes only the status line is drawn again. */
    bool still=km_client_frozen(c) && !c->redraw && c->frame->cols==c->cols && c->frame->rows==c->rows;
    if(!still) km_frame_resize(c->frame,c->cols,c->rows);
    KmFrame *f=c->frame;
    int row=km_status_row(c); unsigned lines=km_client_status_lines(c); int top=row==0?(int)lines:0;
    unsigned view=km_client_view_rows(c); KmScreen *shown=NULL; int shown_x=0,shown_y=0;
    KmCell line=KM_CELL_DEFAULT; line.size=3; memcpy(line.text,"\u2502",3);
    for(unsigned y=0;!still && y<view && y<w->rows;++y) for(unsigned x=0;x<f->cols && x<w->cols;++x) *km_frame_cell(f,x,y+(unsigned)top)=line;
    for(size_t i=0;!still && i<w->panes.count;++i) {
        KmPane *p=w->panes.items[i]; if(!p->visible) continue;
        copy_screen(f,km_pane_shown(p),&p->palette,p->x,p->y+top,p->cols,p->y+(int)p->rows>(int)view?view-(unsigned)p->y:p->rows);
        KmScreen *prompt=km_pane_prompt_screen(p); int y=row==0?p->y:p->y+(int)p->rows-1;
        if(prompt && y>=0 && y<(int)view) copy_screen(f,prompt,NULL,p->x,y+top,p->cols,1);
        if(prompt && p==active) { shown=prompt; shown_x=p->x; shown_y=y; } else km_screen_free(prompt);
    }
    if(row>=0) { km_status_update(c); for(unsigned i=0;i<lines;++i) copy_screen(f,c->status[i],NULL,0,row+(int)i,c->cols,1); }
    const KmScreen *s=km_pane_shown(active); f->progress=s->progress; f->progress_value=s->progress_value;
    f->mode=s->mode; f->cursor_visible=(s->mode&KM_MODE_CURSOR)!=0;
    int cx=active->x+(int)(s->cx<active->cols?s->cx:active->cols-1),cy=active->y+(int)s->cy;
    if(shown) { s=shown; f->cursor_visible=true; cx=shown_x+(int)s->cx; cy=shown_y; }
    if(cx>=0 && cy>=0 && cx<(int)f->cols && cy<(int)view) { f->cx=(unsigned)cx; f->cy=(unsigned)(cy+top); } else f->cursor_visible=false;
    f->cursor_style=s->cursor_style; f->cursor_blinking=(s->mode&KM_MODE_CURSOR_BLINKING)!=0; f->cursor_colour=s->cursor_colour;
    if(km_options_number(c->session->options,"mouse")) f->mode=(f->mode&~(uint32_t)KM_MODES_MOUSE)|(s->mode&KM_MODE_MOUSE_ALL?KM_MODE_MOUSE_ALL:KM_MODE_MOUSE_BUTTON);
    unsigned at; KmScreen *message=km_status_message(c,&at);
    if(message) { copy_screen(f,message,NULL,0,(int)at,c->cols,1); f->cursor_visible=false; }
    KmScreen *prompt=km_status_prompt(c,&at);
    if(prompt && !message) {
        copy_screen(f,prompt,NULL,0,(int)at,c->cols,1); f->cx=prompt->cx; f->cy=at; f->cursor_visible=true;
        f->cursor_style=prompt->cursor_style; f->cursor_blinking=(prompt->mode&KM_MODE_CURSOR_BLINKING)!=0; f->cursor_colour=prompt->cursor_colour;
    }
    km_screen_free(prompt); km_screen_free(message); km_screen_free(shown);
    int32_t theme[KM_THEME_COLOURS]; km_client_theme_colours(c,theme);
    for(size_t i=0;i<(size_t)f->cols*f->rows;++i) {
        int32_t *parts[]={&f->cells[i].fg,&f->cells[i].bg,&f->cells[i].us};
        for(unsigned k=0;k<3;++k) if(*parts[k]>=0 && *parts[k]&KM_COLOUR_THEME) {
            unsigned n=(unsigned)(*parts[k]&~KM_COLOUR_THEME); *parts[k]=n<KM_THEME_COLOURS?theme[n]:KM_COLOUR_DEFAULT;
        }
    }
    char *title=NULL;
    if(km_options_number(c->session->options,"set-titles")) {
        KmScope scope=km_scope(c,NULL,NULL,NULL); title=km_format_text(&scope,km_options_string(c->session->options,"set-titles-string"));
    }
    f->title=title; km_tty_draw(c->tty,f); f->title=NULL; km_free(title);
}
