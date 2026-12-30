/* SPDX-License-Identifier: MIT */
#ifndef KMUX_TEST_TERMINAL_H
#define KMUX_TEST_TERMINAL_H
/* A small terminal, to see what bytes from the terminal writer really do. It knows only what the writer
 * may send, and counts anything else as a mistake. Its habits can be changed to those of other terminals. */
#include "cell.h"
#include "utf8.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "terminal_images.h"

typedef struct {
    bool am,xenl,bce;
    int narrow_emoji,wide_emoji; /* disagree about the width of characters like these */
    unsigned cols,rows; KmCell *cells; bool *wrapped;
    unsigned x,y; bool pending;
    KmCell pen; unsigned top,bottom; bool wrap,cursor,charset; unsigned style;
    char link[256]; unsigned links; char seen[64][256];
    bool sync; unsigned mistakes,scrolled; char mistake[128]; KmCell last;
    char title[128]; TermImages images;
} Terminal;

static void term_mistake(Terminal *t, const char *what, const char *p, size_t n) {
    if(!t->mistakes++) snprintf(t->mistake,sizeof(t->mistake),"%s: %.*s",what,(int)(n>40?40:n),p);
}
static KmCell term_blank(const Terminal *t) { KmCell c=KM_CELL_DEFAULT; if(t->bce) c.bg=t->pen.bg; return c; }
static KmCell *term_cell(const Terminal *t, unsigned x, unsigned y) { return &t->cells[y*t->cols+x]; }
static void term_free(Terminal *t) { free(t->cells); free(t->wrapped); free(t->images.pixels); t->images.pixels=NULL; }
static void term_garbage(Terminal *t, unsigned seed) {
    for(unsigned i=0;i<t->cols*t->rows;++i) { KmCell c=KM_CELL_DEFAULT; c.text[0]=(char)('A'+(i*7+seed)%26); c.bg=(int32_t)(i%7); t->cells[i]=c; t->images.pixels[i]=999; }
}
static void term_init(Terminal *t, unsigned cols, unsigned rows) {
    t->cols=cols; t->rows=rows; t->cells=calloc((size_t)cols*rows,sizeof(KmCell)); t->wrapped=calloc(rows,sizeof(bool)); t->images.pixels=calloc((size_t)cols*rows,sizeof(unsigned));
    t->pen=KM_CELL_DEFAULT; t->bottom=rows-1; t->wrap=t->cursor=true;
    term_garbage(t,1);
}
/* A character of which one half goes away becomes blank. */
static void term_split(Terminal *t, unsigned x, unsigned y) {
    if(x<t->cols && term_cell(t,x,y)->flags&KM_CELL_PADDING) {
        KmCell blank=KM_CELL_DEFAULT; *term_cell(t,x,y)=blank;
        if(x) *term_cell(t,x-1,y)=blank;
    }
}
static void term_erase(Terminal *t, unsigned x, unsigned end, unsigned y) {
    term_split(t,x,y); term_split(t,end,y);
    for(;x<end;++x) { *term_cell(t,x,y)=term_blank(t); t->images.pixels[y*t->cols+x]=0; }
    if(end==t->cols) t->wrapped[y]=false;
}
static void term_scroll(Terminal *t, int n) {
    size_t row=t->cols*sizeof(KmCell);
    ++t->scrolled; term_scroll_images(&t->images,n,(int)t->top,(int)t->bottom,!t->top && t->bottom==t->rows-1);
    unsigned *pixels=t->images.pixels+(size_t)t->top*t->cols; size_t numbers=(t->bottom-t->top)*t->cols*sizeof(*pixels);
    for(;n>0;--n) {
        memmove(pixels,pixels+t->cols,numbers); memmove(term_cell(t,0,t->top),term_cell(t,0,t->top)+t->cols,(t->bottom-t->top)*row);
        memmove(t->wrapped+t->top,t->wrapped+t->top+1,t->bottom-t->top); term_erase(t,0,t->cols,t->bottom);
    }
    for(;n<0;++n) {
        memmove(pixels+t->cols,pixels,numbers); memmove(term_cell(t,0,t->top)+t->cols,term_cell(t,0,t->top),(t->bottom-t->top)*row);
        memmove(t->wrapped+t->top+1,t->wrapped+t->top,t->bottom-t->top); term_erase(t,0,t->cols,t->top);
    }
}
static void term_line_feed(Terminal *t) {
    if(t->y==t->bottom) term_scroll(t,1); else if(t->y+1<t->rows) ++t->y;
}
static void term_print(Terminal *t, KmCell c) {
    if(c.width>t->cols) return; /* there is no room for it anywhere */
    if(t->pending || t->x+c.width>t->cols) {
        if(t->wrap && t->am) { t->wrapped[t->y]=true; t->x=0; term_line_feed(t); }
        else t->x=t->cols-c.width;
        t->pending=false;
    }
    term_split(t,t->x,t->y); term_split(t,t->x+c.width,t->y);
    c.attr=t->pen.attr; c.fg=t->pen.fg; c.bg=t->pen.bg; c.us=t->pen.us; c.link=t->pen.link; c.flags=0;
    *term_cell(t,t->x,t->y)=c; for(unsigned i=0;i<c.width;++i) t->images.pixels[t->y*t->cols+t->x+i]=0;
    if(c.width==2) { KmCell rest=c; rest.flags=KM_CELL_PADDING; rest.size=0; *term_cell(t,t->x+1,t->y)=rest; }
    if(t->x+c.width==t->cols) t->wrapped[t->y]=false;
    t->x+=c.width; t->last=c;
    if(t->x<t->cols) return;
    if(!t->am || !t->wrap) t->x=t->cols-1;
    else if(t->xenl) { t->x=t->cols-1; t->pending=true; }
    else { t->wrapped[t->y]=true; t->x=0; term_line_feed(t); }
}
static size_t term_text(Terminal *t, const char *p, size_t n) {
    static const char letters[]="`afgjklmnopqrstuvwxyz~"; uint32_t code; KmCell c=KM_CELL_DEFAULT; size_t used;
    if(t->charset) {
        if(!strchr(letters,*p)) term_mistake(t,"line drawing",p,1);
        c.text[0]=*p; c.attr=0; t->pen.attr|=KM_ATTR_CHARSET; term_print(t,c); t->pen.attr&=(uint16_t)~KM_ATTR_CHARSET; return 1;
    }
    int first=km_utf8_decode(p,n,&code);
    if(first<1) { term_mistake(t,"bad UTF-8",p,n); return 1; }
    used=(size_t)first; c.width=(uint8_t)km_utf8_width(code);
    for(size_t at=used;at<n;) { /* combining marks belong to it */
        int more=km_utf8_decode(p+at,n-at,&code);
        if(more<1 || !((code>=0x300 && code<0x370) || code==0xfe0f || code==0x200d || (code>=0x1f3fb && code<=0x1f3ff))) break;
        bool joiner=code==0x200d;
        at+=(size_t)more; used=at;
        if(code==0xfe0f) c.width=2;
        if(joiner && (more=km_utf8_decode(p+at,n-at,&code))>0) { at+=(size_t)more; used=at; }
    }
    if(used>KM_CELL_BYTES) used=KM_CELL_BYTES;
    memcpy(c.text,p,used); c.size=(uint8_t)used;
    if((uint8_t)*p>=0xf0 && memcmp(p,"\364\216\273\256",4)) c.width=t->narrow_emoji?1:2;
    if(used==3 && !memcmp(p,"\342\234\224",3) && t->wide_emoji) c.width=2;
    term_print(t,c); return used;
}
static void term_sgr(Terminal *t, const int *v, unsigned n, const char *p, size_t size) {
    static const uint16_t attrs[]={0,KM_ATTR_BRIGHT,KM_ATTR_DIM,KM_ATTR_ITALICS,KM_ATTR_UNDERSCORE,KM_ATTR_BLINK,0,KM_ATTR_REVERSE,KM_ATTR_HIDDEN,KM_ATTR_STRIKETHROUGH};
    const KmCell plain=KM_CELL_DEFAULT;
    for(unsigned i=0;i<n;++i) {
        int a=v[i]; int32_t *colour=a/10==4 || a/10==10?&t->pen.bg:&t->pen.fg;
        if(!a) { uint32_t link=t->pen.link; t->pen=plain; t->pen.link=link; t->charset=false; }
        else if(a<10 && attrs[a]) t->pen.attr|=attrs[a];
        else if(a==53) t->pen.attr|=KM_ATTR_OVERLINE;
        else if(a==39) t->pen.fg=KM_COLOUR_DEFAULT;
        else if(a==49) t->pen.bg=KM_COLOUR_DEFAULT;
        else if(a==59) t->pen.us=KM_COLOUR_DEFAULT;
        else if((a>=30 && a<38) || (a>=40 && a<48)) *colour=a%10;
        else if((a>=90 && a<98) || (a>=100 && a<108)) *colour=90+a%10;
        else if((a==38 || a==48) && i+2<n && v[i+1]==5) { *colour=KM_COLOUR_256|v[i+2]; i+=2; }
        else if((a==38 || a==48) && i+4<n && v[i+1]==2) { *colour=KM_RGB(v[i+2],v[i+3],v[i+4]); i+=4; }
        else term_mistake(t,"SGR",p,size);
    }
}
static size_t term_csi(Terminal *t, const char *p, size_t n) {
    int v[16]={0}; unsigned count=0; size_t i=2; char mark=0,middle=0; bool colons=false;
    if(i<n && strchr("?><",p[i])) mark=p[i++];
    for(;i<n;++i) {
        if(p[i]>='0' && p[i]<='9') { if(count<16) v[count]=v[count]*10+(p[i]-'0'); }
        else if(p[i]==';' || p[i]==':') { colons|=p[i]==':'; if(count<15) ++count; }
        else if(p[i]>=' ' && p[i]<'0') middle=p[i];
        else break;
    }
    if(i>=n) { term_mistake(t,"unfinished",p,n); return n; }
    ++count; ++i;
    char f=p[i-1]; int one=v[0]?v[0]:1; unsigned x=t->x,y=t->y;
#define LIMIT(value,low,high) ((value)<(int)(low)?(low):(value)>(int)(high)?(high):(unsigned)(value))
    if(mark=='?' && (f=='h' || f=='l')) {
        bool on=f=='h';
        if(v[0]==7) t->wrap=on;
        else if(v[0]==25) t->cursor=on;
        else if(v[0]==2026) t->sync=on;
        else if(v[0]!=1 && v[0]!=12 && v[0]!=1049 && v[0]!=2004 && v[0]!=2031 && (v[0]<1000 || v[0]>1006)) term_mistake(t,"mode",p,i);
        return i;
    }
    if(mark || middle) {
        if(!(middle==' ' && f=='q') && !strchr("cqnpmu",f)) term_mistake(t,"private sequence",p,i);
        return i;
    }
    switch(f) {
        case 'm':
            if(!colons) term_sgr(t,v,count,p,i);
            else if(v[0]==4) t->pen.attr|=v[1]==1?KM_ATTR_UNDERSCORE:v[1]==2?KM_ATTR_UNDERSCORE_2:v[1]==3?KM_ATTR_UNDERSCORE_3:v[1]==4?KM_ATTR_UNDERSCORE_4:KM_ATTR_UNDERSCORE_5;
            else if(v[0]==58) t->pen.us=v[1]==5?KM_COLOUR_256|v[2]:KM_RGB(v[count-3],v[count-2],v[count-1]);
            else term_mistake(t,"SGR with colons",p,i);
            return i;
        case 'H': y=LIMIT(one-1,0,t->rows-1); x=LIMIT((count>1 && v[1]?v[1]:1)-1,0,t->cols-1); break;
        case 'G': x=LIMIT(one-1,0,t->cols-1); break;
        case 'd': y=LIMIT(one-1,0,t->rows-1); break;
        case 'A': y=LIMIT((int)y-one,0,t->rows-1); break;
        case 'B': y=LIMIT((int)y+one,0,t->rows-1); break;
        case 'C': x=LIMIT((int)x+one,0,t->cols-1); break;
        case 'D': x=LIMIT((int)x-one,0,t->cols-1); break;
        case 'r': t->top=LIMIT(one-1,0,t->rows-1); t->bottom=count>1 && v[1]?LIMIT(v[1]-1,0,t->rows-1):t->rows-1; x=y=0; break;
        case 'K': if(v[0]) term_mistake(t,"EL",p,i); term_erase(t,x,t->cols,y); break;
        case 'X': term_erase(t,x,LIMIT((int)x+one,0,t->cols),y); return i;
        case 'J':
            if(v[0]==2) { x=0; for(unsigned row=0;row<t->rows;++row) term_erase(t,0,t->cols,row); x=t->x; }
            else { term_erase(t,x,t->cols,y); for(unsigned row=y+1;row<t->rows;++row) term_erase(t,0,t->cols,row); }
            break;
        case 'S': term_scroll(t,one); return i;
        case 'T': term_scroll(t,-one); return i;
        case 'b': if(t->pending) term_mistake(t,"REP at the edge",p,i); for(int k=0;k<one;++k) term_print(t,t->last); return i;
        case 'n': case 'c': case 't': case 'l': case 'h': return i;
        default: term_mistake(t,"sequence",p,i); return i;
    }
    if(f!='K' && f!='J') t->pending=false;
    t->x=x; t->y=y; return i;
#undef LIMIT
}
/* Images: ESC _ and ESC P. */
static size_t term_picture(Terminal *t, const char *p, size_t n) {
    size_t i=2; while(i<n && !(p[i]=='\033' && i+1<n && p[i+1]=='\\')) ++i;
    if(i>=n) { term_mistake(t,"unfinished image",p,n); return n; }
    const char *wrong=p[1]=='_'?term_graphics(&t->images,t->x,t->y,p+2,i-2):term_sixel(&t->images,t->x,t->y,t->cols,t->rows,p+2,i-2);
    if(wrong) term_mistake(t,wrong,p,i);
    if(p[1]=='P') { t->x=t->y=0; t->pending=false; } /* terminals do not agree where it is now */
    return i+2;
}
static size_t term_osc(Terminal *t, const char *p, size_t n) {
    size_t i=2,end; char text[256];
    for(;i<n && p[i]!='\a' && !(p[i]=='\033' && i+1<n && p[i+1]=='\\');++i) {}
    if(i>=n) { term_mistake(t,"unfinished OSC",p,n); return n; }
    end=p[i]=='\a'?i+1:i+2;
    snprintf(text,sizeof(text),"%.*s",(int)(i-2),p+2);
    if(!strncmp(text,"8;",2)) {
        t->pen.link=0;
        if(strcmp(text,"8;;")) {
            unsigned k=0; while(k<t->links && strcmp(t->seen[k],text)) ++k;
            if(k==t->links && k<64) strcpy(t->seen[t->links++],text);
            t->pen.link=k+1;
        }
    } else if(!strncmp(text,"0;",2)) snprintf(t->title,sizeof(t->title),"%.120s",text+2);
    return end;
}
static void term_write(Terminal *t, const char *p, size_t n) {
    for(size_t i=0;i<n;) {
        char c=p[i];
        if(c=='\033') {
            char next=i+1<n?p[i+1]:0;
            if(next=='[') i+=term_csi(t,p+i,n-i);
            else if(next==']') i+=term_osc(t,p+i,n-i);
            else if(next=='_' || next=='P') i+=term_picture(t,p+i,n-i);
            else if(next=='(' || next==')') { if(next=='(') t->charset=i+2<n && p[i+2]=='0'; i+=3; }
            else if(next=='M') { if(t->y==t->top) term_scroll(t,-1); else if(t->y) --t->y; i+=2; }
            else if(next=='=' || next=='>') i+=2;
            else { term_mistake(t,"escape",p+i,n-i); i+=2; }
        } else if(c=='\r') { t->x=0; t->pending=false; ++i; }
        else if(c=='\n') { term_line_feed(t); t->pending=false; ++i; }
        else if(c=='\b') { if(t->x) --t->x; t->pending=false; ++i; }
        else if(c=='\016' || c=='\017') { t->charset=c=='\016'; ++i; }
        else if((uint8_t)c<' ' || c==0177) { if(c!='\a') term_mistake(t,"control",p+i,1); ++i; }
        else i+=term_text(t,p+i,n-i);
    }
}
#endif
