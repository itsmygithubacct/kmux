/* SPDX-License-Identifier: ISC */
/* What copy mode shows: the text with its marks and selection, the position and line numbers, following
 * window-copy.c of tmux 3.8a.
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
#include "screen_draw.h"
#include <stdio.h>
#include <string.h>

static KmOptions *options(const Copy *c) { return c->pane->window->options; }

/* ---- line numbers */
Numbers copy_numbers(const Copy *c) {
    if(!c->numbers) return NUMBERS_OFF;
    Numbers n=(Numbers)km_options_number(options(c),"copy-mode-line-numbers");
    return c->numbers==2 && n==NUMBERS_OFF?NUMBERS_DEFAULT:n;
}
bool copy_numbers_absolute(const Copy *c) { return copy_numbers(c)>=NUMBERS_ABSOLUTE; }
unsigned copy_numbers_width(const Copy *c) {
    if(copy_numbers(c)==NUMBERS_OFF) return 0;
    unsigned digits=1; for(unsigned n=copy_history(c)+km_grid_rows(copy_grid(c))+1;n>=10;n/=10) ++digits;
    return digits<3?4:digits+1;
}
/* Columns left for the text. */
static unsigned content(const Copy *c, unsigned width) { return width>=c->screen->cols?1:c->screen->cols-width; }
unsigned copy_to_screen_x(const Copy *c, unsigned x) {
    unsigned width=copy_numbers_width(c); if(!width) return x;
    return x>=content(c,width)?c->screen->cols-1:width+x;
}
unsigned copy_from_screen_x(const Copy *c, unsigned x) {
    unsigned width=copy_numbers_width(c),n=content(c,width); if(!width) return x;
    return x<width?0:x-width>=n?n-1:x-width;
}
void copy_set_numbers(Copy *c, bool on, bool force) {
    c->numbers=!on?0:force && km_options_number(options(c),"copy-mode-line-numbers")==NUMBERS_OFF?2:1;
}
static unsigned number_of(const Copy *c, unsigned y) {
    Numbers kind=copy_numbers(c); unsigned from=kind==NUMBERS_DEFAULT?c->oy:c->cy;
    if(kind==NUMBERS_ABSOLUTE || (kind==NUMBERS_HYBRID && y==c->cy)) return copy_top(c)+y+1;
    return y>from?y-from:from-y;
}

/* ---- lines */
typedef struct {
    Copy *copy; KmScreen *screen; unsigned width,content; /* of the line numbers and the text */
    KmCell match,current,mark,line,selection; const uint8_t *marks;
    bool has_current; unsigned current_start,current_end; /* the match with the cursor, in cells of the view */
} Drawing;

static KmCell style(const Copy *c, const char *name, KmFormat *format) {
    KmStyle s; km_options_style_format(options(c),name,format,&s);
    s.cell.flags|=KM_CELL_NOPALETTE; return s.cell;
}
static void take_style(KmCell *c, const KmCell *style, bool inverse) { c->attr=style->attr; c->fg=inverse?style->bg:style->fg; c->bg=inverse?style->fg:style->bg; }
/* The match that the cursor is on, or with emacs keys just after. */
static void find_current(Drawing *d) {
    Copy *c=d->copy; unsigned at=c->cy*km_grid_cols(copy_grid(c))+c->cx;
    if(!d->marks) return;
    if(at && !copy_vi_keys(c) && c->searched_down) --at;
    d->has_current=copy_match_around(c,at,&d->current_start,&d->current_end);
}
static void decorate(const Drawing *d, KmCell *cell, unsigned x, unsigned y) {
    const Copy *c=d->copy; bool inverse=false; unsigned cols=km_grid_cols(copy_grid(c)),at=y*cols+x;
    if(y==c->cy) {
        if(d->line.fg!=KM_COLOUR_DEFAULT) cell->fg=d->line.fg;
        if(d->line.bg!=KM_COLOUR_DEFAULT) cell->bg=d->line.bg;
        cell->attr|=d->line.attr;
    }
    if(c->show_mark && copy_top(c)+y==c->mark.line) { inverse=x==c->mark.x; take_style(cell,&d->mark,inverse); }
    if(!d->marks || x>=cols || y>=km_grid_rows(copy_grid(c)) || !d->marks[at]) return;
    take_style(cell,d->has_current && at>=d->current_start && at<=d->current_end?&d->current:&d->match,inverse);
}
/* Writes at the cursor, with the look of the selection if it is there. */
static void put(const Drawing *d, KmCell cell) {
    KmScreen *s=d->screen;
    if(copy_is_selected(d->copy,s->cx,s->cy)) {
        KmCell chosen=d->selection;
        if(chosen.fg==KM_COLOUR_DEFAULT || chosen.fg==KM_COLOUR_TERMINAL) chosen.fg=cell.fg;
        if(chosen.bg==KM_COLOUR_DEFAULT || chosen.bg==KM_COLOUR_TERMINAL) chosen.bg=cell.bg;
        chosen.attr|=chosen.attr&KM_ATTR_NOATTR?cell.attr&KM_ATTR_CHARSET:cell.attr;
        chosen.size=cell.size; chosen.width=cell.width; memcpy(chosen.text,cell.text,sizeof(cell.text));
        chosen.flags=cell.flags; cell=chosen;
    }
    km_draw_cell(s,&cell);
}
static void draw_text(const Drawing *d, unsigned y) {
    const Copy *c=d->copy; KmScreen *s=d->screen; unsigned line=copy_top(c)+y; const KmCell blank=KM_CELL_DEFAULT; KmCell cell;
    km_draw_move(s,d->width,y,false);
    for(unsigned x=0;x<d->content;++x) {
        km_grid_get(copy_grid(c),x,line,&cell);
        if(x+cell.width>d->content) { put(d,blank); continue; } /* half of it would be outside */
        decorate(d,&cell,x,y);
        if(cell.flags&KM_CELL_PADDING) { /* without its character */
            if(s->cy!=y || s->cx>d->width+x) continue;
            km_draw_move(s,d->width+x,y,false);
            cell.flags&=(uint8_t)~KM_CELL_PADDING; cell.text[0]=' '; cell.size=cell.width=1; put(d,cell);
        } else if(cell.flags&KM_CELL_TAB) {
            unsigned n=cell.width; cell.flags&=(uint8_t)~KM_CELL_TAB; cell.text[0]=' '; cell.size=cell.width=1;
            while(n--) put(d,cell);
        } else put(d,cell);
    }
}
void copy_draw(Copy *c) {
    copy_stay_inside(c);
    KmScope scope=km_scope(NULL,NULL,NULL,c->pane); KmFormat *f=km_format_new(&scope); KmScreen *s=c->screen;
    Drawing d={.copy=c,.screen=s,.width=copy_numbers_width(c),.marks=copy_marks(c)}; const KmCell blank=KM_CELL_DEFAULT;
    d.content=d.width?content(c,d.width):s->cols;
    d.match=style(c,"copy-mode-match-style",f); d.current=style(c,"copy-mode-current-match-style",f);
    d.mark=style(c,"copy-mode-mark-style",f); d.line=style(c,"copy-mode-current-line-style",f);
    d.selection=style(c,"copy-mode-selection-style",f);
    KmCell position=style(c,"copy-mode-position-style",f),number=blank,current=blank;
    if(d.width) { number=style(c,"copy-mode-line-number-style",f); current=style(c,"copy-mode-current-line-number-style",f); }
    find_current(&d);
    km_screen_clear(s,0,0,s->cols,s->rows,KM_COLOUR_DEFAULT);
    for(unsigned y=0;y<s->rows;++y) {
        if(d.width) {
            char text[32]; snprintf(text,sizeof(text),"%*u ",(int)d.width-1,number_of(c,y));
            km_draw_move(s,0,y,false); km_screen_put_text(s,y==c->cy?&current:&number,text,(int)d.width);
        }
        draw_text(&d,y);
        const char *format=y || s->rows<2 || c->hide_position?"":km_options_string(options(c),"copy-mode-position-format");
        if(*format) {
            char *text=km_format_expand(f,format); km_draw_move(s,d.width,0,false);
            if(*text) km_styled_draw(s,&position,d.content,text,NULL,false);
            km_free(text);
        }
        if(y==c->cy && c->cx>=d.content) { /* the cursor is right of what fits */
            KmCell more=blank; more.text[0]='$'; km_draw_move(s,copy_to_screen_x(c,c->cx),y,false); put(&d,more);
        }
    }
    km_draw_move(s,copy_to_screen_x(c,c->cx),c->cy,false);
    ++s->revision; km_format_free(f); km_pane_redraw(c->pane);
}
