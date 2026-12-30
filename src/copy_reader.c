/* SPDX-License-Identifier: ISC */
/* A cursor that walks over a grid, following grid-reader.c of tmux 3.8a.
 *
 * Copyright (c) 2020 Anindya Mukherjee <anindya49@hotmail.com>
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
#include "utf8.h"
#include <string.h>

static unsigned last_line(const KmGrid *g) { return km_grid_history(g)+km_grid_rows(g)-1; }
static bool padding(const KmGrid *g, unsigned x, unsigned line) { KmCell c; km_grid_get(g,x,line,&c); return c.flags&KM_CELL_PADDING; }
/* To the first cell of a wide character. */
static unsigned to_character(const KmGrid *g, unsigned x, unsigned line) { while(x && padding(g,x,line)) --x; return x; }

unsigned copy_line_limit(const KmGrid *g, unsigned line) {
    unsigned x=km_grid_line_length(g,line);
    return x?to_character(g,x-1,line):0;
}
static bool in_text(const char *set, const KmCell *c) {
    KmCell one;
    for(size_t left=strlen(set),used;left && (used=km_utf8_next_codepoint(set,left,&one))>0;set+=used,left-=used)
        if(one.size==c->size && !memcmp(one.text,c->text,one.size)) return true;
    return false;
}
unsigned copy_in_set(const KmGrid *g, unsigned x, unsigned line, const char *set) {
    bool space=strchr(set,' ')!=NULL,blank=space || strchr(set,'\t'); KmCell c;
    km_grid_get(g,x,line,&c);
    if(c.flags&KM_CELL_PADDING) {
        if(!blank || !x) return 0;
        unsigned first=x;
        do km_grid_get(g,--first,line,&c); while(first && c.flags&KM_CELL_PADDING);
        return c.flags&KM_CELL_TAB || (space && km_utf8_is_space(c.text,c.size))?c.width-(x-first):0;
    }
    if(blank && c.flags&KM_CELL_TAB) return c.width;
    if(space && km_utf8_is_space(c.text,c.size)) return c.width?c.width:1;
    return in_text(set,&c);
}
unsigned reader_length(const Reader *r) { return km_grid_line_length(r->grid,r->line); }
static unsigned in_set(const Reader *r, const char *set) { return copy_in_set(r->grid,r->x,r->line,set); }
static unsigned space_width(const Reader *r) { return in_set(r,"\t "); }
bool reader_on_space(const Reader *r) { return space_width(r)!=0; }

static void down(Reader *r) { if(r->line<last_line(r->grid)) ++r->line; r->x=to_character(r->grid,r->x,r->line); }
static void up(Reader *r) { if(r->line) --r->line; r->x=to_character(r->grid,r->x,r->line); }
void reader_right(Reader *r, bool wrap, bool all, bool one_more) {
    unsigned end=all?km_grid_cols(r->grid):one_more?reader_length(r):copy_line_limit(r->grid,r->line);
    if(wrap && r->x>=end && r->line<last_line(r->grid)) { r->x=0; down(r); }
    else if(r->x<end) for(++r->x;r->x<end && padding(r->grid,r->x,r->line);) ++r->x;
}
void reader_left(Reader *r, bool wrap) {
    r->x=to_character(r->grid,r->x,r->line);
    if(r->x) --r->x;
    else if(r->line && (wrap || copy_wrapped(r->grid,r->line-1))) { up(r); reader_end_of_line(r,false,false); }
}
void reader_start_of_line(Reader *r, bool wrap) {
    while(wrap && r->line && copy_wrapped(r->grid,r->line-1)) --r->line;
    r->x=0;
}
void reader_end_of_line(Reader *r, bool wrap, bool all) {
    while(wrap && r->line<last_line(r->grid) && copy_wrapped(r->grid,r->line)) ++r->line;
    r->x=all?km_grid_cols(r->grid):reader_length(r);
}

/* ---- words */
/* The last column to look at. Wrapped words are not broken up. */
static unsigned end_of(const Reader *r) { return copy_wrapped(r->grid,r->line)?km_grid_cols(r->grid)-1:reader_length(r); }
/* Goes on to the next line if the cursor is past the end of this one. False at the end of the grid. */
static bool inside(Reader *r, unsigned *end) {
    while(r->x>*end) {
        if(r->line==last_line(r->grid)) return false;
        r->x=0; down(r); *end=end_of(r);
    }
    return true;
}
/* Over all characters like the one here: separators, or neither those nor space. */
static void over_word(Reader *r, unsigned *end, const char *separators) {
    bool separator=in_set(r,separators);
    do ++r->x; while(inside(r,end) && !space_width(r) && (in_set(r,separators)!=0)==separator);
}
void reader_next_word(Reader *r, const char *separators) {
    unsigned end=end_of(r),width;
    if(!inside(r,&end)) return;
    if(!space_width(r)) over_word(r,&end,separators);
    while(inside(r,&end) && (width=space_width(r))) r->x+=width;
}
void reader_next_word_end(Reader *r, const char *separators) {
    unsigned end=end_of(r);
    while(inside(r,&end)) { if(!space_width(r)) { over_word(r,&end,separators); return; } ++r->x; }
}
void reader_previous_word(Reader *r, const char *separators, bool already, bool stop_at_end) {
    unsigned letters;
    if(already || space_width(r)) for(;;) {
        if(r->x) {
            --r->x;
            if(!space_width(r)) { letters=!in_set(r,separators); break; }
            continue;
        }
        if(!r->line) return;
        up(r); reader_end_of_line(r,false,false);
        if(stop_at_end && r->x) {
            Reader before=*r; --before.x;
            if(space_width(&before)) { letters=0; break; }
        }
    } else letters=!in_set(r,separators);
    Reader word;
    do {
        word=*r;
        if(!r->x) {
            if(!r->line || !copy_wrapped(r->grid,r->line-1)) break;
            up(r); reader_end_of_line(r,false,true);
        }
        if(r->x) --r->x;
    } while(!space_width(r) && letters!=in_set(r,separators));
    *r=word;
}

/* ---- to a character */
static bool same(const KmGrid *g, unsigned x, unsigned line, const KmCell *to) {
    KmCell c; km_grid_get(g,x,line,&c);
    if(c.flags&KM_CELL_PADDING) return false;
    if(c.flags&KM_CELL_TAB && to->size==1 && *to->text=='\t') return true;
    return c.size==to->size && !memcmp(c.text,to->text,c.size);
}
bool reader_jump(Reader *r, const KmCell *to) {
    unsigned x=r->x;
    for(unsigned line=r->line;line<=last_line(r->grid);++line,x=0) {
        for(unsigned end=km_grid_line_length(r->grid,line);x<end;++x) if(same(r->grid,x,line,to)) { r->x=x; r->line=line; return true; }
        if(!copy_wrapped(r->grid,line)) return false;
    }
    return false;
}
bool reader_jump_back(Reader *r, const KmCell *to) {
    unsigned x=r->x+1;
    for(unsigned line=r->line;;x=km_grid_line_length(r->grid,--line)) {
        for(;x;--x) if(same(r->grid,x-1,line,to)) { r->x=x-1; r->line=line; return true; }
        if(!line || !copy_wrapped(r->grid,line-1)) return false;
    }
}
/* The first character that is not blank; stays if there is none. */
void reader_indentation(Reader *r) {
    Reader at=*r; reader_start_of_line(&at,true);
    for(;at.line<=last_line(r->grid);++at.line) {
        unsigned end=reader_length(&at); KmCell c;
        for(at.x=0;at.x<end;++at.x) {
            km_grid_get(at.grid,at.x,at.line,&c);
            if((c.size!=1 || *c.text!=' ') && !(c.flags&(KM_CELL_TAB|KM_CELL_PADDING))) { *r=at; return; }
        }
        if(!copy_wrapped(r->grid,at.line)) return;
    }
}
