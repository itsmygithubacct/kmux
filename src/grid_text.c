/* SPDX-License-Identifier: MIT */
/* Lines as text: what capture-pane prints. */
#include "colour.h"
#include "grid_lines.h"
#include "utf8.h"
#include <string.h>

enum { CODES_MAX=8191 }; /* tmux cuts the escapes of one cell here */
static void add_escape(KmBuf *b, unsigned flags, const char *after) {
    km_buf_add_string(b,flags&KM_TEXT_OCTAL?"\\033":"\033"); km_buf_add_string(b,after);
}
static void add_colour(KmBuf *b, unsigned flags, bool reset, int32_t old, int32_t new, int base) {
    int before[5],after[5]; unsigned n=km_colour_sgr(new,base,after),n_before=km_colour_sgr(old,base,before);
    if(!n || (!reset && n==n_before && !memcmp(before,after,n*sizeof(*after)))) return;
    if(reset && (after[0]==39 || after[0]==49)) return;
    add_escape(b,flags,"[");
    for(unsigned i=0;i<n;++i) km_buf_printf(b,i?";%d":"%d",after[i]);
    km_buf_add_byte(b,'m');
}
static bool add_link(KmBuf *b, unsigned flags, const char *id, const char *uri) {
    if(strlen(uri)+strlen(id)+17>CODES_MAX) return false;
    add_escape(b,flags,"]8;");
    if(*id) km_buf_printf(b,"id=%s",id);
    km_buf_printf(b,";%s",uri); add_escape(b,flags,flags&KM_TEXT_OCTAL?"\\\\":"\\");
    return true;
}
/* What takes a terminal from the style of one cell to that of the next. */
static void add_style(KmBuf *b, unsigned flags, const KmLinks *links, const KmCell *old, const KmCell *new, bool *linked) {
    static const struct { uint16_t attr; const char *code; } codes[]={
        {KM_ATTR_BRIGHT,"1"},{KM_ATTR_DIM,"2"},{KM_ATTR_ITALICS,"3"},{KM_ATTR_UNDERSCORE,"4"},{KM_ATTR_BLINK,"5"},
        {KM_ATTR_REVERSE,"7"},{KM_ATTR_HIDDEN,"8"},{KM_ATTR_STRIKETHROUGH,"9"},{KM_ATTR_UNDERSCORE_2,"4:2"},
        {KM_ATTR_UNDERSCORE_3,"4:3"},{KM_ATTR_UNDERSCORE_4,"4:4"},{KM_ATTR_UNDERSCORE_5,"4:5"},{KM_ATTR_OVERLINE,"5:3"}};
    enum { SHOWN=0x3FFF&~KM_ATTR_CHARSET };
    unsigned have=old->attr; bool any=false;
    bool reset=(have&~(unsigned)new->attr&SHOWN) || (old->us!=KM_COLOUR_DEFAULT && new->us==KM_COLOUR_DEFAULT);
    if(reset) { have&=KM_ATTR_CHARSET; add_escape(b,flags,"[0"); any=true; }
    for(size_t i=0;i<KM_COUNT(codes);++i) if(new->attr&~have&codes[i].attr) {
        if(any) km_buf_add_byte(b,';'); else add_escape(b,flags,"[");
        km_buf_add_string(b,codes[i].code); any=true;
    }
    if(any) km_buf_add_byte(b,'m');
    add_colour(b,flags,reset,old->fg,new->fg,30);
    add_colour(b,flags,reset,old->bg,new->bg,40);
    add_colour(b,flags,reset,old->us,new->us,50);
    if((new->attr^have)&KM_ATTR_CHARSET) {
        bool on=(new->attr&KM_ATTR_CHARSET)!=0;
        if(flags&KM_TEXT_OCTAL) km_buf_add_string(b,on?"\\016":"\\017"); else km_buf_add_byte(b,on?0x0E:0x0F);
    }
    if(links && old->link!=new->link) {
        const char *uri,*id;
        if(km_links_get(links,new->link,&uri,&id,NULL)) *linked=add_link(b,flags,id,uri);
        else if(*linked) { add_link(b,flags,"",""); *linked=false; }
    }
}
static void add_codes(KmBuf *out, const KmBuf *codes) {
    size_t n=km_buf_length(codes); km_buf_add(out,km_buf_data(codes),n>CODES_MAX?CODES_MAX:n);
}
char *km_grid_text(const KmGrid *g, const KmLinks *links, unsigned x, unsigned row, unsigned cols,
                   unsigned flags, KmCell *last) {
    KmBuf out={0},codes={0}; bool linked=false;
    unsigned end=flags&KM_TEXT_EMPTY_CELLS?km_grid_line_size(g,row):km_grid_line_cells(g,row);
    if(x<end && cols<end-x) end=x+cols;
    /* Most lines of a long history are plain, and can be copied whole. */
    if(x<end && grid_line(g,row)->flags&LINE_PACKED && !(flags&(KM_TEXT_ESCAPES|KM_TEXT_OCTAL))) { km_grid_add_text(g,x,row,end,&out); x=end; }
    for(;x<end;++x) {
        KmCell c; km_grid_get(g,x,row,&c);
        if(c.flags&KM_CELL_PADDING) continue;
        if(last && (flags&KM_TEXT_ESCAPES)) {
            km_buf_clear(&codes); add_style(&codes,flags,links,last,&c,&linked); *last=c; add_codes(&out,&codes);
        }
        if(c.flags&KM_CELL_TAB) km_buf_add_byte(&out,'\t');
        else if((flags&KM_TEXT_OCTAL) && c.size==1 && c.text[0]=='\\') km_buf_add_string(&out,"\\\\");
        else km_buf_add(&out,c.text,c.size);
    }
    /* tmux adds the end of the link to the escapes of the last cell and prints both. */
    if(linked) { add_link(&codes,flags,"",""); add_codes(&out,&codes); }
    while((flags&KM_TEXT_TRIM) && km_buf_length(&out) && out.data[out.end-1]==' ') --out.end;
    km_buf_free(&codes);
    return km_buf_take(&out);
}

bool km_grid_add_text(const KmGrid *g, unsigned x, unsigned row, unsigned end, KmBuf *out) {
    if(row>=grid_total(g) || x>=end) return true;
    const Line *l=grid_line(g,row); unsigned n=l->stored<l->size?l->stored:l->size; bool plain=true;
    if(n>end) n=end;
    uint8_t *to=km_buf_reserve(out,end-x),*start=to;
    if(l->flags&LINE_PACKED) for(;x<n;++x) { uint8_t c=l->u.packed[x]; *to++=c?c:' '; }
    else for(;x<n;++x) {
        const Cell *c=&l->u.cells[x];
        if(!(c->flags&(CELL_EXTENDED|KM_CELL_PADDING)) && c->ch>=' ' && c->ch<0x7f) { *to++=c->ch; continue; }
        plain=false; if(c->flags&KM_CELL_PADDING && !(c->flags&CELL_EXTENDED)) continue;
        KmCell cell; line_get(l,x,&cell); if(cell.flags&KM_CELL_PADDING) continue;
        out->end+=(size_t)(to-start);
        if(cell.flags&KM_CELL_TAB) km_buf_add_byte(out,'\t'); else km_buf_add(out,cell.text,cell.size);
        to=start=km_buf_reserve(out,end-x);
    }
    if(x<end) { memset(to,' ',end-x); to+=end-x; }
    out->end+=(size_t)(to-start);
    return plain;
}

/* ---- every cell, for tests and reports ---- */

typedef struct { unsigned ours,theirs; const char *name; } Flag;
static void add_flags(KmBuf *b, const Flag *flag, size_t n, unsigned flags) {
    unsigned number=0; const char *before="";
    km_buf_add_string(b,"=");
    for(;n--;++flag) if(flags&flag->ours) { km_buf_printf(b,"%s%s",before,flag->name); before=","; number|=flag->theirs; }
    km_buf_printf(b,"%s[%x]",number?"":"NONE",number);
}
static void add_cell(KmBuf *b, const KmLinks *links, const KmCell *c) {
    enum { FG256=0x100, BG256=0x200 };
    static const Flag flags[]={{FG256,1,"FG256"},{BG256,2,"BG256"},{KM_CELL_PADDING,4,"PADDING"},
        {KM_CELL_SELECTED,0x10,"SELECTED"},{KM_CELL_CLEARED,0x40,"CLEARED"},{KM_CELL_TAB,0x80,"TAB"},
        {KM_CELL_NOPALETTE,0x20,"NOPALETTE"}};
    static const Flag attrs[]={{0x80,0x80,"CHARSET"},{1,1,"BRIGHT"},{2,2,"DIM"},{4,4,"UNDERSCORE"},{8,8,"BLINK"},
        {0x10,0x10,"REVERSE"},{0x20,0x20,"HIDDEN"},{0x40,0x40,"ITALICS"},{0x100,0x100,"STRIKETHROUGH"},
        {0x200,0x200,"UNDERSCORE_2"},{0x400,0x400,"UNDERSCORE_3"},{0x800,0x800,"UNDERSCORE_4"},
        {0x1000,0x1000,"UNDERSCORE_5"},{0x2000,0x2000,"OVERLINE"}};
    char *text=km_utf8_vis(c->text,c->size,KM_VIS_OCTAL|KM_VIS_CSTYLE|KM_VIS_TAB|KM_VIS_NL); const char *uri="NONE",*id="NONE";
    km_buf_printf(b,"data=(%u,%u,%s) flags",c->width,c->size,text); km_free(text);
    add_flags(b,flags,KM_COUNT(flags),c->flags|(c->fg&KM_COLOUR_256?FG256:0u)|(c->bg&KM_COLOUR_256?BG256:0u));
    km_buf_add_string(b," attr"); add_flags(b,attrs,KM_COUNT(attrs),c->attr);
    km_buf_printf(b," fg=%s[%x]",km_colour_name(c->fg),(unsigned)c->fg);
    km_buf_printf(b," bg=%s[%x]",km_colour_name(c->bg),(unsigned)c->bg);
    km_buf_printf(b," us=%s[%x]",km_colour_name(c->us),(unsigned)c->us);
    if(links && c->link && km_links_get(links,c->link,&uri,&id,NULL) && !*id) id="NONE";
    km_buf_printf(b," link=%s linkid=%s\n",uri,id);
}
char *km_grid_dump(const KmGrid *g, const KmLinks *links) {
    static const Flag flags[]={{KM_LINE_WRAPPED,1,"WRAPPED"},{KM_LINE_EXTENDED,2,"EXTENDED"},{KM_LINE_DEAD,4,"DEAD"},
        {KM_LINE_PROMPT,8,"START_PROMPT"},{KM_LINE_SECOND_PROMPT,0x10,"SECOND_PROMPT"},
        {KM_LINE_COMMAND,0x20,"START_COMMAND"},{KM_LINE_OUTPUT,0x40,"START_OUTPUT"},
        {KM_LINE_OUTPUT_END,0x80,"END_OUTPUT"},{KM_LINE_LINK,0x100,"HYPERLINK"}};
    KmBuf b={0}; unsigned history=km_grid_history(g),cols=km_grid_cols(g);
    km_buf_printf(&b,"G %ux%u (%u/%u)\n",cols,km_grid_rows(g),history,km_grid_history_limit(g));
    for(unsigned y=0;y<history+km_grid_rows(g);++y) {
        km_buf_printf(&b,"\tL %u (",y);
        if(y<history) km_buf_add_byte(&b,'-'); else km_buf_printf(&b,"%u",y-history);
        km_buf_add_string(&b,") flags"); add_flags(&b,flags,KM_COUNT(flags),km_grid_line_flags(g,y));
        km_buf_printf(&b," %u/%u",km_grid_line_cells(g,y),km_grid_line_size(g,y));
        if(km_grid_line_flags(g,y)&KM_LINE_MARKS) {
            KmLineMarks m=km_grid_line_marks(g,y);
            km_buf_printf(&b," osc133=%u,%u,%u,%u,%u",m.prompt,m.command,m.output,m.output_end,m.status);
        }
        km_buf_add_byte(&b,'\n');
        for(unsigned x=0;x<cols;++x) {
            KmCell c; km_grid_get(g,x,y,&c); km_buf_printf(&b,"\t\tC %u,%u ",y,x); add_cell(&b,links,&c);
        }
    }
    return km_buf_take(&b);
}
