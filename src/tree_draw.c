/* SPDX-License-Identifier: ISC */
/* What the pieces look like and where text wraps follows screen-write.c in tmux 3.8a:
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
#include "tree.h"
#include "utf8.h"
#include <string.h>

/* Boxes, lines, previews and wrapped text, for the modes with a list. */

static KmCell base_style(const KmCell *style, uint16_t attr) {
    KmCell cell=style?*style:KM_CELL_DEFAULT;
    memset(cell.text,0,sizeof(cell.text)); cell.size=cell.width=1; cell.attr|=attr; return cell;
}
static void put(KmScreen *s, unsigned x, unsigned y, KmCell *cell, char letter) {
    if(x>=s->cols || y>=s->rows) return;
    cell->text[0]=letter; km_screen_move(s,(int)x,(int)y); km_screen_put_cell(s,cell);
}
void km_tree_line_across(KmScreen *s, unsigned x, unsigned y, unsigned cols, const KmCell *style) {
    KmCell cell=base_style(style,KM_ATTR_CHARSET);
    for(unsigned i=0;i<cols && x+i<s->cols;++i) put(s,x+i,y,&cell,'q');
}
void km_tree_line_down(KmScreen *s, unsigned x, unsigned y, unsigned rows, const KmCell *style) {
    KmCell cell=base_style(style,KM_ATTR_CHARSET);
    for(unsigned i=0;i<rows && y+i<s->rows;++i) put(s,x,y+i,&cell,'x');
}
void km_tree_box(KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows, const KmCell *style) {
    if(cols<2 || rows<2) return;
    KmCell cell=base_style(style,KM_ATTR_CHARSET); cell.flags|=KM_CELL_NOPALETTE;
    for(unsigned i=1;i<cols-1;++i) { put(s,x+i,y,&cell,'q'); put(s,x+i,y+rows-1,&cell,'q'); }
    for(unsigned i=1;i<rows-1;++i) { put(s,x,y+i,&cell,'x'); put(s,x+cols-1,y+i,&cell,'x'); }
    put(s,x,y,&cell,'l'); put(s,x+cols-1,y,&cell,'k'); put(s,x,y+rows-1,&cell,'m'); put(s,x+cols-1,y+rows-1,&cell,'j');
}

void km_tree_copy(KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows, const KmScreen *from, unsigned from_x, unsigned from_row) {
    unsigned end=km_grid_history(from->grid)+km_grid_rows(from->grid),top=km_grid_history(s->grid); KmCell cell;
    for(unsigned j=0;j<rows && y+j<s->rows && from_row+j<end;++j) {
        unsigned stored=km_grid_line_cells(from->grid,from_row+j);
        for(unsigned i=0;i<cols && x+i<s->cols;++i) {
            if(from_x+i>=stored && x+i>=km_grid_line_cells(s->grid,top+y+j)) break;
            km_grid_get(from->grid,from_x+i,from_row+j,&cell);
            if(i+cell.width>cols) break; /* half of a wide character */
            cell.link=0; /* a number in the other screen's table */
            if(cell.flags&KM_CELL_PADDING) km_grid_set_padding(s->grid,x+i,top+y+j,cell.bg); else km_grid_set(s->grid,x+i,top+y+j,&cell);
        }
    }
    ++s->revision;
}
/* A third of the space goes before the cursor. */
static unsigned around(unsigned cursor, unsigned space, unsigned size) {
    unsigned start=cursor<space/3?0:cursor-space/3;
    if(start+space<=size) return start;
    return space>size?0:size-space;
}
void km_tree_preview(KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows, const KmScreen *from) {
    bool cursor=(from->mode&KM_MODE_CURSOR)!=0; unsigned history=km_grid_history(from->grid);
    unsigned left=cursor?around(from->cx,cols,from->cols):0,top=cursor?around(from->cy,rows,from->rows):0;
    km_tree_copy(s,x,y,cols,rows,from,left,history+top);
    if(!cursor || from->cy<top || from->cy-top>=rows || from->cx<left) return;
    KmCell cell; km_grid_get(from->grid,from->cx,history+from->cy,&cell);
    if(cell.flags&KM_CELL_PADDING) return;
    cell.attr|=KM_ATTR_REVERSE; cell.link=0;
    if(x+from->cx-left+cell.width>s->cols || y+from->cy-top>=s->rows) return;
    km_screen_move(s,(int)(x+from->cx-left),(int)(y+from->cy-top)); km_screen_put_cell(s,&cell);
}

typedef struct { KmCell *items; size_t count; } Cells;
static Cells cells_of(const char *text) {
    size_t left=strlen(text),used; Cells cells={.items=km_alloc((left+1)*sizeof(KmCell))};
    for(;left;text+=used,left-=used) {
        KmCell *cell=&cells.items[cells.count]; used=km_utf8_next_codepoint(text,left,cell);
        if(!used) break;
        uint8_t byte=(uint8_t)*text;
        if(used==1 && byte!='\n' && (byte<' ' || byte>=0x7f)) continue; /* values of options can hold anything */
        if(used==1) { cell->text[0]=(char)byte; cell->size=1; cell->width=byte!='\n'; }
        ++cells.count;
    }
    return cells;
}
static bool is(const Cells *cells, size_t at, char c) { return cells->items[at].size==1 && cells->items[at].text[0]==c; }
bool km_tree_text(KmScreen *s, unsigned x, unsigned cols, unsigned rows, bool more, const KmCell *style, const char *text) {
    if(!rows || !cols) return false;
    Cells cells=cells_of(text); unsigned top=s->cy,left=x+cols>s->cx?x+cols-s->cx:0; size_t at=0;
    for(;;) {
        size_t end=at,next; unsigned width=0;
        for(;end<cells.count && !is(&cells,end,'\n') && width+cells.items[end].width<=left;++end) width+=cells.items[end].width;
        if(end==cells.count) next=end;
        else if(is(&cells,end,'\n') || is(&cells,end,' ')) next=end+1;
        else {
            size_t space=end; while(space>at && !is(&cells,space,' ')) --space;
            next=end;
            if(space!=at) { end=space; next=space+1; }
        }
        for(size_t i=at;i<end;++i) {
            KmCell cell=style?*style:KM_CELL_DEFAULT;
            memcpy(cell.text,cells.items[i].text,sizeof(cell.text)); cell.size=cells.items[i].size; cell.width=cells.items[i].width;
            km_screen_put_cell(s,&cell);
        }
        /* A character that is wider than the box would never fit. */
        bool stuck=next==at && left==cols && next<cells.count;
        at=next;
        if(stuck || s->cy>=top+rows-1 || at==cells.count) break;
        km_screen_move(s,(int)x,(int)s->cy+1); left=cols;
    }
    bool all=at==cells.count; km_free(cells.items);
    if(!all || (s->cy==top+rows-1 && (!more || s->cx==x+cols))) return false;
    if(!more || s->cx==x+cols) km_screen_move(s,(int)x,(int)s->cy+1);
    return true;
}
void km_tree_styled(KmScreen *s, unsigned x, unsigned y, unsigned cols, const KmCell *style, const char *text, bool default_colours) {
    const KmCell plain=KM_CELL_DEFAULT;
    if(x>=s->cols || y>=s->rows || !cols) return;
    km_screen_move(s,(int)x,(int)y); km_styled_draw(s,style?style:&plain,cols,text,NULL,default_colours);
}
KmCell km_tree_style(KmOptions *options, const char *option, KmFormat *format) {
    KmCell cell=KM_CELL_DEFAULT; KmStyle style;
    KmScope nothing={0}; KmFormat *own=format?NULL:km_format_new(&nothing); if(own) km_format_no_jobs(own);
    km_options_style_format(options,option,format?format:own,&style); km_format_free(own);
    km_style_add_to(&style,&cell); return cell;
}
void km_tree_waiting(KmScreen *s, pid_t pid) {
    const KmCell plain=KM_CELL_DEFAULT;
    char *text=pid==-1?km_strdup("WAITING FOR EDITOR"):km_printf("WAITING FOR EDITOR (PID %ld)",(long)pid);
    unsigned length=(unsigned)strlen(text),cols=length+4;
    if(s->cols>=cols && s->rows>=3) {
        unsigned x=(s->cols-cols)/2,y=(s->rows-3)/2;
        km_tree_box(s,x,y,cols,3,NULL); km_screen_clear(s,x+1,y+1,cols-2,1,plain.bg);
        km_screen_move(s,(int)x+2,(int)y+1); km_screen_put_text(s,&plain,text,(int)cols-2);
    }
    km_free(text);
}
