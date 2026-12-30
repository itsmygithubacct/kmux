/* SPDX-License-Identifier: ISC */
/* The selection of copy mode and what is copied, following window-copy.c and screen.c of tmux 3.8a.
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
#include "buffers.h"
#include "events.h"
#include <string.h>

static bool before(Place a, Place b) { return a.line<b.line || (a.line==b.line && a.x<b.x); }
static Place cursor(const Copy *c) { return (Place){c->cx,copy_line(c)}; }

/* ---- following the cursor */
/* The end of the selection that goes with the cursor. By words and lines it goes to the end of the word or line,
 * and the other end to where the first one began or ended, whichever is further away. no_reset leaves that out. */
static void follow(Copy *c, bool no_reset) {
    if(c->follows==FOLLOWS_NOTHING) return;
    Place to=cursor(c); bool start=c->follows==FOLLOWS_START;
    if(c->by!=SELECT_CHAR && !no_reset) {
        start=c->by==SELECT_WORD?before(to,c->origin):to.line<c->origin.line;
        if(start) c->end=c->first_end; else c->start=c->first_start;
        if(c->by==SELECT_LINE) {
            if(!start && to.line<c->first_end.line) to.line=c->first_end.line;
            to.x=start?0:copy_length(c,to.line);
        } else if(start) to=copy_word_start(c,c->separators?c->separators:"");
        else if(to.x>=copy_length(c,to.line) || !copy_in_set(copy_grid(c),to.x+1,to.line,"\t ")) to=copy_word_end(c,c->separators?c->separators:"");
    }
    if(start) c->start=to; else c->end=to;
}
/* Turns a place into a cell of the view. Says if it is above (-1) or below (1) it. */
static int into_view(const Copy *c, Place *p) {
    unsigned top=copy_top(c),rows=c->screen->rows;
    if(p->line<top) { if(!c->rectangle) p->x=0; p->line=0; return -1; }
    if(p->line>top+rows-1) { if(!c->rectangle) p->x=c->screen->cols-1; p->line=rows-1; return 1; }
    p->line-=top; return 0;
}
bool copy_select_set(Copy *c, bool no_reset) {
    follow(c,no_reset);
    Place from=c->start,to=c->end; int a=into_view(c,&from),b=into_view(c,&to);
    if(a==b && a) { if(c->selected) c->shown.hidden=true; return false; }
    unsigned width=copy_numbers_width(c),cols=c->screen->cols;
    c->selected=true; c->shown.hidden=false; c->shown.rectangle=c->rectangle; c->shown.clip=width>=cols?cols-1:width;
    c->shown.sx=copy_to_screen_x(c,from.x); c->shown.sy=from.line; c->shown.ex=copy_to_screen_x(c,to.x); c->shown.ey=to.line;
    return true;
}
bool copy_select_update(Copy *c, bool no_reset) { return (c->selected || c->lines!=LINES_NONE) && copy_select_set(c,no_reset); }
void copy_select_update_view(Copy *c) {
    if(c->follows!=FOLLOWS_NOTHING) { copy_select_update(c,false); return; }
    Place start=c->start,end=c->end; copy_select_update(c,true); c->start=start; c->end=end;
}
/* The end is not selected with emacs keys, whichever side it is on. */
bool copy_is_selected(const Copy *c, unsigned x, unsigned y) {
    if(!c->selected || c->shown.hidden || x<c->shown.clip) return false;
    unsigned sx=c->shown.sx,sy=c->shown.sy,ex=c->shown.ex,ey=c->shown.ey;
    if(y<(sy<ey?sy:ey) || y>(sy<ey?ey:sy)) return false;
    if(c->shown.rectangle) return ex<sx?x>=ex && x<=sx:x>=sx && x<=ex;
    if(sy<ey || (sy==ey && ex>=sx)) {
        if(y==sy && x<sx) return false;
        return y!=ey || x<=(c->vi || !ex?ex:ex-1);
    }
    if(y==ey && x<ex) return false;
    if(y!=sy) return true;
    return (sx || sy==ey) && x<=(c->vi?sx:sx-1);
}

/* ---- starting and changing it */
void copy_select_start(Copy *c) {
    c->start=c->end=cursor(c); c->follows=FOLLOWS_END;
    copy_select_set(c,false);
}
void copy_select_clear(Copy *c) {
    c->selected=false; c->shown.hidden=false; c->follows=FOLLOWS_NOTHING; c->lines=LINES_NONE; c->by=SELECT_CHAR;
    unsigned most=copy_limit(c,copy_line(c),c->rectangle);
    if(c->cx>most) copy_set_cursor(c,most,c->cy);
}
void copy_set_rectangle(Copy *c, bool on) {
    c->lines=LINES_NONE; c->rectangle=on;
    unsigned most=copy_limit(c,copy_line(c),on);
    if(c->cx>most) copy_set_cursor(c,most,c->cy);
    copy_select_update(c,false);
}
void copy_other_end(Copy *c) {
    if(!c->selected && c->lines==LINES_NONE) return;
    if(c->lines!=LINES_NONE) c->lines=c->lines==LINES_DOWN?LINES_UP:LINES_DOWN;
    c->follows=c->follows==FOLLOWS_END?FOLLOWS_START:FOLLOWS_END;
    Place to=c->follows==FOLLOWS_START?c->start:c->end; unsigned history=copy_history(c),top=copy_top(c),rows=c->screen->rows;
    copy_marks(c); c->cx=to.x;
    if(to.line<top) { c->oy=to.line<history?history-to.line:0; c->cy=0; }
    else if(to.line>top+rows) { unsigned last=history+rows-1; c->oy=to.line<last?last-to.line:0; c->cy=rows-1; }
    else c->cy=to.line-top;
    /* tmux takes the line just below the view for one inside it. The view has no such row, so go there. */
    if(c->cy>=rows) { c->cy=rows-1; if(c->oy) --c->oy; }
    unsigned most=copy_limit(c,copy_line(c),c->rectangle); if(c->cx>most) c->cx=most;
    copy_select_update(c,true);
}
static void set_separators(Copy *c, const char *text) { char *copy=km_strdup(text); km_free(c->separators); c->separators=copy; }
void copy_select_mode(Copy *c, SelectBy by, const char *separators) {
    c->by=by; if(by==SELECT_WORD) set_separators(c,separators);
    if(by!=SELECT_LINE || !c->selected) return;
    /* As if it had begun with select-line. */
    Place from=c->follows==FOLLOWS_START?c->end:c->start,a=c->start,b=c->end,here=cursor(c);
    if(before(b,a)) { a=c->end; b=c->start; }
    Reader start={copy_grid(c),a.x,a.line},end={copy_grid(c),b.x,b.line};
    reader_start_of_line(&start,true); reader_end_of_line(&end,true,false);
    c->rectangle=false; c->origin=from;
    c->start=c->first_start=(Place){start.x,start.line}; c->end=c->first_end=(Place){end.x,end.line};
    if(c->follows!=FOLLOWS_NOTHING && before(here,from)) {
        c->lines=LINES_UP; c->follows=FOLLOWS_START; copy_go_to(c,start.x,start.line,true);
    } else {
        c->lines=LINES_DOWN;
        if(c->follows!=FOLLOWS_NOTHING) { c->follows=FOLLOWS_END; copy_go_to(c,copy_limit(c,end.line,false),end.line,true); }
    }
    if(c->follows==FOLLOWS_NOTHING) copy_select_set(c,false);
}
void copy_select_line(Copy *c) {
    c->lines=LINES_DOWN; c->rectangle=false; c->by=SELECT_LINE; c->origin=cursor(c);
    copy_start_of_line(c);
    c->first_start=cursor(c); c->first_end.line=c->first_start.line;
    copy_select_start(c); copy_end_of_line(c);
    c->first_end.line=copy_line(c); c->first_end.x=copy_length(c,c->first_end.line);
}
void copy_select_word(Copy *c, const char *separators) {
    const KmGrid *g=copy_grid(c);
    c->lines=LINES_DOWN; c->rectangle=false; c->by=SELECT_WORD; c->origin=cursor(c); set_separators(c,separators);
    copy_previous_word(c,c->separators,false);
    Place word=cursor(c),next={word.x+1,word.line}; c->first_start=word;
    copy_select_start(c);
    if(copy_wrapped(g,next.line) && next.x>km_grid_cols(g)-1) { next.x=0; ++next.line; }
    /* A word of one character ends where it starts. */
    if(word.x>=copy_length(c,word.line) || !copy_in_set(g,next.x,next.line,"\t ")) copy_next_word_end(c,c->separators,true);
    else { copy_set_cursor(c,word.x,c->cy); copy_select_update(c,true); }
    c->first_end=cursor(c);
    if(c->origin.line>c->first_end.line) c->origin=c->first_end;
    else if(c->origin.x>c->first_end.x) c->origin.x=c->first_end.x;
}

/* ---- the text */
/* Cells from x to end of one line, and a newline unless the line goes on in the next one. */
static void add_line(const Copy *c, KmBuf *out, unsigned line, unsigned x, unsigned end) {
    const KmGrid *g=copy_grid(c); unsigned size=km_grid_line_size(g,line); KmCell cell;
    if(x>end) return;
    bool wrapped=copy_wrapped(g,line) && size<=km_grid_cols(g); unsigned last=wrapped?size:copy_length(c,line);
    if(end>last) end=last;
    for(;x<end;++x) {
        km_grid_get(g,x,line,&cell); if(cell.flags&KM_CELL_PADDING) continue;
        const char *drawn=cell.size==1 && cell.attr&KM_ATTR_CHARSET && !(cell.flags&KM_CELL_TAB)?km_acs_utf8((uint8_t)*cell.text):NULL;
        if(cell.flags&KM_CELL_TAB) km_buf_add_byte(out,'\t');
        else if(drawn) km_buf_add_string(out,drawn);
        else km_buf_add(out,cell.text,cell.size);
    }
    if(!wrapped || end!=last) km_buf_add_byte(out,'\n');
}
bool copy_selection(Copy *c, KmBuf *out) {
    if(!c->selected && c->lines==LINES_NONE) return copy_match_text(c,out);
    const KmGrid *g=copy_grid(c); Place from=c->start,to=c->end; bool vi=copy_vi_keys(c);
    if(before(to,from)) { from=c->end; to=c->start; }
    unsigned total=copy_history(c)+km_grid_rows(g); if(to.line>=total) to.line=total-1;
    unsigned length=copy_length(c,to.line); if(to.x>length) to.x=length;
    /* The columns of the first line, those between, and the last one. Emacs keys leave out the last character. */
    unsigned first=from.x,start=0,end=c->screen->cols,last=vi?to.x+1:to.x;
    if(c->rectangle) {
        unsigned other=c->follows==FOLLOWS_END?c->start.x:c->end.x; /* the side without the cursor */
        if(other<c->cx) { first=start=other; last=end=vi?c->cx+1:c->cx; } else { first=start=c->cx; last=end=other+1; }
    }
    for(unsigned line=from.line;line<=to.line;++line) add_line(c,out,line,line==from.line?first:start,line==to.line?last:end);
    if(!km_buf_length(out)) return false;
    /* The newline at the end, unless vi keys selected it. */
    if((!vi || last<=length) && (!copy_wrapped(g,to.line) || last!=length)) --out->end;
    return true;
}
/* To the terminals that show the pane. */
static void to_clipboard(const Copy *c, const KmBuf *text) {
    if(!strcmp(km_options_choice(km_server.options,"set-clipboard"),"off")) return;
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *client=km_server.clients.items[i];
        if(client->tty && client->session && client->session->current && client->session->current->window==c->pane->window)
            km_tty_clipboard(client->tty,"",km_buf_data(text),km_buf_length(text));
    }
    km_notify("pane-set-clipboard",NULL,c->pane->window,c->pane,NULL);
}
void copy_to_buffer(Copy *c, const char *prefix, const KmBuf *text, bool buffer, bool clipboard) {
    if(clipboard) to_clipboard(c,text);
    if(buffer) km_buffers_add(prefix,km_buf_data(text),km_buf_length(text));
}
void copy_append(Copy *c) {
    KmBuf added={0},all={0}; char *error=NULL;
    if(copy_selection(c,&added)) {
        to_clipboard(c,&added);
        const KmBuffer *top=km_buffers_top(); char *name=top?km_strdup(top->name):NULL;
        if(top) km_buf_add(&all,top->data,top->size);
        km_buf_add(&all,km_buf_data(&added),km_buf_length(&added));
        km_buffers_set(name,km_buf_data(&all),km_buf_length(&all),&error); km_free(error); km_free(name);
    }
    km_buf_free(&added); km_buf_free(&all);
}
