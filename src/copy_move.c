/* SPDX-License-Identifier: ISC */
/* Moving the cursor and the view of copy mode, following window-copy.c of tmux 3.8a.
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
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static unsigned rows(const Copy *c) { return c->screen->rows; }
static bool by_rectangle(const Copy *c) { return c->selected && c->rectangle; }
unsigned copy_limit(const Copy *c, unsigned line, bool one_more) {
    return one_more || !copy_vi_keys(c)?copy_length(c,line):copy_line_limit(copy_grid(c),line);
}
void copy_set_cursor(Copy *c, unsigned x, unsigned y) {
    if(!c->rectangle && y<rows(c)) { unsigned most=copy_limit(c,copy_top(c)+y,false); if(x>most) x=most; }
    c->cx=x; c->cy=y;
}
void copy_stay_inside(Copy *c) {
    unsigned end=copy_history(c)+rows(c);
    if(copy_line(c)>=end) c->cy=end-1-copy_top(c);
}
static void set_top(Copy *c, unsigned line) { c->oy=copy_history(c)-line; } /* line is not below the history */
/* The first line of the view, or if that is below the history the end with the cursor there. */
static void go_to_top(Copy *c, unsigned line) {
    unsigned history=copy_history(c);
    if(line<history) { c->cy=0; set_top(c,line); return; }
    c->cy=line-history; c->oy=0; if(c->cy>=rows(c)) c->cy=rows(c)-1; /* a mark from before a resize */
}
void copy_go_to(Copy *c, unsigned x, unsigned line, bool quiet) {
    unsigned history=copy_history(c),n=km_grid_rows(copy_grid(c)),top=copy_top(c),before=c->oy; c->cx=x;
    if(line>=top && line<top+n) c->cy=line-top;
    else {
        unsigned gap=n/4,offset;
        if(line<n) { offset=0; c->cy=line; }
        else if(line>history+n-gap) { offset=history; c->cy=line-history; }
        else { offset=line+gap-n; c->cy=line-offset; }
        set_top(c,offset);
    }
    if(!quiet) copy_marks_scrolled(c);
    copy_select_update(c,false);
    if(c->oy!=before) km_pane_show_bar(c->pane);
}
void copy_go_line(Copy *c, const char *text) {
    int64_t line,history=copy_history(c);
    if(!km_number(text,-1,INT_MAX,&line,NULL)) return;
    copy_marks(c); /* these stay where they are on the screen, as in tmux */
    if(copy_numbers_absolute(c)) set_top(c,(unsigned)(line<=0?0:line>history+1?history:line-1));
    else c->oy=(unsigned)(line<0 || line>history?history:line);
    copy_select_update(c,false);
}
void copy_to_mark(Copy *c) {
    Place here={c->cx,copy_line(c)};
    copy_marks(c); c->cx=c->mark.x; go_to_top(c,c->mark.line);
    c->mark=here; c->show_mark=true; copy_select_update(c,false);
}

/* ---- up and down */
/* The column that the cursor should have in later lines, if it is not only there because this line is short. */
static void remember_column(Copy *c) {
    unsigned length=copy_length(c,copy_line(c));
    if(c->cx!=length) { c->last_cx=c->cx; c->last_length=length; }
}
/* Where the end of the line is, if the cursor should be there: it was at the end before, or the line is too short. */
static bool belongs_at_end(const Copy *c, unsigned *end) {
    *end=copy_length(c,copy_line(c));
    return (c->cx>=c->last_length && c->cx!=*end) || c->cx>*end;
}
void copy_scroll_up(Copy *c, unsigned n) {
    if(n>c->oy) n=c->oy;
    if(!n) return;
    c->oy-=n; copy_stay_inside(c); km_pane_show_bar(c->pane); copy_marks_scrolled(c); copy_select_update_view(c);
}
void copy_scroll_down(Copy *c, unsigned n) {
    unsigned history=copy_history(c); if(n>history) return;
    if(c->oy>history-n) n=history-c->oy;
    if(!n) return;
    c->oy+=n; km_pane_show_bar(c->pane); copy_marks_scrolled(c); copy_select_update_view(c);
}
/* The rest of moving to another line: the column, and the whole line when selecting by lines. */
static void arrive(Copy *c, bool free_column) {
    unsigned end;
    if(free_column && belongs_at_end(c,&end)) { copy_set_cursor(c,end,c->cy); copy_select_update(c,false); }
    if(c->lines==LINES_NONE) return;
    unsigned x=c->lines==LINES_UP?0:c->rectangle?km_grid_cols(copy_grid(c)):copy_length(c,copy_line(c));
    copy_set_cursor(c,x,c->cy); copy_select_update(c,false);
}
void copy_up(Copy *c, bool scroll) {
    bool free_column=!by_rectangle(c); unsigned line=copy_line(c);
    if(free_column) remember_column(c);
    if(c->lines==LINES_DOWN && line==c->start.line) copy_other_end(c);
    if(scroll && copy_vi_keys(c) && c->cy<rows(c)-1) copy_set_cursor(c,c->cx,c->cy+1); /* stays on its line */
    if(scroll || !c->cy) { if(free_column) c->cx=c->last_cx; copy_scroll_down(c,1); }
    else { copy_set_cursor(c,free_column?c->last_cx:c->cx,c->cy-1); copy_select_update(c,false); }
    arrive(c,free_column);
}
void copy_down(Copy *c, bool scroll) {
    bool free_column=!by_rectangle(c); unsigned line=copy_line(c);
    if(free_column) remember_column(c);
    if(c->lines==LINES_UP && line==c->end.line) copy_other_end(c);
    if(scroll && copy_vi_keys(c) && c->cy) copy_set_cursor(c,c->cx,c->cy-1);
    if(scroll || c->cy==rows(c)-1) { if(free_column) c->cx=c->last_cx; copy_scroll_up(c,1); }
    else { copy_set_cursor(c,free_column?c->last_cx:c->cx,c->cy+1); copy_stay_inside(c); copy_select_update(c,false); }
    arrive(c,free_column);
}
/* The view moves over the text. The cursor stays where it is on the screen, unless the text ends there. */
static void slide_up(Copy *c, unsigned n) {
    unsigned history=copy_history(c);
    if(n<=history-c->oy) { c->oy+=n; return; }
    c->oy=history; c->cy=c->cy<n?0:c->cy-n;
}
static void slide_down(Copy *c, unsigned n) {
    if(c->oy>=n) { c->oy-=n; copy_stay_inside(c); return; }
    unsigned last=km_grid_rows(copy_grid(c))-1;
    c->oy=0; c->cy=n>last || c->cy+n>last?last:c->cy+n;
}
static void column_after_slide(Copy *c) { unsigned end; if(!by_rectangle(c) && belongs_at_end(c,&end)) copy_end_of_line(c); }
static unsigned page(const Copy *c, bool half) { unsigned n=rows(c); return n<=2?1:half?n/2:n-2; }
void copy_page_up(Copy *c, bool half) {
    remember_column(c); c->cx=c->last_cx;
    slide_up(c,page(c,half)); column_after_slide(c);
    copy_marks_scrolled(c); copy_select_update(c,false); km_pane_show_bar(c->pane);
}
bool copy_page_down(Copy *c, bool half, bool leave) {
    remember_column(c); c->cx=c->last_cx;
    slide_down(c,page(c,half)); column_after_slide(c);
    if(leave && !c->oy && !c->selected) return true;
    copy_marks_scrolled(c); copy_select_update(c,false); km_pane_show_bar(c->pane);
    return false;
}
void copy_slide(Copy *c, int64_t n) {
    remember_column(c); c->cx=c->last_cx;
    if(n>=0) slide_up(c,n>UINT_MAX?UINT_MAX:(unsigned)n); else slide_down(c,-n>UINT_MAX?UINT_MAX:(unsigned)-n);
    c->follows=FOLLOWS_NOTHING; column_after_slide(c);
}

/* ---- with a reader. The cursor goes where the reader is, and the view follows line by line, so that a
 * selection and the column behave as if somebody had pressed the key for one line many times. */
static Reader reader(const Copy *c, unsigned x) { return (Reader){copy_grid(c),x,copy_line(c)}; }
static void follow_up(Copy *c, const Reader *r) {
    unsigned top=copy_top(c),y=r->line<top?0:r->line-top;
    for(unsigned n=r->line<top?top-r->line:0;n;--n) copy_up(c,true);
    copy_set_cursor(c,r->x,y); copy_select_update(c,false);
}
static void follow_down(Copy *c, const Reader *r, bool no_reset) {
    unsigned top=copy_top(c),y=r->line<top?0:r->line-top,last=km_grid_rows(copy_grid(c))-1;
    for(unsigned n=y>last?y-last:0;n;--n) copy_down(c,true);
    copy_set_cursor(c,r->x,y>last?last:y); copy_select_update(c,no_reset);
}
void copy_left(Copy *c) { Reader r=reader(c,c->cx); reader_left(&r,true); follow_up(c,&r); }
void copy_right(Copy *c, bool all) { Reader r=reader(c,c->cx); reader_right(&r,true,all,!copy_vi_keys(c)); follow_down(c,&r,false); }
void copy_start_of_line(Copy *c) { Reader r=reader(c,c->cx); reader_start_of_line(&r,true); follow_up(c,&r); }
void copy_indentation(Copy *c) { Reader r=reader(c,c->cx); reader_indentation(&r); follow_up(c,&r); }
void copy_end_of_line(Copy *c) {
    Reader r=reader(c,c->cx); bool all=by_rectangle(c);
    reader_end_of_line(&r,true,all); if(!all) r.x=copy_limit(c,r.line,false);
    follow_down(c,&r,false);
}
void copy_next_word(Copy *c, const char *separators) { Reader r=reader(c,c->cx); reader_next_word(&r,separators); follow_down(c,&r,false); }
static Reader word_end(const Copy *c, const char *separators) {
    Reader r=reader(c,c->cx); bool vi=copy_vi_keys(c);
    if(vi && !reader_on_space(&r)) reader_right(&r,false,false,false);
    reader_next_word_end(&r,separators);
    if(vi) reader_left(&r,true);
    return r;
}
void copy_next_word_end(Copy *c, const char *separators, bool no_reset) { Reader r=word_end(c,separators); follow_down(c,&r,no_reset); }
Place copy_word_end(const Copy *c, const char *separators) { Reader r=word_end(c,separators); return (Place){r.x,r.line}; }
Place copy_word_start(const Copy *c, const char *separators) {
    Reader r=reader(c,c->cx); reader_previous_word(&r,separators,false,true); return (Place){r.x,r.line};
}
void copy_previous_word(Copy *c, const char *separators, bool already) {
    Reader r=reader(c,c->cx); reader_previous_word(&r,separators,already,!copy_vi_keys(c)); follow_up(c,&r);
}
void copy_do_jump(Copy *c, Jump kind) {
    bool back=kind==JUMP_BACK_TO || kind==JUMP_BACK_AFTER; Reader r=reader(c,back?c->cx:c->cx+(kind==JUMP_BEFORE?2:1));
    if(kind==JUMP_NONE) return;
    if(back) reader_left(&r,false);
    if(kind==JUMP_BACK_AFTER) reader_left(&r,false);
    if(!(back?reader_jump_back(&r,&c->jump_to):reader_jump(&r,&c->jump_to))) return;
    if(kind==JUMP_BEFORE) reader_left(&r,true);
    if(kind==JUMP_BACK_AFTER) reader_right(&r,true,false,!copy_vi_keys(c));
    if(back) follow_up(c,&r); else follow_down(c,&r,false);
}

/* ---- paragraphs, prompts and brackets */
void copy_paragraph_up(Copy *c) {
    unsigned line=copy_line(c);
    while(line && !copy_length(c,line)) --line;
    while(line && copy_length(c,line)) --line;
    copy_go_to(c,0,line,false);
}
void copy_paragraph_down(Copy *c) {
    unsigned line=copy_line(c),last=copy_history(c)+rows(c)-1;
    while(line<last && !copy_length(c,line)) ++line;
    while(line<last && copy_length(c,line)) ++line;
    copy_go_to(c,copy_length(c,line),line,false);
}
void copy_prompt(Copy *c, bool down, bool output) {
    const KmGrid *g=copy_grid(c); unsigned line=copy_line(c),end=down?copy_history(c)+km_grid_rows(g)-1:0,flag=output?KM_LINE_OUTPUT:KM_LINE_PROMPT;
    do {
        if(line==end) return;
        line+=down?1:-1u;
    } while(!(km_grid_line_flags(g,line)&flag));
    copy_marks(c); c->cx=0; go_to_top(c,line); copy_select_update(c,false);
}
/* The character if it is a single byte, or 0. */
static char byte_at(const Copy *c, unsigned x, unsigned line) {
    KmCell cell; km_grid_get(copy_grid(c),x,line,&cell);
    return cell.size==1 && !(cell.flags&KM_CELL_PADDING)?*cell.text:0;
}
static const char opening[]="{[(",closing[]="}])";
static const char *bracket(const char *set, char byte) { return byte?strchr(set,byte):NULL; }
void copy_bracket_back(Copy *c) {
    unsigned x=c->cx,line=copy_line(c);
    if(!copy_length(c,line)) return;
    char found=byte_at(c,x,line); const char *at=bracket(closing,found);
    if(!at && !c->vi && x) { found=byte_at(c,--x,line); at=bracket(closing,found); }
    if(!at) { if(!c->vi) copy_previous_word(c,closing,true); return; }
    char other=opening[at-closing];
    for(unsigned depth=1;depth;) {
        if(!x) {
            do { if(!line) return; x=copy_length(c,--line); } while(!x);
        }
        char byte=byte_at(c,--x,line);
        if(byte==found) ++depth; else if(byte==other) --depth;
    }
    copy_go_to(c,x,line,false);
}
bool copy_bracket_forward(Copy *c) {
    const KmGrid *g=copy_grid(c); unsigned x=c->cx,line=copy_line(c),end=copy_length(c,line),last=copy_history(c)+km_grid_rows(g)-1;
    if(!end) return false;
    char found; const char *at;
    for(bool tried=false;;) {
        found=byte_at(c,x,line);
        /* With vi keys a closing bracket goes to the opening one, if there is one. */
        if(c->vi && bracket(closing,found)) {
            Place here={c->cx,copy_line(c)}; copy_go_to(c,x,line,false);
            for(unsigned n=c->repeat;n;--n) { unsigned cx=c->cx,was=copy_line(c); copy_bracket_back(c); if(cx==c->cx && was==copy_line(c)) break; }
            if(bracket(closing,byte_at(c,c->cx,copy_line(c)))) copy_go_to(c,here.x,here.line,false);
            return false;
        }
        if((at=bracket(opening,found))) break;
        if(!c->vi) {
            if(tried || x>end) { copy_next_word_end(c,opening,false); return true; }
            ++x; tried=true; continue;
        }
        if(x++<=end) continue;
        if(line==last || !copy_wrapped(g,line) || km_grid_line_size(g,line)>km_grid_cols(g)) return true;
        x=0; end=copy_length(c,++line);
    }
    char other=closing[at-opening];
    for(unsigned depth=1;depth;) {
        if(x>end) {
            if(line==last) return true;
            x=0; end=copy_length(c,++line);
        } else ++x;
        char byte=byte_at(c,x,line);
        if(byte==found) ++depth; else if(byte==other) --depth;
    }
    copy_go_to(c,x,line,false);
    return true;
}
