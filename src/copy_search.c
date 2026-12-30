/* SPDX-License-Identifier: ISC */
/* Searching in copy mode and marking what was found, following window-copy.c of tmux 3.8a.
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
#define _GNU_SOURCE
#include "copy_internal.h"
#include "utf8.h"
#include <ctype.h>
#include <regex.h>
#include <string.h>

/* A regular expression sees at most this many columns of a wrapped line. After ALL_MS only the view is searched. */
enum { LINE_COLUMNS=2000, ALL_MS=200 };
/* One search. A line is searched together with those it goes on in. Its text is made once, and most lines are
 * done after one look for the pattern in it. If each cell is one byte, that also says in which columns. */
typedef struct {
    const KmGrid *grid; unsigned cols,last; bool ignore_case,regex;
    KmScreen *pattern; unsigned width; KmBuf find; bool find_plain; regex_t compiled;
    unsigned line,rows; KmBuf text; bool plain; /* rows is 0 if there is no text yet */
    uint32_t *offsets; unsigned cells;          /* where each cell starts in the text; NULL until it is needed */
} Search;

static bool lowercase(const char *s) { for(;*s;++s) if(*s>='A' && *s<='Z') return false; return true; }
static unsigned columns(const char *text) {
    unsigned n=0; KmCell c;
    for(size_t left=strlen(text),used;left && (used=km_utf8_next_codepoint(text,left,&c))>0;text+=used,left-=used)
        if(c.size>1 || *c.text=='\t' || (*c.text>=' ' && *c.text<0x7f)) n+=c.width;
    return n;
}
/* False if there is nothing to search for or the expression is wrong. */
static bool begin(Search *s, const KmGrid *grid, const char *text, bool regex) {
    *s=(Search){.grid=grid,.cols=km_grid_cols(grid),.last=km_grid_history(grid)+km_grid_rows(grid)-1,.regex=regex,.ignore_case=lowercase(text)};
    KmCell style=KM_CELL_DEFAULT; s->width=columns(text);
    if(!s->width) { s->regex=false; return false; }
    if(s->width>KM_GRID_MAX) s->width=KM_GRID_MAX;
    s->pattern=km_screen_new(s->width,1,0); km_screen_put_text(s->pattern,&style,text,(int)s->width);
    /* A long pattern is looked for by its start. */
    s->find_plain=km_grid_add_text(s->pattern->grid,0,0,regex || s->width<LINE_COLUMNS?s->width:LINE_COLUMNS,&s->find);
    if(regex && regcomp(&s->compiled,km_buf_string(&s->find),REG_EXTENDED|(s->ignore_case?REG_ICASE:0))) { s->regex=false; return false; }
    return true;
}
static void end(Search *s) {
    if(s->regex) regfree(&s->compiled);
    km_screen_free(s->pattern); km_buf_free(&s->find); km_buf_free(&s->text); km_free(s->offsets);
}
/* The text of a line and those it goes on in, until there are this many columns. */
static void read_line(Search *s, unsigned line, unsigned wanted) {
    unsigned rows=1;
    for(unsigned have=s->cols;have<wanted && line+rows-1<s->last && copy_wrapped(s->grid,line+rows-1);have+=s->cols) ++rows;
    if(s->rows && s->line==line && s->rows==rows) return;
    if(!s->rows || s->line!=line || s->rows>rows) { km_buf_clear(&s->text); s->rows=0; s->plain=true; }
    size_t old=km_buf_length(&s->text);
    for(;s->rows<rows;++s->rows) if(!km_grid_add_text(s->grid,0,line+s->rows,s->cols,&s->text)) s->plain=false;
    s->line=line; km_free(s->offsets); s->offsets=NULL;
    if(!s->regex && s->ignore_case) {
        uint8_t *b=km_buf_data(&s->text);
        for(size_t i=old,n=km_buf_length(&s->text);i<n;++i) b[i]=(uint8_t)(b[i]|(b[i]>='A' && b[i]<='Z'?0x20:0));
    }
}

/* ---- text */
static bool same_cell(const Search *s, const KmCell *c, unsigned at) {
    KmCell want; km_grid_get(s->pattern->grid,at,0,&want);
    if(*want.text=='\t' && want.size==1 && c->flags&KM_CELL_TAB) return true;
    if(c->size!=want.size || c->width!=want.width) return false;
    if(s->ignore_case && c->size==1) return tolower((unsigned char)*c->text)==(unsigned char)*want.text;
    return !memcmp(c->text,want.text,c->size);
}
static bool text_at(const Search *s, unsigned line, unsigned x) {
    unsigned padding=0;
    for(unsigned i=0;i<s->width;++i) {
        unsigned at=x+i+padding,row=line; KmCell c;
        while(at>=s->cols && row<s->last && copy_wrapped(s->grid,row)) { at-=s->cols; ++row; }
        if(at-padding>=s->cols) return false;
        km_grid_get(s->grid,at,row,&c);
        if(c.flags&KM_CELL_TAB) padding+=c.width-1u;
        if(!same_cell(s,&c,i)) return false;
    }
    return true;
}
/* The first or last match that starts in these columns. */
static bool find_text(Search *s, unsigned line, unsigned first, unsigned last, bool backwards, unsigned *x) {
    if(first>=last) return false;
    size_t n=km_buf_length(&s->find);
    read_line(s,line,s->cols+(s->width<LINE_COLUMNS?s->width:LINE_COLUMNS));
    const uint8_t *text=km_buf_data(&s->text),*find=km_buf_data(&s->find); size_t length=km_buf_length(&s->text);
    const uint8_t *hit=memmem(text,length,find,n);
    if(!hit && !memchr(text,'\t',length)) return false;
    bool exact=s->plain && s->find_plain && s->width<LINE_COLUMNS;
    if(!exact) {
        if(backwards) { while(last>first) if(text_at(s,line,--last)) { *x=last; return true; } }
        else for(;first<last;++first) if(text_at(s,line,first)) { *x=first; return true; }
        return false;
    }
    bool found=false;
    if(first && (size_t)(hit-text)<first) hit=memmem(text+first,length-first,find,n);
    for(;hit && hit<text+last;hit=memmem(hit+1,length-(size_t)(hit+1-text),find,n)) {
        *x=(unsigned)(hit-text); found=true; if(!backwards) break;
    }
    return found;
}

/* ---- regular expressions */
static uint32_t offset_of(Search *s, unsigned cell) {
    if(s->plain) return cell;
    if(!s->offsets) {
        uint32_t at=0; s->cells=s->rows*s->cols; s->offsets=km_realloc(NULL,s->cells+1u,sizeof(*s->offsets));
        for(unsigned i=0;i<s->cells;++i) {
            KmCell c; km_grid_get(s->grid,i%s->cols,s->line+i/s->cols,&c);
            s->offsets[i]=at; at+=c.flags&KM_CELL_PADDING?0:c.flags&KM_CELL_TAB?1u:c.size;
        }
        s->offsets[s->cells]=at;
    }
    return s->offsets[cell];
}
/* The cell with this byte, looking from a cell on. After a wide character this is its right part. */
static unsigned cell_at(Search *s, unsigned from, size_t offset) {
    size_t length=km_buf_length(&s->text); const uint8_t *text=km_buf_data(&s->text); unsigned cells=s->rows*s->cols;
    if(offset>=length) return cells;
    if(s->plain) return (unsigned)offset;
    unsigned low=from,high=cells;
    while(low<high) { unsigned middle=low+(high-low)/2; if(offset_of(s,middle)<offset) low=middle+1; else high=middle; }
    /* Inside a character: tmux compares what is left of the text, and takes the first cell where that fits. */
    for(;low<cells;++low) {
        size_t at=offset_of(s,low);
        if(at==offset || !memcmp(text+at,text+offset,length-at)) return low;
    }
    return cells;
}
static bool match(const Search *s, size_t from, int flags, size_t *start, size_t *stop) {
    regmatch_t m;
    if(regexec(&s->compiled,(const char *)km_buf_data(&s->text)+from,1,&m,flags) || m.rm_so==m.rm_eo) return false;
    *start=from+(size_t)m.rm_so; *stop=from+(size_t)m.rm_eo;
    return true;
}
static bool find_regex(Search *s, unsigned line, unsigned first, unsigned last, unsigned *x, unsigned *width) {
    size_t a,b;
    if(first>=last) return false;
    read_line(s,line,first+LINE_COLUMNS); km_buf_string(&s->text);
    if(!match(s,offset_of(s,first),first?REG_NOTBOL:0,&a,&b)) return false;
    unsigned start=cell_at(s,first,a); if(start>=last) return false;
    *x=start; *width=cell_at(s,start,b)-start;
    return true;
}
/* The last match that starts before a column. */
static bool find_regex_back(Search *s, unsigned line, unsigned last, unsigned *x, unsigned *width) {
    unsigned from=0; size_t at=0,a,b; bool found=false;
    read_line(s,line,LINE_COLUMNS); km_buf_string(&s->text);
    while(match(s,at,0,&a,&b)) {
        unsigned start=cell_at(s,from,a),stop; if(start>=last) break;
        stop=cell_at(s,start,b); *x=start; *width=stop-start; found=stop>start;
        if(stop>=last) return true;
        from=stop; at=b;
    }
    return found;
}
/* A match that was found going back can be the end of a longer one that starts in an earlier line. */
static void extend_back(Search *s, unsigned stop, unsigned *line, unsigned *x, unsigned width) {
    uint64_t end_at=(uint64_t)*line*s->cols+*x+width; unsigned at=*line,column=*x;
    while(!column && at>stop && copy_wrapped(s->grid,at-1)) {
        if(!find_regex_back(s,--at,s->cols,&column,&width)) return;
        if((uint64_t)at*s->cols+column+width!=end_at) return;
        *x=column; *line=at;
    }
}

/* ---- to the next match */
static bool run(Copy *c, Search *s, unsigned x, unsigned line, bool down, bool wrap) {
    unsigned stop=down?s->last:0,begun=line,width=0; uint64_t until=km_now_ms()+COPY_TIME_LIMIT_MS;
    for(unsigned n=1;;++n) {
        bool found=down?s->regex?find_regex(s,line,x,s->cols,&x,&width):find_text(s,line,x,s->cols,false,&x):
                        s->regex?find_regex_back(s,line,x+1,&x,&width):find_text(s,line,0,x+1,true,&x);
        if(found) {
            if(!down && s->regex) extend_back(s,stop,&line,&x,width);
            copy_go_to(c,x,line,true); return true;
        }
        x=down?0:s->cols-1;
        if(line==stop) {
            if(!wrap) return false;
            wrap=false; stop=begun; line=down?0:s->last;
        } else line+=down?1:-1u;
        if(!(n&63) && km_now_ms()>until) { c->timed_out=true; return false; }
    }
}
static void step_left(const Search *s, unsigned *x, unsigned *line, bool wrap) {
    if(*x) { --*x; return; }
    if(*line) { *x=s->cols-1; --*line; } else if(wrap) { *x=s->cols-1; *line=s->last; }
}
static void step_right(const Search *s, unsigned *x, unsigned *line, bool wrap) {
    if(*x!=s->cols-1) { ++*x; return; }
    if(*line!=s->last) { *x=0; ++*line; } else if(wrap) *x=*line=0;
}

/* ---- marks */
static unsigned cells_in_view(const Copy *c) { return km_grid_cols(copy_grid(c))*km_grid_rows(copy_grid(c)); }
static bool cell_of(const Copy *c, unsigned x, unsigned line, unsigned *at) {
    unsigned top=copy_top(c); if(line<top || line-top>=km_grid_rows(copy_grid(c))) return false;
    *at=(line-top)*km_grid_cols(copy_grid(c))+x;
    return *at<cells_in_view(c);
}
void copy_marks_clear(Copy *c) { c->count=-1; c->more=false; km_free(c->marks); c->marks=NULL; c->marks_state=MARKS_NONE; }
void copy_marks_scrolled(Copy *c) { if(c->marks_state!=MARKS_NONE && !c->timed_out) c->marks_state=MARKS_STALE; }
/* Marks one match, if it is in the view. Returns how many cells it has: tabs are wider than in the pattern. */
static unsigned mark(Copy *c, const Search *s, unsigned x, unsigned line, unsigned width, uint8_t *number) {
    unsigned at,cells=cells_in_view(c); KmCell cell;
    if(!cell_of(c,x,line,&at)) return width;
    if(width>cells-at) width=cells-at;
    for(unsigned i=0;i<width;++i) {
        if(!s->regex) {
            km_grid_get(s->grid,x+i,line,&cell); if(cell.flags&KM_CELL_TAB) width+=cell.width-1u;
            if(width>cells-at) width=cells-at;
        }
        if(!c->marks[at+i]) c->marks[at+i]=*number;
    }
    *number=*number==UINT8_MAX?1:(uint8_t)(*number+1);
    return width;
}
/* All matches in these lines. False if it takes too long. */
static bool mark_lines(Copy *c, Search *s, unsigned line, unsigned stop, uint64_t until, unsigned *found) {
    uint8_t number=1;
    km_free(c->marks); c->marks=km_alloc(cells_in_view(c)); c->marks_state=MARKS_READY;
    for(;line<stop;++line) {
        unsigned x=0,width=s->width; KmCell cell;
        while(s->regex?find_regex(s,line,x,s->cols,&x,&width):find_text(s,line,x,s->cols,false,&x)) {
            if(s->regex) { km_grid_get(s->grid,x+width-1,line,&cell); if(cell.width>2) width+=cell.width-1u; }
            ++*found; width=mark(c,s,x,line,width,&number); x+=width?width:1;
            if(!s->regex) width=s->width;
        }
        if((s->regex || !(line&15)) && km_now_ms()>until) return false;
    }
    return true;
}
static void mark_all(Copy *c, Search *s, bool visible) {
    unsigned found=0,first=copy_top(c),stop=first+km_grid_rows(s->grid); uint64_t limit=km_now_ms()+COPY_TIME_LIMIT_MS; bool complete=true;
    while(first && copy_wrapped(s->grid,first-1)) --first;
    if(!visible) complete=mark_lines(c,s,0,s->last+1,km_now_ms()+ALL_MS,&found);
    if((visible || !complete) && !mark_lines(c,s,first,stop,limit,&found)) { c->timed_out=true; copy_marks_clear(c); return; }
    if(visible) return;
    c->count=complete?(int)found:found>1000?1000:found>100?100:found>10?10:-1; c->more=!complete;
}
static void mark_again(Copy *c, bool visible) {
    Search s;
    if(begin(&s,copy_grid(c),c->search?c->search:"",c->search_regex)) mark_all(c,&s,visible);
    else { km_free(c->marks); c->marks=NULL; c->marks_state=MARKS_NONE; }
    end(&s);
}
void copy_marks_all(Copy *c) { mark_again(c,false); }
uint8_t *copy_marks(Copy *c) { if(c->marks_state==MARKS_STALE) mark_again(c,true); return c->marks; }
bool copy_match_around(Copy *c, unsigned at, unsigned *start, unsigned *stop) {
    const uint8_t *marks=copy_marks(c); unsigned cells=cells_in_view(c);
    if(!marks || at>=cells || !marks[at]) return false;
    for(*start=at;*start && marks[*start-1]==marks[at];) --*start;
    for(*stop=at;*stop+1<cells && marks[*stop+1]==marks[at];) ++*stop;
    return true;
}
bool copy_match_text(Copy *c, KmBuf *out) {
    unsigned at,start,stop,cols=km_grid_cols(copy_grid(c)); size_t before=km_buf_length(out);
    const uint8_t *marks=copy_marks(c); if(!marks || !cell_of(c,c->cx,copy_line(c),&at)) return false;
    if(!marks[at] && !at--) return false; /* also just after it */
    if(!copy_match_around(c,at,&start,&stop)) return false;
    for(at=start;at<=stop;++at) {
        KmCell cell; km_grid_get(copy_grid(c),at%cols,copy_top(c)+at/cols,&cell);
        if(cell.flags&KM_CELL_TAB) km_buf_add_byte(out,'\t');
        else if(!(cell.flags&KM_CELL_PADDING)) km_buf_add(out,cell.text,cell.size);
    }
    return km_buf_length(out)>before;
}

/* ---- the search */
/* Past the match at this place. */
static void step_over(Copy *c, const Search *s, unsigned *x, unsigned *line, bool wrap) {
    const uint8_t *marks=copy_marks(c); unsigned at,start;
    if(!marks || !cell_of(c,*x,*line,&start) || !marks[start]) return;
    for(unsigned n=cells_in_view(c);n && cell_of(c,*x,*line,&at) && marks[at]==marks[start];--n) {
        if(!wrap && *x==s->cols-1 && *line==s->last) break;
        step_right(s,x,line,wrap);
    }
}
static void place(Copy *c, unsigned x, unsigned line) {
    unsigned top=copy_top(c);
    if(line>=top && line-top<=c->screen->rows) { c->cx=x; c->cy=line-top; } else copy_go_to(c,x,line,false);
}
bool copy_search(Copy *c, bool down, bool regex) {
    KmPane *p=c->pane; const char *text=c->search; bool wrap=km_options_number(p->window->options,"wrap-search"),vi=copy_vi_keys(c),visible=false;
    if(regex && !text[strcspn(text,"^$*+()?[].\\")]) regex=false;
    c->searched_down=down;
    if(c->timed_out) return false;
    /* The same as last time in this pane: the count is known. */
    if(c->search_all || !p->search || p->search_regex!=regex) c->search_all=false; else visible=!strcmp(p->search,text);
    if(!visible && c->marks_state!=MARKS_NONE) copy_marks_clear(c);
    char *copy=km_strdup(text); km_free(p->search); p->search=copy; p->search_regex=regex;

    Search s; unsigned x=c->cx,line=copy_line(c),at;
    if(!begin(&s,copy_grid(c),text,regex)) { end(&s); return false; }
    /* Emacs keys leave the cursor after a match and vi keys at its start, so there the next search starts after it. */
    if(!down) step_left(&s,&x,&line,wrap);
    else if(vi) { if(copy_marks(c)) step_over(c,&s,&x,&line,wrap); else step_right(&s,&x,&line,wrap); }
    bool found=run(c,&s,x,line,down,wrap);
    if(found) {
        mark_all(c,&s,visible); x=c->cx; line=copy_line(c);
        /* Inside a match: that is not the next one. */
        if(down && c->marks && cell_of(c,x,line,&at) && at && c->marks[at]==c->marks[at-1]) {
            step_over(c,&s,&x,&line,wrap); run(c,&s,x,line,down,wrap); x=c->cx; line=copy_line(c);
        }
        if(down && !vi) { step_over(c,&s,&x,&line,wrap); place(c,x,line); }
        /* To the start of the match. If the cell is in none, as can be with ^, tmux goes to the end of the one before. */
        if(!down && c->marks && cell_of(c,x,line,&at)) {
            unsigned start=at; while(start && c->marks[start-1]==c->marks[at]) --start;
            c->cx=start%s.cols; c->cy=start/s.cols;
        }
    }
    end(&s);
    return found;
}
