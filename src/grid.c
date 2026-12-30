/* SPDX-License-Identifier: MIT */
#include "grid_lines.h"
#include <limits.h>
#include <string.h>

/* ---- the array of lines ---- */

/* Room for n lines at the end. Lines leave at the front all the time, so what is free
 * there is used again before the array grows. */
static void make_room(KmGrid *g, size_t n) {
    size_t total=grid_total(g);
    if(g->start+total+n<=g->capacity) return;
    if(g->start>=total/4+n) memmove(g->lines,g->lines+g->start,total*sizeof(Line));
    else {
        size_t capacity=total+total/4+n+8; Line *lines=km_realloc(NULL,capacity,sizeof(Line));
        if(total) memcpy(lines,g->lines+g->start,total*sizeof(Line));
        km_free(g->lines); g->lines=lines; g->capacity=capacity;
    }
    g->start=0;
}
static void fit(KmGrid *g) {
    size_t total=grid_total(g); Line *lines=km_realloc(NULL,total,sizeof(Line));
    memcpy(lines,g->lines+g->start,total*sizeof(Line));
    km_free(g->lines); g->lines=lines; g->start=0; g->capacity=total;
}
static bool has_rows(const KmGrid *g, unsigned row, unsigned count) {
    return row<grid_total(g) && count<=grid_total(g)-row;
}
static void unwrap(KmGrid *g, unsigned row) {
    Line *l=grid_line(g,row);
    if(l->flags&KM_LINE_WRAPPED) { l->flags&=(uint16_t)~KM_LINE_WRAPPED; line_touch(l); }
}
static int64_t first_time(void) { static int64_t start; if(!start) start=km_time(); return start; }
static void into_history(Line *l) {
    int64_t start=first_time(),now=km_time();
    line_pack(l); l->time=now<start?1:(uint32_t)(now-start+1);
}
int64_t km_grid_line_time(const KmGrid *g, unsigned row) {
    uint32_t time=row<grid_total(g)?grid_line(g,row)->time:0;
    return time?first_time()+time-1:0;
}

/* ---- the grid ---- */

static unsigned limited(unsigned n) { return n<1?1:n>KM_GRID_MAX?KM_GRID_MAX:n; }
KmGrid *km_grid_new(unsigned cols, unsigned rows, unsigned limit) {
    KmGrid *g=km_alloc(sizeof(*g));
    g->cols=limited(cols); g->limit=limit; g->keep=limit!=0;
    make_room(g,limited(rows)); g->rows=limited(rows);
    for(unsigned y=0;y<g->rows;++y) { *grid_line(g,y)=(Line){0}; line_touch(grid_line(g,y)); }
    return g;
}
void km_grid_free(KmGrid *g) {
    if(!g) return;
    for(unsigned y=0;y<grid_total(g);++y) line_free(grid_line(g,y));
    km_free(g->lines); km_free(g);
}
KmGrid *km_grid_copy(const KmGrid *from) {
    KmGrid *g=km_alloc(sizeof(*g)); *g=*from;
    g->start=0; g->capacity=grid_total(from); g->lines=km_realloc(NULL,g->capacity,sizeof(Line));
    for(unsigned y=0;y<grid_total(g);++y) line_copy(grid_line(g,y),grid_line(from,y));
    return g;
}
unsigned km_grid_cols(const KmGrid *g) { return g->cols; }
unsigned km_grid_rows(const KmGrid *g) { return g->rows; }
unsigned km_grid_history(const KmGrid *g) { return g->history; }
unsigned km_grid_history_limit(const KmGrid *g) { return g->limit; }
bool km_grid_keeps_history(const KmGrid *g) { return g->keep; }
void km_grid_keep_history(KmGrid *g, bool keep) { g->keep=keep; }
KmGridCounters km_grid_counters(const KmGrid *g) { return g->counters; }
size_t km_grid_bytes(const KmGrid *g) {
    size_t n=sizeof(*g)+(g->capacity-grid_total(g))*sizeof(Line);
    for(unsigned y=0;y<grid_total(g);++y) n+=line_bytes(grid_line(g,y));
    return n;
}

static void drop_oldest(KmGrid *g, unsigned count) {
    if(count>g->history) count=g->history;
    for(unsigned y=0;y<count;++y) line_free(grid_line(g,y));
    g->start+=count; g->history-=count;
    if(g->scrolled>g->history) g->scrolled=g->history;
}
/* When the limit is reached a tenth goes at once, as #{history_size} shows. */
static void collect(KmGrid *g, bool all) {
    if(!g->history || g->history<g->limit) return;
    unsigned count=all?g->history-g->limit:g->limit/10;
    if(count<1) count=1;
    if(count>g->history) count=g->history;
    drop_oldest(g,count); g->counters.collected+=count;
}
void km_grid_set_history_limit(KmGrid *g, unsigned limit) { g->limit=limit; collect(g,true); }
void km_grid_clear_history(KmGrid *g) {
    drop_oldest(g,g->history); g->scrolled=0; ++g->counters.generation; fit(g);
}

/* ---- cells ---- */

void km_grid_get(const KmGrid *g, unsigned x, unsigned row, KmCell *out) {
    if(row<grid_total(g)) line_get(grid_line(g,row),x,out); else *out=KM_CELL_DEFAULT;
}
/* The line to change, or NULL if count cells from x are not all inside the grid. */
static Line *writable(KmGrid *g, unsigned x, unsigned row, unsigned count) {
    if(row>=grid_total(g) || !count || x>=g->cols || count>g->cols-x) return NULL;
    Line *l=grid_line(g,row); line_touch(l); return l;
}
void km_grid_set(KmGrid *g, unsigned x, unsigned row, const KmCell *c) {
    /* Cells can be outside: padding of a character that gets wider in the last column, and
     * the cursor in an alternate screen that became smaller. tmux stores them, and they
     * count when the line is wrapped again. */
    if(row>=grid_total(g) || x>=KM_LINE_CELLS_MAX) return;
    Line *l=grid_line(g,row); line_touch(l); line_set(l,g->cols,x,c);
}
void km_grid_set_padding(KmGrid *g, unsigned x, unsigned row, int32_t bg) {
    KmCell c=KM_CELL_DEFAULT; c.size=c.width=0; c.flags=KM_CELL_PADDING; c.bg=bg; km_grid_set(g,x,row,&c);
}
void km_grid_expand(KmGrid *g, unsigned row, unsigned cells) {
    if(row<grid_total(g) && cells<=g->cols) line_expand(grid_line(g,row),g->cols,cells);
}
void km_grid_set_ascii(KmGrid *g, unsigned x, unsigned row, const KmCell *style, const char *text, unsigned n) {
    Line *l=writable(g,x,row,n); if(l) line_set_ascii(l,g->cols,x,style,text,n);
}
bool km_grid_set_is_skipped(const KmGrid *g, unsigned x, unsigned row, const KmCell *c) {
    return row>=grid_total(g) || line_same_plain(grid_line(g,row),x,c);
}
unsigned km_grid_line_flags(const KmGrid *g, unsigned row) {
    return row<grid_total(g)?grid_line(g,row)->flags&~(unsigned)LINE_PACKED:0;
}
void km_grid_set_line_flags(KmGrid *g, unsigned row, unsigned flags) {
    if(row>=grid_total(g) || km_grid_line_flags(g,row)==flags) return;
    Line *l=grid_line(g,row); l->flags=(uint16_t)((l->flags&LINE_PACKED)|(flags&~(unsigned)LINE_PACKED)); line_touch(l);
}
KmLineMarks km_grid_line_marks(const KmGrid *g, unsigned row) {
    const Line *l=row<grid_total(g)?grid_line(g,row):NULL;
    return l && l->extra?l->extra->marks:(KmLineMarks){0};
}
void km_grid_set_line_marks(KmGrid *g, unsigned row, KmLineMarks marks) {
    if(row<grid_total(g)) { *line_marks(grid_line(g,row))=marks; line_touch(grid_line(g,row)); }
}
unsigned km_grid_line_cells(const KmGrid *g, unsigned row) { return row<grid_total(g)?grid_line(g,row)->used:0; }
unsigned km_grid_line_size(const KmGrid *g, unsigned row) { return row<grid_total(g)?grid_line(g,row)->size:0; }
unsigned km_grid_line_length(const KmGrid *g, unsigned row) {
    if(row>=grid_total(g)) return 0;
    const Line *l=grid_line(g,row); unsigned x=l->stored<l->size?l->stored:l->size; KmCell c;
    if(x>g->cols) x=g->cols;
    for(;x;--x) {
        line_get(l,x-1,&c);
        if((c.flags&KM_CELL_PADDING) || c.size!=1 || c.text[0]!=' ') break;
    }
    return x;
}
uint64_t km_grid_line_revision(const KmGrid *g, unsigned row) { return row<grid_total(g)?grid_line(g,row)->revision:0; }

/* ---- areas ---- */

void km_grid_clear(KmGrid *g, unsigned x, unsigned row, unsigned cols, unsigned rows, int32_t bg) {
    if(!cols || !rows || !has_rows(g,row,rows) || x>=g->cols) return;
    if(cols>g->cols-x) cols=g->cols-x;
    if(cols==g->cols) {
        for(unsigned y=row;y<row+rows;++y) line_empty(grid_line(g,y),g->cols,bg);
        if(row) unwrap(g,row-1);
        return;
    }
    for(unsigned y=row;y<row+rows;++y) {
        Line *l=grid_line(g,y); unsigned n=cols,end=l->size<g->cols?l->size:g->cols;
        if(bg==KM_COLOUR_DEFAULT || bg==KM_COLOUR_TERMINAL) {
            if(x>end) continue;
            if(n>end-x) n=end-x;
        }
        line_clear(l,g->cols,x,n,bg); line_touch(l);
    }
}
void km_grid_clear_into_history(KmGrid *g, int32_t bg) {
    unsigned last=0;
    for(unsigned y=0;y<g->rows;++y) if(grid_line(g,g->history+y)->used) last=y+1;
    for(unsigned y=0;y<last;++y) km_grid_scroll_history(g,bg);
    km_grid_clear(g,0,g->history,g->cols,g->rows-last,bg);
    if(last) g->scrolled=0;
}
/* A line keeps its number in from and its revision when it goes into history, but gets a time and is packed. */
bool km_grid_follow(KmGrid *g, const KmGrid *from, KmGridCounters since) {
    unsigned added=from->counters.added-since.added,collected=from->counters.collected-since.collected;
    if(g->cols!=from->cols || g->rows!=from->rows || from->counters.generation!=since.generation || added>INT_MAX || collected>g->history
        || (uint64_t)g->history+added-collected!=from->history) return false;
    drop_oldest(g,collected); make_room(g,added);
    unsigned first=g->history,old=grid_total(g);
    for(unsigned y=first;y<grid_total(from);++y) {
        Line *to=grid_line(g,y); const Line *line=grid_line(from,y);
        if(y<old) { if(to->revision==line->revision && to->time==line->time) continue; line_free(to); }
        line_copy(to,line);
    }
    g->history=from->history; g->scrolled=from->scrolled;
    return true;
}
static void count_scroll(KmGrid *g) { ++g->history; ++g->scrolled; ++g->counters.added; }
void km_grid_scroll_history(KmGrid *g, int32_t bg) {
    collect(g,false); make_room(g,1);
    Line *l=grid_line(g,grid_total(g)); *l=(Line){0}; line_empty(l,g->cols,bg);
    into_history(grid_line(g,g->history)); count_scroll(g);
}
void km_grid_scroll_region(KmGrid *g, unsigned top, unsigned bottom, int32_t bg, bool keep_history) {
    if(top>bottom || bottom>=g->rows) return;
    if(!keep_history || !g->keep) {
        km_grid_move_lines(g,g->history+top,g->history+top+1,bottom-top,bg); return;
    }
    if(!top && bottom==g->rows-1) { km_grid_scroll_history(g,bg); return; }
    collect(g,false); make_room(g,1);
    /* The top line of the region goes above the screen, and a new line in below it. */
    Line *first=grid_line(g,g->history),*below=first+bottom+1,moved=first[top];
    memmove(below+1,below,(g->rows-bottom-1)*sizeof(Line));
    memmove(first+1,first,top*sizeof(Line));
    *first=moved; into_history(first);
    *below=(Line){0}; line_empty(below,g->cols,bg);
    count_scroll(g);
}
void km_grid_move_lines(KmGrid *g, unsigned to, unsigned from, unsigned n, int32_t bg) {
    if(!n || to==from || !has_rows(g,from,n) || !has_rows(g,to,n)) return;
    for(unsigned y=to;y<to+n;++y) if(y<from || y>=from+n) line_free(grid_line(g,y));
    if(to) unwrap(g,to-1);
    memmove(grid_line(g,to),grid_line(g,from),n*sizeof(Line));
    for(unsigned y=from;y<from+n;++y) if(y<to || y>=to+n) {
        *grid_line(g,y)=(Line){0}; line_empty(grid_line(g,y),g->cols,bg);
    }
    if(from && (from<to || from>=to+n)) unwrap(g,from-1);
}
void km_grid_move_cells(KmGrid *g, unsigned row, unsigned to, unsigned from, unsigned n, int32_t bg) {
    if(to==from || to>=g->cols || n>g->cols-to) return;
    Line *l=writable(g,from,row,n); if(l) line_move(l,g->cols,to,from,n,bg);
}
void km_grid_copy_lines(KmGrid *to, unsigned to_row, const KmGrid *from, unsigned from_row, unsigned n) {
    if(to_row>=grid_total(to) || from_row>=grid_total(from)) return;
    if(n>grid_total(to)-to_row) n=grid_total(to)-to_row;
    if(n>grid_total(from)-from_row) n=grid_total(from)-from_row;
    for(unsigned y=0;y<n;++y) {
        Line *l=grid_line(to,to_row+y); line_free(l); line_copy(l,grid_line(from,from_row+y));
    }
}

/* ---- size without wrapping ---- */

unsigned km_grid_resize_rows(KmGrid *g, unsigned rows, unsigned cy, bool eat_below) {
    unsigned lost=0;
    rows=limited(rows);
    if(rows<g->rows) {
        unsigned needed=g->rows-rows;
        if(eat_below) {
            /* With a cursor below the last line tmux takes all of them. */
            unsigned n=cy<g->rows?g->rows-1-cy:needed; if(n>needed) n=needed;
            if(n) {
                /* As if the lines were deleted, which ends a wrapped line above them. */
                unwrap(g,grid_total(g)-n-1);
                for(unsigned y=0;y<n;++y) line_free(grid_line(g,grid_total(g)-1-y));
                g->rows-=n; needed-=n;
            }
        }
        if(g->keep) { g->scrolled+=needed; g->history+=needed; g->rows-=needed; }
        else {
            lost=needed<cy?needed:cy;
            if(lost) {
                km_grid_move_lines(g,g->history,g->history+lost,g->rows-lost,KM_COLOUR_DEFAULT);
                km_grid_clear(g,0,grid_total(g)-lost,g->cols,lost,KM_COLOUR_DEFAULT);
            }
            for(unsigned y=0;y<needed;++y) line_free(grid_line(g,grid_total(g)-1-y));
            g->rows-=needed;
        }
    } else if(rows>g->rows) {
        unsigned needed=rows-g->rows,n=g->keep?g->scrolled:0;
        if(n>needed) n=needed;
        g->scrolled-=n; g->history-=n; g->rows+=n;
        make_room(g,needed-n);
        for(;n<needed;++n) { Line *l=grid_line(g,grid_total(g)); *l=(Line){0}; line_touch(l); ++g->rows; }
    }
    return lost;
}
void km_grid_set_cols(KmGrid *g, unsigned cols) { g->cols=limited(cols); }
void km_grid_resize(KmGrid *g, unsigned cols, unsigned rows) {
    unsigned last=g->rows-1;
    while(last && !km_grid_line_length(g,g->history+last)) --last;
    km_grid_set_cols(g,cols); km_grid_resize_rows(g,rows,last,true);
}
