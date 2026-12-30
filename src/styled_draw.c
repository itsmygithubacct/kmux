/* SPDX-License-Identifier: ISC */
/* The parts of a line and how they share it are those of format-draw.c in tmux 3.8a:
 *
 * Copyright (c) 2019 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "style.h"
#include "format.h"
#include "links.h"
#include "styled.h"
#include "utf8.h"
#include <string.h>

/* A line is made in parts, which are then put where there is room. */
enum { LEFT, CENTRE, RIGHT, ABSOLUTE, LIST, LIST_LEFT, LIST_RIGHT, AFTER, PARTS };
typedef struct { KmCell *cells; unsigned count,capacity; } Part;
typedef struct { KmStyleRange range; unsigned part; } Range;
typedef struct {
    KmScreen *screen; unsigned left,width; int x; /* where the line starts, how wide it is, where the last part went */
    Part parts[PARTS]; unsigned size[PARTS];      /* what is there and what is shown */
    Range *ranges; size_t range_count,range_capacity;
    int focus_start,focus_end;
} Line;

static void part_push(Part *p, const KmCell *cell) {
    if(p->count==p->capacity) {
        p->capacity=p->capacity?p->capacity*2:64;
        p->cells=km_realloc(p->cells,p->capacity,sizeof *p->cells);
    }
    p->cells[p->count++]=*cell;
}
static void pad(Part *p, int32_t bg) {
    KmCell cell=KM_CELL_DEFAULT;
    cell.flags=KM_CELL_PADDING; cell.width=0; cell.bg=bg; part_push(p,&cell);
}
static void add_cell(Part *p, const KmCell *cell) {
    KmCell *last=NULL;
    if(p->count) {
        unsigned back=p->count>1 && p->cells[p->count-1].flags&KM_CELL_PADDING?2:1;
        last=&p->cells[p->count-back];
        if(last->width!=back || last->flags&KM_CELL_PADDING) last=NULL;
    }
    switch(km_utf8_combine(last,cell)) {
        case KM_COMBINE_NONE: part_push(p,cell); for(unsigned i=1;i<cell->width;++i) pad(p,cell->bg); break;
        case KM_COMBINE_WIDER: pad(p,last->bg); break;
        case KM_COMBINE_DROP: case KM_COMBINE_ADDED: break;
    }
}
static void add_text(Part *p, const KmCell *style, const char *text, size_t size, unsigned width) {
    KmCell cell=*style;
    memset(cell.text,0,sizeof cell.text); memcpy(cell.text,text,size);
    cell.size=(uint8_t)size; cell.width=(uint8_t)width; add_cell(p,&cell);
}

/* Putting parts on the screen. */
static void move(Line *line, unsigned offset) {
    int x=(int)(line->left+offset);
    if(x==-1) return; /* tmux: "leave it", when a part begins one column before the line */
    line->x=x<0 || (unsigned)x>=line->screen->cols?(int)line->screen->cols-1:x;
}
static void copy(Line *line, const Part *p, unsigned offset, unsigned start, unsigned width) {
    move(line,offset);
    KmGrid *grid=line->screen->grid; unsigned x=(unsigned)line->x,row=km_grid_history(grid)+line->screen->cy;
    for(unsigned i=start;i<start+width && i<p->count && x<line->screen->cols;++i,++x) {
        const KmCell *cell=&p->cells[i];
        if(i+cell->width>start+width) break; /* half of a wide character */
        if(cell->flags&KM_CELL_PADDING) km_grid_set_padding(grid,x,row,cell->bg); else km_grid_set(grid,x,row,cell);
    }
}
static void put(Line *line, unsigned part, unsigned offset, unsigned start, unsigned width) {
    size_t kept=0;
    copy(line,&line->parts[part],offset,start,width);
    for(size_t i=0;i<line->range_count;++i) {
        Range r=line->ranges[i];
        if(r.part==part) {
            if(r.range.end<=start || r.range.start>=start+width) continue;
            if(r.range.start<start) r.range.start=start;
            if(r.range.end>start+width) r.range.end=start+width;
            r.range.start+=offset-start; r.range.end+=offset-start;
        }
        line->ranges[kept++]=r;
    }
    line->range_count=kept;
}
/* The list, or as much as there is room for around what has the focus. */
static void put_list(Line *line, unsigned offset, unsigned width) {
    const Part *list=&line->parts[LIST],*before=&line->parts[LIST_LEFT],*behind=&line->parts[LIST_RIGHT];
    if(width>=list->count) { put(line,LIST,offset,0,width); return; }
    unsigned centre=(unsigned)(line->focus_start+(line->focus_end-line->focus_start)/2);
    unsigned start=centre<width/2?0:centre-width/2;
    if(start+width>list->count) start=list->count-width;
    if(start && width>before->count) {
        copy(line,before,offset,0,before->count);
        offset+=before->count; start+=before->count; width-=before->count;
    }
    if(start+width<list->count && width>behind->count) {
        copy(line,behind,offset+width-behind->count,0,behind->count); width-=behind->count;
    }
    put(line,LIST,offset,start,width);
}
static void put_absolute(Line *line) {
    unsigned width=line->size[ABSOLUTE]<line->width?line->size[ABSOLUTE]:line->width;
    put(line,ABSOLUTE,(line->width-width)/2,0,width);
}
/* Makes parts smaller until they fit, the first ones first. */
static void fit(Line *line, const unsigned *order, size_t count) {
    uint64_t total=0;
    for(size_t i=0;i<count;++i) total+=line->size[order[i]];
    for(size_t i=0;i<count && total>line->width;++i) {
        unsigned *size=&line->size[order[i]]; uint64_t over=total-line->width,less=over<*size?over:*size;
        *size-=(unsigned)less; total-=less;
    }
}
#define FIT(line,...) fit(line,(const unsigned[]){__VA_ARGS__},sizeof((const unsigned[]){__VA_ARGS__})/sizeof(unsigned))
/* From the middle of what there is, to the middle of from and to. */
static void put_centre(Line *line, unsigned from, unsigned to) {
    unsigned size=line->size[CENTRE];
    put(line,CENTRE,from+(to-from)/2-size/2,line->parts[CENTRE].count/2-size/2,size);
}
static void put_left(Line *line) { put(line,LEFT,0,0,line->size[LEFT]); }
static void put_right(Line *line) {
    put(line,RIGHT,line->width-line->size[RIGHT],line->parts[RIGHT].count-line->size[RIGHT],line->size[RIGHT]);
}
static void arrange_plain(Line *line) {
    for(unsigned i=0;i<PARTS;++i) line->size[i]=line->parts[i].count;
    FIT(line,CENTRE,RIGHT,LEFT);
    put_left(line); put_right(line); put_centre(line,line->size[LEFT],line->width-line->size[RIGHT]); put_absolute(line);
}
static void focus(Line *line, unsigned otherwise) {
    if(line->focus_start==-1 || line->focus_end==-1) line->focus_start=line->focus_end=(int)otherwise;
}
/* align: where the list is. */
static void arrange(Line *line, KmAlign align) {
    unsigned *size=line->size,width=line->width,middle,at;
    for(unsigned i=0;i<PARTS;++i) size[i]=line->parts[i].count;
    if(align==KM_ALIGN_DEFAULT) { arrange_plain(line); return; }
    if(align==KM_ALIGN_ABSOLUTE_CENTRE) {
        /* The list and what is around it go over the others. */
        FIT(line,CENTRE,RIGHT,LEFT); FIT(line,LIST,AFTER,ABSOLUTE);
        put_left(line); put_right(line);
        middle=size[LEFT]+(width-size[RIGHT]-size[LEFT])/2;
        put(line,CENTRE,middle-size[CENTRE],0,size[CENTRE]);
        focus(line,line->parts[LIST].count/2);
        at=(width-size[LIST]-size[ABSOLUTE])/2;
        put(line,ABSOLUTE,at,0,size[ABSOLUTE]); at+=size[ABSOLUTE];
        put_list(line,at,size[LIST]); at+=size[LIST];
        put(line,AFTER,at,0,size[AFTER]);
        return;
    }
    if(align==KM_ALIGN_CENTRE) FIT(line,LIST,AFTER,CENTRE,RIGHT,LEFT); else FIT(line,CENTRE,LIST,RIGHT,AFTER,LEFT);
    /* Without room for the list, tmux also loses what comes after it. */
    if(!size[LIST]) { arrange_plain(line); return; }
    put_left(line);
    if(align==KM_ALIGN_LEFT) {
        put_right(line); at=size[LEFT]+size[LIST];
        put(line,AFTER,at,0,size[AFTER]); put_centre(line,at+size[AFTER],width-size[RIGHT]);
        focus(line,0); put_list(line,size[LEFT],size[LIST]);
    } else if(align==KM_ALIGN_CENTRE) {
        put_right(line); middle=size[LEFT]+(width-size[RIGHT]-size[LEFT])/2; at=middle-size[LIST]/2;
        put(line,CENTRE,at-size[CENTRE],0,size[CENTRE]); put(line,AFTER,at+size[LIST],0,size[AFTER]);
        focus(line,line->parts[LIST].count/2); put_list(line,at,size[LIST]);
    } else {
        put(line,AFTER,width-size[AFTER],line->parts[AFTER].count-size[AFTER],size[AFTER]);
        at=width-size[RIGHT]-size[LIST]-size[AFTER];
        put(line,RIGHT,at,0,size[RIGHT]); put_centre(line,size[LEFT],at);
        focus(line,0); put_list(line,at+size[RIGHT],size[LIST]);
    }
    put_absolute(line);
}

/* Reading the text. */
typedef struct {
    Line *line; KmCell first,normal; /* what "default" means, at first and now */
    KmStyle style; bool default_colours,want_ranges;
    unsigned part,map[KM_ALIGN_ABSOLUTE_CENTRE+1]; KmAlign list_align; int32_t fill; bool filled;
    enum { BEFORE_LIST, IN_LIST, AFTER_LIST } list;
    Range open; bool is_open;
} Reader;
static bool same_range(const KmStyleRange *r, const KmStyle *style) {
    if(r->type!=style->range) return false;
    switch(r->type) {
        case KM_RANGE_PANE: case KM_RANGE_WINDOW: case KM_RANGE_SESSION: return r->argument==style->range_argument;
        case KM_RANGE_USER: return !strcmp(r->string,style->range_string);
        default: return true;
    }
}
static void read_list(Reader *r) {
    Line *line=r->line; int at=(int)line->parts[LIST].count; bool focused=line->focus_start!=-1 && line->focus_end==-1;
    switch(r->style.list) {
        case KM_LIST_ON:
            if(r->list!=IN_LIST) { r->is_open=false; r->list=IN_LIST; r->list_align=r->style.align; }
            if(focused) line->focus_end=at;
            r->part=LIST;
            break;
        case KM_LIST_FOCUS:
            if(r->list==IN_LIST && line->focus_start==-1) line->focus_start=at;
            break;
        case KM_LIST_OFF:
            if(r->list==IN_LIST) {
                r->is_open=false; r->list=AFTER_LIST;
                if(focused) line->focus_end=at;
                r->map[r->list_align]=AFTER;
                if(r->list_align==KM_ALIGN_LEFT) r->map[KM_ALIGN_DEFAULT]=AFTER;
            }
            r->part=r->map[r->style.align];
            break;
        case KM_LIST_LEFT_MARKER: case KM_LIST_RIGHT_MARKER: {
            unsigned marker=r->style.list==KM_LIST_LEFT_MARKER?LIST_LEFT:LIST_RIGHT;
            if(r->list!=IN_LIST || line->parts[marker].count) break; /* the first one counts */
            r->is_open=false;
            if(focused) line->focus_start=line->focus_end=-1;
            r->part=marker;
        }
    }
}
static void read_range(Reader *r) {
    Line *line=r->line; const KmStyle *style=&r->style; unsigned at=line->parts[r->part].count;
    if(r->is_open && !same_range(&r->open.range,style)) {
        r->is_open=false;
        if(at!=r->open.range.start) {
            if(line->range_count==line->range_capacity) {
                line->range_capacity=line->range_capacity?line->range_capacity*2:16;
                line->ranges=km_realloc(line->ranges,line->range_capacity,sizeof *line->ranges);
            }
            r->open.range.end=at; line->ranges[line->range_count++]=r->open;
        }
    }
    if(r->is_open || style->range==KM_RANGE_NONE) return;
    r->is_open=true;
    r->open=(Range){.range={.type=style->range,.argument=style->range_argument,.start=at},.part=r->part};
    memcpy(r->open.range.string,style->range_string,sizeof r->open.range.string);
}
static void read_style(Reader *r, const char *text, size_t n) {
    KmStyle old=r->style; char *copied=km_strndup(text,n); bool good=km_style_parse(&r->style,&r->normal,copied);
    km_free(copied);
    if(!good) return;
    KmStyle *style=&r->style;
    if(r->default_colours) { style->cell.fg=r->first.fg; style->cell.bg=r->first.bg; }
    /* The address is also the id, so that the same link is one link and stays so. */
    const char *link=km_style_link(style); KmLinks *links=r->line->screen->links;
    style->cell.link=link && links?km_links_put(links,link,link):0;
    if(style->fill!=KM_COLOUR_DEFAULT) { r->fill=style->fill; r->filled=true; }
    switch(style->default_type) {
        case KM_STYLE_DEFAULT_BASE: break;
        case KM_STYLE_DEFAULT_PUSH: r->normal=old.cell; break;
        case KM_STYLE_DEFAULT_POP: r->normal=r->first; break;
        case KM_STYLE_DEFAULT_SET: r->first=r->normal=old.cell; break;
    }
    style->default_type=KM_STYLE_DEFAULT_BASE;
    read_list(r);
    if(r->want_ranges) read_range(r);
}
/* False if a style has no end. Then nothing is drawn. */
static bool read_all(Reader *r, const char *text) {
    while(*text) {
        Part *part=&r->line->parts[r->part]; const KmCell *cell=&r->style.cell; unsigned width=1; size_t n;
        if(*text=='#' && text[1] && text[1]!='[') {
            n=strspn(text,"#"); text+=n;
            bool bracket=*text=='[',even=n%2==0;
            if(bracket) { if(even) ++text; else --text; if(r->style.ignore) continue; }
            for(size_t i=bracket?n/2:(n+1)/2;i--;) add_text(part,cell,"#",1,1);
            if(bracket && even) add_text(part,cell,"[",1,1);
        } else if(*text=='#' && text[1]=='[' && !r->style.ignore) {
            const char *end=km_format_skip(text+2,"]");
            if(!end) return false;
            read_style(r,text+2,(size_t)(end-text-2)); text=end+1;
        } else {
            n=km_styled_character(text,&width,NULL);
            if(n || (*text>=0x20 && *text<=0x7e)) add_text(part,cell,text,n?n:1,width);
            text+=n?n:1;
        }
    }
    return true;
}
void km_styled_draw(KmScreen *screen, const KmCell *base, unsigned width, const char *text, KmStyleRanges *ranges,
                    bool default_colours) {
    if(!screen->cols || !screen->rows) return;
    Line line={.screen=screen,.left=screen->cx,.width=width,.x=(int)screen->cx,.focus_start=-1,.focus_end=-1};
    Reader r={.line=&line,.first=*base,.normal=*base,.default_colours=default_colours,.want_ranges=ranges!=NULL,
              .map={LEFT,LEFT,CENTRE,RIGHT,ABSOLUTE},.list_align=KM_ALIGN_DEFAULT};
    km_style_from_cell(&r.style,base);
    if(read_all(&r,text)) {
        if(r.filled) {
            KmCell cell=KM_CELL_DEFAULT; cell.bg=r.fill;
            unsigned row=km_grid_history(screen->grid)+screen->cy;
            for(unsigned x=screen->cx;x<screen->cols && x-screen->cx<width;++x) km_grid_set(screen->grid,x,row,&cell);
        }
        arrange(&line,r.list_align);
        ++screen->revision;
        for(size_t i=0;ranges && i<line.range_count;++i) {
            ranges->items=km_realloc(ranges->items,ranges->count+1,sizeof *ranges->items);
            ranges->items[ranges->count++]=line.ranges[i].range;
        }
    }
    for(unsigned i=0;i<PARTS;++i) km_free(line.parts[i].cells);
    km_free(line.ranges);
}
