/* SPDX-License-Identifier: MIT */
#include "screen_draw.h"
#include "colour.h"
#include "image_screen.h"
#include "utf8.h"
#include <string.h>

static unsigned row_of(const KmScreen *s, unsigned y) { return km_grid_history(s->grid)+y; }
static unsigned row(const KmScreen *s) { return row_of(s,s->cy); }

/* ---- cursor ---- */

void km_draw_set_cursor(KmScreen *s, int64_t cx, int64_t cy) {
    /* The column after the last one means that the next character wraps. */
    if(cx==s->cx && cy==s->cy) return; /* it stays outside if it is there */
    if(cx>=0) s->cx=cx>s->cols?s->cols-1:(unsigned)cx;
    if(cy>=0) s->cy=cy>s->rows-1?s->rows-1:(unsigned)cy;
    ++s->revision;
}
void km_draw_move(KmScreen *s, int64_t cx, int64_t cy, bool origin) {
    if(origin && cy>=0 && (s->mode&KM_MODE_ORIGIN)) cy=cy>s->bottom-s->top?s->bottom:cy+s->top;
    if(cx>s->cols-1) cx=s->cols-1;
    km_draw_set_cursor(s,cx,cy);
}
static unsigned count_of(unsigned n, unsigned most) { if(!n) n=1; return n>most?most:n; }
static unsigned inside(const KmScreen *s) { return s->cx==s->cols?s->cx-1:s->cx; }
void km_draw_up(KmScreen *s, unsigned n) {
    n=count_of(n,s->cy<s->top?s->cy:s->cy-s->top); km_draw_set_cursor(s,inside(s),s->cy-n);
}
void km_draw_down(KmScreen *s, unsigned n) {
    n=count_of(n,s->cy>s->bottom?s->rows-1-s->cy:s->bottom-s->cy); km_draw_set_cursor(s,inside(s),s->cy+n);
}
void km_draw_right(KmScreen *s, unsigned n) {
    if(!n) n=1;
    if(s->cx<s->cols) n=count_of(n,s->cols-1-s->cx);
    km_draw_set_cursor(s,(int64_t)s->cx+n,-1);
}
void km_draw_left(KmScreen *s, unsigned n) { km_draw_set_cursor(s,s->cx-count_of(n,s->cx),-1); }
void km_draw_backspace(KmScreen *s) {
    if(s->cx) { km_draw_set_cursor(s,s->cx-1,-1); return; }
    if(s->cy && (km_grid_line_flags(s->grid,row(s)-1)&KM_LINE_WRAPPED)) km_draw_set_cursor(s,s->cols-1,s->cy-1);
}

/* ---- scrolling ---- */

static void scroll(KmScreen *s, int32_t bg) {
    km_images_scroll(s,s->top,s->bottom,1); km_grid_scroll_region(s->grid,s->top,s->bottom,bg,true);
}
void km_draw_line_feed(KmScreen *s, bool wrapped, int32_t bg) {
    if(wrapped) km_grid_set_line_flags(s->grid,row(s),km_grid_line_flags(s->grid,row(s))|KM_LINE_WRAPPED);
    if(s->cy==s->bottom) {
        if(s->bottom==s->rows-1) km_images_scroll_sixels(s,1); else km_images_touch_lines(s,s->top,s->bottom-s->top);
        scroll(s,bg);
    }
    else if(s->cy<s->rows-1) ++s->cy;
    ++s->revision;
}
void km_draw_scroll_up(KmScreen *s, unsigned n, int32_t bg) {
    n=count_of(n,s->bottom-s->top+1); km_images_scroll_sixels(s,n);
    for(;n;--n) scroll(s,bg);
    ++s->revision;
}
static void scroll_down(KmScreen *s, int32_t bg) {
    km_images_touch_all(s); km_images_scroll(s,s->top,s->bottom,-1);
    km_grid_move_lines(s->grid,row_of(s,s->top)+1,row_of(s,s->top),s->bottom-s->top,bg);
}
void km_draw_scroll_down(KmScreen *s, unsigned n, int32_t bg) {
    for(n=count_of(n,s->bottom-s->top+1);n;--n) scroll_down(s,bg);
    ++s->revision;
}
void km_draw_reverse_index(KmScreen *s, int32_t bg) {
    if(s->cy==s->top) scroll_down(s,bg); else if(s->cy) --s->cy;
    ++s->revision;
}
void km_draw_region(KmScreen *s, unsigned top, unsigned bottom) {
    if(top>s->rows-1) top=s->rows-1;
    if(bottom>s->rows-1) bottom=s->rows-1;
    if(top>=bottom) return; /* one line cannot be a region */
    km_draw_set_cursor(s,0,0); s->top=top; s->bottom=bottom;
}

/* ---- inserting and deleting ---- */

static void clear_rows(KmScreen *s, unsigned y, unsigned n, int32_t bg) { km_grid_clear(s->grid,0,row_of(s,y),s->cols,n,bg); }
/* If every cell from the cursor on is replaced tmux does nothing at all, except in the
 * last column. */
static void insert_cells(KmScreen *s, unsigned n, int32_t bg) {
    if(s->cx>=s->cols-1) km_grid_clear(s->grid,s->cx,row(s),1,1,bg);
    else if(n<s->cols-s->cx) km_grid_move_cells(s->grid,row(s),s->cx+n,s->cx,s->cols-s->cx-n,bg);
}
void km_draw_insert_cells(KmScreen *s, unsigned n, int32_t bg) {
    if(s->cx>=s->cols) return;
    km_images_touch_lines(s,s->cy,1);
    insert_cells(s,count_of(n,s->cols-s->cx),bg); ++s->revision;
}
void km_draw_delete_cells(KmScreen *s, unsigned n, int32_t bg) {
    if(s->cx>=s->cols) return;
    km_images_touch_lines(s,s->cy,1); n=count_of(n,s->cols-s->cx);
    if(n<s->cols-s->cx) km_grid_move_cells(s->grid,row(s),s->cx,s->cx+n,s->cols-s->cx-n,bg);
    km_grid_clear(s->grid,s->cols-n,row(s),n,1,bg); ++s->revision;
}
void km_draw_erase_cells(KmScreen *s, unsigned n, int32_t bg) {
    if(s->cx>=s->cols) return;
    km_images_touch_lines(s,s->cy,1);
    km_grid_clear(s->grid,s->cx,row(s),count_of(n,s->cols-s->cx),1,bg); ++s->revision;
}
/* Clears what a move inside the region did not. If the move did it all, tmux still ends a
 * wrapped line where the clearing would have started. */
static void clear_after_move(KmScreen *s, unsigned n, unsigned moved, int32_t bg) {
    unsigned y=row(s)+moved;
    if(n>moved) km_grid_clear(s->grid,0,y,s->cols,n-moved,bg);
    else if(n<moved && y) km_grid_set_line_flags(s->grid,y-1,km_grid_line_flags(s->grid,y-1)&~(unsigned)KM_LINE_WRAPPED);
}
void km_draw_insert_lines(KmScreen *s, unsigned n, int32_t bg) {
    bool region=s->cy>=s->top && s->cy<=s->bottom; unsigned below=(region?s->bottom+1:s->rows)-s->cy;
    n=count_of(n,below); unsigned moved=below-n; km_images_touch_lines(s,s->cy,s->rows-s->cy);
    km_grid_move_lines(s->grid,row(s)+n,row(s),moved,bg);
    if(region) clear_after_move(s,n,moved,bg);
    ++s->revision;
}
void km_draw_delete_lines(KmScreen *s, unsigned n, int32_t bg) {
    bool region=s->cy>=s->top && s->cy<=s->bottom; unsigned below=(region?s->bottom+1:s->rows)-s->cy;
    n=count_of(n,below); unsigned moved=below-n; km_images_touch_lines(s,s->cy,s->rows-s->cy);
    km_grid_move_lines(s->grid,row(s),row(s)+n,moved,bg);
    if(region) clear_after_move(s,n,moved,bg); else clear_rows(s,s->rows-n,n,bg);
    ++s->revision;
}

/* ---- erasing ---- */

void km_draw_erase_line(KmScreen *s, int32_t bg) {
    unsigned y=row(s);
    if(!km_grid_line_size(s->grid,y) && km_colour_is_default(bg)) return;
    km_images_touch_lines(s,s->cy,1); unsigned marks=km_grid_line_flags(s->grid,y)&KM_LINE_MARKS; KmLineMarks where=km_grid_line_marks(s->grid,y);
    clear_rows(s,s->cy,1,bg);
    /* Shells mark the prompt first and erase the line after that. */
    if(marks) { km_grid_set_line_flags(s->grid,y,km_grid_line_flags(s->grid,y)|marks); km_grid_set_line_marks(s->grid,y,where); }
    ++s->revision;
}
void km_draw_erase_line_after(KmScreen *s, int32_t bg) {
    if(!s->cx) { km_draw_erase_line(s,bg); return; }
    if(s->cx>=s->cols || (s->cx>=km_grid_line_size(s->grid,row(s)) && km_colour_is_default(bg))) return;
    km_images_touch_lines(s,s->cy,1); km_grid_clear(s->grid,s->cx,row(s),s->cols-s->cx,1,bg); ++s->revision;
}
void km_draw_erase_line_before(KmScreen *s, int32_t bg) {
    if(s->cx>=s->cols-1) { km_draw_erase_line(s,bg); return; }
    km_images_touch_lines(s,s->cy,1); km_grid_clear(s->grid,0,row(s),s->cx+1,1,bg); ++s->revision;
}
void km_draw_erase_screen(KmScreen *s, int32_t bg, bool into_history) {
    km_images_touch_all(s); km_images_clear(s,false);
    if(into_history && km_grid_keeps_history(s->grid)) km_grid_clear_into_history(s->grid,bg);
    else clear_rows(s,0,s->rows,bg);
    ++s->revision;
}
void km_draw_erase_screen_after(KmScreen *s, int32_t bg, bool into_history) {
    km_images_touch_lines(s,s->cy,s->rows-s->cy);
    if(!s->cx && !s->cy && into_history && km_grid_keeps_history(s->grid)) km_grid_clear_into_history(s->grid,bg);
    else {
        if(s->cx<s->cols) km_grid_clear(s->grid,s->cx,row(s),s->cols-s->cx,1,bg);
        clear_rows(s,s->cy+1,s->rows-s->cy-1,bg);
    }
    ++s->revision;
}
void km_draw_erase_screen_before(KmScreen *s, int32_t bg) {
    km_images_touch_lines(s,0,s->cy-1); /* in the first row this wraps around, and tmux drops all */
    clear_rows(s,0,s->cy,bg);
    km_grid_clear(s->grid,0,row(s),s->cx>=s->cols?s->cols:s->cx+1,1,bg); ++s->revision;
}
void km_draw_alignment_test(KmScreen *s) {
    KmCell c=KM_CELL_DEFAULT; c.text[0]='E'; km_images_touch_all(s);
    for(unsigned y=0;y<s->rows;++y) for(unsigned x=0;x<s->cols;++x) km_grid_set(s->grid,x,row_of(s,y),&c);
    km_draw_set_cursor(s,0,0); s->top=0; s->bottom=s->rows-1;
}
void km_draw_reset(KmScreen *s, bool into_history) {
    km_screen_reset_tabs(s); km_draw_region(s,0,s->rows-1);
    s->mode=KM_MODE_CURSOR|KM_MODE_WRAP; km_images_end_upload(s->images);
    km_draw_erase_screen(s,KM_COLOUR_DEFAULT,into_history); km_draw_set_cursor(s,0,0);
}

/* ---- writing ---- */

/* A cell that loses part of its character becomes a space, but keeps its background. */
static void break_cell(KmScreen *s, unsigned x) {
    KmCell c,space=KM_CELL_DEFAULT; km_grid_get(s->grid,x,row(s),&c);
    space.bg=c.bg; km_grid_set(s->grid,x,row(s),&space);
}
static void break_padding(KmScreen *s, unsigned x) {
    KmCell c;
    for(;x<s->cols;++x) {
        km_grid_get(s->grid,x,row(s),&c);
        if(!(c.flags&KM_CELL_PADDING)) return;
        break_cell(s,x);
    }
}
static void put_run(KmScreen *s, const KmCell *style, const char *text, unsigned n, unsigned expected) {
    km_images_touch(s,s->cx,s->cy,n,1);
    if(s->cx) {
        KmCell c; unsigned x=s->cx;
        for(;;--x) {
            km_grid_get(s->grid,x,row(s),&c);
            if(!x || !(c.flags&KM_CELL_PADDING)) break;
            break_cell(s,x);
        }
        if(x!=s->cx && (c.width>1 || (c.flags&KM_CELL_PADDING))) break_cell(s,x);
    }
    km_grid_expand(s->grid,row(s),s->cx+expected); km_grid_set_ascii(s->grid,s->cx,row(s),style,text,n);
    s->cx+=n; break_padding(s,s->cx);
}
void km_draw_text(KmScreen *s, const KmCell *style, const char *text, size_t n, size_t more) {
    ++s->revision;
    if((s->mode&KM_MODE_INSERT) || !(s->mode&KM_MODE_WRAP) || (style->attr&KM_ATTR_CHARSET)) {
        KmCell c=*style; c.size=c.width=1;
        for(size_t i=0;i<n;++i) { c.text[0]=text[i]; km_draw_cell(s,&c); }
        return;
    }
    while(n) {
        if(s->cx>=s->cols) { km_draw_line_feed(s,true,KM_COLOUR_DEFAULT); s->cx=0; }
        unsigned part=n<s->cols-s->cx?(unsigned)n:s->cols-s->cx;
        size_t rest=n-part+more; unsigned room=s->cols-s->cx-part;
        put_run(s,style,text,part,part+(rest<room?(unsigned)rest:room)); text+=part; n-=part;
    }
}
/* Join a combining character to the one before the cursor. Returns true if that is all
 * there is to do for it. */
static bool combine(KmScreen *s, const KmCell *c) {
    KmCell last; unsigned n=1; bool found=false;
    if(c->size>1 && s->cx) {
        km_grid_get(s->grid,s->cx-1,row(s),&last);
        if(s->cx!=1 && (last.flags&KM_CELL_PADDING)) { n=2; km_grid_get(s->grid,s->cx-2,row(s),&last); }
        found=last.width==n && !(last.flags&KM_CELL_PADDING);
    }
    switch(km_utf8_combine(found?&last:NULL,c)) {
    case KM_COMBINE_NONE: return false;
    case KM_COMBINE_DROP: return true;
    case KM_COMBINE_ADDED: km_grid_set(s->grid,s->cx-n,row(s),&last); return true;
    case KM_COMBINE_WIDER:
        km_grid_set(s->grid,s->cx-1,row(s),&last); km_grid_set_padding(s->grid,s->cx,row(s),last.bg);
        /* tmux only moves the cursor if all of the character can be seen. */
        if(s->cx<s->cols) km_draw_set_cursor(s,s->cx+1,-1);
        return true;
    }
    return false;
}
/* Writing over part of a wide character or tab breaks the rest of it. */
static bool break_neighbours(KmScreen *s, unsigned width) {
    KmCell c,now; bool done=false; km_grid_get(s->grid,s->cx,row(s),&now);
    if(now.flags&KM_CELL_PADDING) {
        unsigned x=s->cx;
        for(;x;--x) {
            km_grid_get(s->grid,x,row(s),&c);
            if(!(c.flags&KM_CELL_PADDING)) break;
            break_cell(s,x);
        }
        break_cell(s,x); done=true;
    }
    if(width!=1 || now.width!=1 || (now.flags&KM_CELL_PADDING)) for(unsigned x=s->cx+width;x<s->cols;++x) {
        km_grid_get(s->grid,x,row(s),&c);
        if(!(c.flags&KM_CELL_PADDING)) break;
        break_cell(s,x); done=true;
    }
    return done;
}
void km_draw_cell(KmScreen *s, const KmCell *c) {
    unsigned width=c->width; bool wrap=(s->mode&KM_MODE_WRAP)!=0,insert=(s->mode&KM_MODE_INSERT)!=0;
    if(c->flags&KM_CELL_PADDING) return;
    ++s->revision;
    if(combine(s,c)) return;
    if(!wrap && width>1 && (width>s->cols || (s->cx!=s->cols && s->cx>s->cols-width))) return;
    if(insert) insert_cells(s,width,KM_COLOUR_DEFAULT);
    /* tmux subtracts without a sign here. So a character wider than the screen is written,
     * and the cursor goes back to the start. */
    if(wrap && s->cx>s->cols-width) { km_draw_line_feed(s,true,KM_COLOUR_DEFAULT); s->cx=0; }
    if(s->cx>s->cols-width || s->cy>s->rows-1) return;
    bool changed=insert || width>1;
    if((km_grid_line_flags(s->grid,row(s))&KM_LINE_EXTENDED) && break_neighbours(s,width)) changed=true;
    for(unsigned x=s->cx+1;x<s->cx+width;++x) km_grid_set_padding(s->grid,x,row(s),c->bg);
    if(changed || !km_grid_set_is_skipped(s->grid,s->cx,row(s),c)) km_grid_set(s->grid,s->cx,row(s),c);
    unsigned last=s->cols-!wrap;
    km_draw_set_cursor(s,s->cx<=last-width?s->cx+width:last,-1);
}
