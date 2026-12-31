/* SPDX-License-Identifier: MIT */
/* Wrapping lines anew for another width. Where lines are split and joined, and what
 * happens to the scroll position, has to match tmux in every case. */
#include "grid_lines.h"
#include <limits.h>
#include <string.h>

typedef struct { Line *lines; size_t count,capacity; unsigned cols; } Target;
static Line *add_line(Target *t) {
    if(t->count==t->capacity) {
        t->capacity=t->capacity+t->capacity/2+64; t->lines=km_realloc(t->lines,t->capacity,sizeof(Line));
    }
    t->lines[t->count]=(Line){0}; line_touch(&t->lines[t->count]);
    return &t->lines[t->count++];
}
static void move_line(Target *t, Line *from) {
    *add_line(t)=*from; *from=(Line){.flags=KM_LINE_DEAD};
}
/* Fill the last target line, which is width columns wide, from the lines after row. */
static void join(Target *t, KmGrid *g, unsigned row, unsigned width) {
    Line *line=&t->lines[t->count-1],*from=NULL; unsigned at=line->used,taken=0,lines=0,total=grid_total(g);
    bool wrapped=true;
    while(row+1+lines<total) {
        Line *next=grid_line(g,row+1+lines);
        if(!(next->flags&KM_LINE_WRAPPED)) wrapped=false;
        if(!next->used) { if(!wrapped) break; ++lines; continue; }
        if(width+line_cell_width(next,0)>t->cols) break;
        from=next;
        for(taken=0;taken<from->used;++taken) {
            unsigned w=line_cell_width(from,taken);
            if(width+w>t->cols || at>=KM_GRID_MAX) break;
            width+=w; line_copy_cell(line,t->cols,at++,from,taken);
        }
        ++lines;
        if(!wrapped || taken!=from->used || width==t->cols) break;
    }
    if(!from) return;
    line_touch(line);
    if(taken<from->used) { line_cut(from,taken,from->used-taken); --lines; } /* it is the last one looked at */
    else if(!wrapped) line->flags&=(uint16_t)~KM_LINE_WRAPPED;
    for(unsigned y=row+1;y<row+1+lines;++y) {
        line->flags|=grid_line(g,y)->flags&(KM_LINE_OUTPUT_BELOW|KM_LINE_OUTPUT_ABOVE);
        line_free(grid_line(g,y)); grid_line(g,y)->flags=KM_LINE_DEAD;
    }
    unsigned to=(unsigned)t->count-1;
    if(g->scrolled>to+lines) g->scrolled-=lines; else if(g->scrolled>to) g->scrolled=to;
}
/* Break a line after its first at cells, and again wherever the width is reached. */
static void split(Target *t, KmGrid *g, unsigned row, unsigned at) {
    Line whole=*grid_line(g,row);
    *grid_line(g,row)=(Line){.flags=KM_LINE_DEAD};
    size_t first=t->count; add_line(t); Line *l=add_line(t); unsigned width=0,x=0;
    for(unsigned i=at;i<whole.used;++i) {
        unsigned w=line_cell_width(&whole,i);
        if(width+w>t->cols) { l->flags|=KM_LINE_WRAPPED; l=add_line(t); width=x=0; }
        width+=w; line_copy_cell(l,t->cols,x++,&whole,i);
    }
    l->flags|=whole.flags&KM_LINE_WRAPPED;
    /* tmux makes the lines first. It takes every cell of a plain line to be one column wide,
     * so if there is padding from a character that was split some lines stay empty. */
    if(!(whole.flags&KM_LINE_EXTENDED)) for(size_t n=1+(whole.used-1u)/t->cols;t->count-first<n;) add_line(t);
    bool wrapped=(whole.flags&KM_LINE_WRAPPED)!=0;
    line_cut(&whole,0,at); whole.flags|=KM_LINE_WRAPPED; t->lines[first]=whole;
    if(row<=g->scrolled) g->scrolled+=(unsigned)(t->count-first)-1;
    if(width<t->cols && wrapped) join(t,g,row,width);
}
static void reflow(KmGrid *g) {
    Target t={.cols=g->cols}; unsigned total=grid_total(g);
    t.capacity=total; t.lines=km_realloc(NULL,total,sizeof(Line));
    for(unsigned row=0;row<total;++row) {
        Line *l=grid_line(g,row);
        if(l->flags&KM_LINE_DEAD) continue;
        unsigned width=l->used,at=g->cols;
        if(l->flags&KM_LINE_EXTENDED) {
            at=width=0;
            for(unsigned x=0;x<l->used;++x) {
                unsigned w=line_cell_width(l,x);
                if(!at && width+w>g->cols) at=x;
                width+=w;
            }
        }
        if(width>g->cols) split(&t,g,row,at);
        else {
            bool joins=width<g->cols && (l->flags&KM_LINE_WRAPPED);
            move_line(&t,l); if(joins) join(&t,g,row,width);
        }
    }
    while(t.count<g->rows) add_line(&t);
    km_free(g->lines); g->lines=t.lines; g->start=0; g->capacity=t.capacity;
    g->history=(unsigned)t.count-g->rows;
    if(g->scrolled>g->history) g->scrolled=g->history;
    ++g->counters.generation;
}
void km_grid_reflow(KmGrid *g, unsigned cols, unsigned *cx, unsigned *row) { km_grid_reflow_rows(g,cols,cx,row,NULL,0); }
void km_grid_reflow_rows(KmGrid *g, unsigned cols, unsigned *cx, unsigned *row, unsigned *rows, size_t count) {
    /* The position as a line without wrapping, and the cell in it. */
    unsigned cell=0,line=0,last=grid_total(g)-1,y; bool at_end=false;
    if(cx && row) {
        unsigned end=*row<last?*row:last;
        for(y=0;y<end;++y) {
            if(grid_line(g,y)->flags&KM_LINE_WRAPPED) cell+=grid_line(g,y)->used; else { cell=0; ++line; }
        }
        /* A restored cursor can be below the last line. */
        if(*row>last) line+=*row-last;
        if(*row>last || *cx>=grid_line(g,end)->used) at_end=true; else cell+=*cx;
    }
    struct { unsigned line,cell; } *starts=km_realloc(NULL,count?count:1,sizeof(*starts));
    unsigned at=0,in_line=0,number=0;
    for(size_t i=0;i<count;++i) {
        for(;at<rows[i] && at<last;++at) {
            if(grid_line(g,at)->flags&KM_LINE_WRAPPED) in_line+=grid_line(g,at)->used; else { in_line=0; ++number; }
        }
        starts[i].line=number; starts[i].cell=in_line;
    }
    g->cols=cols<1?1:cols>KM_GRID_MAX?KM_GRID_MAX:cols;
    reflow(g);
    at=in_line=number=0;
    for(size_t i=0;i<count;++i) {
        for(;at<grid_total(g)-1;++at) {
            const Line *l=grid_line(g,at);
            if(number==starts[i].line && (!(l->flags&KM_LINE_WRAPPED) || in_line+l->used>starts[i].cell)) break;
            if(l->flags&KM_LINE_WRAPPED) in_line+=l->used; else { in_line=0; ++number; }
        }
        rows[i]=at;
    }
    km_free(starts);
    if(!cx || !row) return;
    last=grid_total(g)-1;
    for(y=0;y<last && line;++y) if(!(grid_line(g,y)->flags&KM_LINE_WRAPPED)) --line;
    if(at_end) {
        while(y<last && (grid_line(g,y)->flags&KM_LINE_WRAPPED)) ++y;
        cell=grid_line(g,y)->used;
    } else for(;y<last && (grid_line(g,y)->flags&KM_LINE_WRAPPED) && cell>=grid_line(g,y)->used;++y) cell-=grid_line(g,y)->used;
    *cx=cell; *row=y;
}
