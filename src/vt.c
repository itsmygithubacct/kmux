/* SPDX-License-Identifier: MIT */
#include "vt_state.h"
#include "screen_draw.h"
#include "image_screen.h"
#include "utf8.h"
#include <limits.h>
#include <string.h>

enum { PENDING_KEEP=4096, STRING_START=32, STRING_LIMIT=1024*1024, STRING_MS=5000,
       SYNC_MS=1000 };
enum { KEYS_EXTENDED=KM_MODE_KEYS_EXTENDED|KM_MODE_KEYS_EXTENDED_2 };

void vt_event(KmVt *vt, KmVtEvent event, int value) { if(vt->host.event) vt->host.event(vt->data,event,value); }

/* ---- modes ---- */

static void sync_end(KmVt *vt) {
    bool on=(vt->screen->mode&KM_MODE_SYNC)!=0;
    km_timer_stop(&vt->sync_timer); vt->screen->mode&=~(uint32_t)KM_MODE_SYNC;
    if(on) vt_event(vt,KM_VT_SYNC_END,0);
}
static void sync_late(void *data) { sync_end(data); }
static void sync_start(KmVt *vt) {
    vt->screen->mode|=KM_MODE_SYNC; km_timer_start(&vt->sync_timer,SYNC_MS,sync_late,vt);
    vt_event(vt,KM_VT_SYNC_START,0);
}
static void set_mode(KmVt *vt, uint32_t mode, bool on) {
    if(on) vt->screen->mode|=mode; else vt->screen->mode&=~mode;
}
static void alternate(KmVt *vt, bool on, bool cursor) {
    if(!vt->options.allow_alternate) return;
    if(on?km_screen_enter_alternate(vt->screen,&vt->style.cell,cursor):
          km_screen_leave_alternate(vt->screen,&vt->style.cell,cursor)) vt_event(vt,KM_VT_ALTERNATE,on);
}
void km_vt_leave_alternate(KmVt *vt) {
    if(km_screen_leave_alternate(vt->screen,&vt->style.cell,true)) vt_event(vt,KM_VT_ALTERNATE,0);
}
static void set_mouse(KmVt *vt, uint32_t mode) { set_mode(vt,KM_MODES_MOUSE,false); set_mode(vt,mode,true); }
static void private_mode(KmVt *vt, int number, bool on) {
    KmScreen *s=vt->screen;
    switch(number) {
    case 1: set_mode(vt,KM_MODE_KCURSOR,on); break;
    case 3: /* no change of width, but it clears the screen */
        km_draw_move(s,0,0,true); km_draw_erase_screen(s,vt->style.cell.bg,vt->options.scroll_on_clear); break;
    case 6: set_mode(vt,KM_MODE_ORIGIN,on); km_draw_move(s,0,0,true); break;
    case 7: set_mode(vt,KM_MODE_WRAP,on); break;
    case 12: set_mode(vt,KM_MODE_CURSOR_BLINKING,on); set_mode(vt,KM_MODE_CURSOR_BLINKING_SET,true); break;
    case 25: set_mode(vt,KM_MODE_CURSOR,on); break;
    case 1000: set_mouse(vt,on?KM_MODE_MOUSE_STANDARD:0); break;
    case 1001: if(!on) set_mouse(vt,0); break;
    case 1002: set_mouse(vt,on?KM_MODE_MOUSE_BUTTON:0); break;
    case 1003: set_mouse(vt,on?KM_MODE_MOUSE_ALL:0); break;
    case 1004: set_mode(vt,KM_MODE_FOCUSON,on); break;
    case 1005: set_mode(vt,KM_MODE_MOUSE_UTF8,on); break;
    case 1006: set_mode(vt,KM_MODE_MOUSE_SGR,on); break;
    case 47: case 1047: alternate(vt,on,false); break;
    case 1049: alternate(vt,on,true); break;
    case 2004: set_mode(vt,KM_MODE_BRACKETPASTE,on); break;
    case 2026: if(on) sync_start(vt); else sync_end(vt); break;
    case 2031: set_mode(vt,KM_MODE_THEME_UPDATES,on); break;
    }
}
static int private_mode_state(const KmVt *vt, int number) {
    const KmScreen *s=vt->screen; uint32_t mode=0;
    switch(number) {
    case 1: mode=KM_MODE_KCURSOR; break;
    case 3: return 4; /* always off */
    case 6: mode=KM_MODE_ORIGIN; break;
    case 7: mode=KM_MODE_WRAP; break;
    case 12:
        if(s->cursor_style==KM_CURSOR_DEFAULT && !(s->mode&KM_MODE_CURSOR_BLINKING_SET)) return vt->options.cursor_style&1?1:2;
        mode=KM_MODE_CURSOR_BLINKING; break;
    case 25: mode=KM_MODE_CURSOR; break;
    case 47: case 1047: case 1049: return s->saved_grid?1:2;
    case 1000: mode=KM_MODE_MOUSE_STANDARD; break;
    case 1002: mode=KM_MODE_MOUSE_BUTTON; break;
    case 1003: mode=KM_MODE_MOUSE_ALL; break;
    case 1004: mode=KM_MODE_FOCUSON; break;
    case 1005: mode=KM_MODE_MOUSE_UTF8; break;
    case 1006: mode=KM_MODE_MOUSE_SGR; break;
    case 2004: mode=KM_MODE_BRACKETPASTE; break;
    case 2026: mode=KM_MODE_SYNC; break;
    case 2031: mode=KM_MODE_THEME_UPDATES; break;
    default: return 0;
    }
    return s->mode&mode?1:2;
}
static void key_mode(KmVt *vt, int value) {
    set_mode(vt,KEYS_EXTENDED,false);
    if(value==2) set_mode(vt,KM_MODE_KEYS_EXTENDED_2,true);
    else if(value==1 || vt->options.extended_keys==2) set_mode(vt,KM_MODE_KEYS_EXTENDED,true);
}

/* ---- text ---- */

static void put(KmVt *vt) {
    const KmCell *c=&vt->style.cell;
    if(c->size==1 && c->width==1 && (uint8_t)c->text[0]<0x7F) km_draw_text(vt->screen,c,c->text,1,0);
    else km_draw_cell(vt->screen,c);
}
static void set_text(KmCell *to, const char *text, uint8_t size, uint8_t width) {
    memcpy(to->text,text,size); to->size=size; to->width=width;
}
static void put_replacement(KmVt *vt) { set_text(&vt->style.cell,"\xEF\xBF\xBD",3,1); put(vt); vt->partial_size=0; }
/* A character that was begun cannot go on after this. */
static void end_partial(KmVt *vt) { if(vt->partial_size) put_replacement(vt); }
static bool lines_active(const KmVt *vt) { return vt->style.shifted?vt->style.g1_lines:vt->style.g0_lines; }
static void print(KmVt *vt, const char *text, size_t n) {
    end_partial(vt);
    KmCell *c=&vt->style.cell; set_text(c,&text[n-1],1,1);
    c->attr&=(uint16_t)~KM_ATTR_CHARSET; if(lines_active(vt)) c->attr|=KM_ATTR_CHARSET;
    km_draw_text(vt->screen,c,text,n,0);
    c->attr&=(uint16_t)~KM_ATTR_CHARSET; vt->last=*c; vt->has_last=true;
}
/* The length comes from the first byte, and that many bytes with the top bit set belong
 * to the character, right or wrong. */
static void utf8_byte(KmVt *vt, uint8_t ch) {
    vt->has_last=false;
    if(!vt->partial_size) {
        vt->partial_size=km_utf8_length(ch); vt->partial_bytes=0;
        if(!vt->partial_size) { put_replacement(vt); return; }
    }
    vt->partial[vt->partial_bytes++]=(char)ch;
    if(vt->partial_bytes<vt->partial_size) return;
    KmCell c; uint32_t code;
    if(km_utf8_decode(vt->partial,vt->partial_size,&code)!=(int)vt->partial_size) { put_replacement(vt); return; }
    km_utf8_next_codepoint(vt->partial,vt->partial_size,&c); vt->partial_size=0;
    set_text(&vt->style.cell,c.text,c.size,c.width); put(vt); vt->last=vt->style.cell; vt->has_last=true;
}
static bool look_alike(const KmCell *a, const KmCell *b) {
    return a->fg==b->fg && a->bg==b->bg && a->attr==b->attr && a->link==b->link &&
           (a->flags|KM_CELL_CLEARED)==(b->flags|KM_CELL_CLEARED);
}
/* A tab over blank cells is stored as one, so that copying the text gives it back. */
static void tab(KmVt *vt) {
    KmScreen *s=vt->screen; unsigned x=s->cx,y=km_grid_history(s->grid)+s->cy; KmCell first,c; bool blank=true;
    if(x>=s->cols-1) return;
    km_grid_get(s->grid,x,y,&first);
    do {
        if(blank) {
            km_grid_get(s->grid,x,y,&c);
            blank=c.size==1 && c.text[0]==' ' && look_alike(&c,&first);
        }
    } while(!km_screen_has_tab(s,++x) && x<s->cols-1);
    unsigned width=x-s->cx;
    if(!blank || width>KM_CELL_BYTES) { s->cx=x; ++s->revision; return; }
    c=first; memset(c.text,' ',width); c.size=c.width=(uint8_t)width;
    c.flags=(uint8_t)((c.flags|KM_CELL_TAB)&~KM_CELL_PADDING); km_draw_cell(s,&c);
}
static void control(KmVt *vt, uint8_t ch) {
    KmScreen *s=vt->screen;
    end_partial(vt);
    switch(ch) {
    case 7: vt_event(vt,KM_VT_BELL,0); break;
    case 8: km_draw_backspace(s); break;
    case 9: tab(vt); break;
    case 10: case 11: case 12:
        km_draw_line_feed(s,false,vt->style.cell.bg);
        if(s->mode&KM_MODE_CRLF) km_draw_set_cursor(s,0,-1);
        break;
    case 13: km_draw_set_cursor(s,0,-1); break;
    case 14: vt->style.shifted=true; break;
    case 15: vt->style.shifted=false; break;
    }
    vt->has_last=false;
}

/* ---- escape sequences ---- */

static void reset_style(KmVt *vt) {
    vt->style=(VtStyle){.cell=KM_CELL_DEFAULT}; vt->saved=vt->style; vt->saved_cx=vt->saved_cy=0;
}
static void save_cursor(KmVt *vt) {
    vt->saved=vt->style; vt->saved_cx=vt->screen->cx; vt->saved_cy=vt->screen->cy; vt->saved_mode=vt->screen->mode;
}
static void restore_cursor(KmVt *vt) {
    vt->style=vt->saved; set_mode(vt,KM_MODE_ORIGIN,(vt->saved_mode&KM_MODE_ORIGIN)!=0);
    km_draw_move(vt->screen,vt->saved_cx,vt->saved_cy,false);
}
static void reset_screen(KmVt *vt) {
    sync_end(vt); km_draw_reset(vt->screen,vt->options.scroll_on_clear);
    if(vt->options.extended_keys==2) set_mode(vt,KM_MODE_KEYS_EXTENDED,true);
}
static void escape(KmVt *vt, uint8_t ch) {
    KmScreen *s=vt->screen; char kind=vt->intermediate[0]; int32_t bg=vt->style.cell.bg;
    if(vt->discard || vt->intermediates>1) return;
    if(kind=='(' || kind==')') {
        if(ch!='0' && ch!='B') return;
        *(kind=='('?&vt->style.g0_lines:&vt->style.g1_lines)=ch=='0';
    } else if(kind=='#') { if(ch!='8') return; km_draw_alignment_test(s); }
    else if(kind) return;
    else switch(ch) {
    case '7': save_cursor(vt); break;
    case '8': restore_cursor(vt); break;
    case '=': set_mode(vt,KM_MODE_KKEYPAD,true); break;
    case '>': set_mode(vt,KM_MODE_KKEYPAD,false); break;
    case 'D': km_draw_line_feed(s,false,bg); break;
    case 'E': km_draw_set_cursor(s,0,-1); km_draw_line_feed(s,false,bg); break;
    case 'H': km_screen_set_tab(s,s->cx,true); break;
    case 'M': km_draw_reverse_index(s,bg); break;
    case 'c':
        if(vt->palette) km_palette_clear(vt->palette);
        reset_style(vt); reset_screen(vt); vt_event(vt,KM_VT_COLOURS,0); break;
    case '\\': break; /* the end of a string that has been handled */
    default: return;
    }
    vt->has_last=false;
}

bool vt_split(KmVt *vt) {
    vt->count=0; memcpy(vt->split,vt->parameter,vt->parameter_bytes+1);
    if(!vt->parameter_bytes) return true;
    for(char *p=vt->split;p;) {
        char *end=strchr(p,';'); if(end) *end++=0;
        VtParameter *to=&vt->parameters[vt->count]; *to=(VtParameter){.type=VT_MISSING,.text=p};
        if(strchr(p,':')) to->type=VT_TEXT;
        else if(*p) {
            int64_t n; if(!km_number(p,0,INT_MAX,&n,NULL)) return false;
            to->type=VT_NUMBER; to->number=(int)n;
        }
        if(++vt->count==VT_PARAMETERS) return false;
        p=end;
    }
    return true;
}
int vt_get(const KmVt *vt, unsigned i, int least, int missing) {
    if(i>=vt->count || vt->parameters[i].type==VT_MISSING) return missing;
    if(vt->parameters[i].type==VT_TEXT) return -1;
    return vt->parameters[i].number<least?least:vt->parameters[i].number;
}

static void sgr_colour(KmVt *vt, int which, int32_t colour) {
    KmCell *c=&vt->style.cell; *(which==38?&c->fg:which==48?&c->bg:&c->us)=colour;
}
static void sgr_256(KmVt *vt, int which, int n) {
    if(n>=0 && n<=255) sgr_colour(vt,which,n|KM_COLOUR_256); else if(which!=58) sgr_colour(vt,which,KM_COLOUR_DEFAULT);
}
static bool sgr_rgb(KmVt *vt, int which, int r, int g, int b) {
    if(r<0 || r>255 || g<0 || g>255 || b<0 || b>255) return false;
    sgr_colour(vt,which,KM_RGB(r,g,b)); return true;
}
static void sgr_underline(KmVt *vt, uint16_t attr) {
    vt->style.cell.attr=(uint16_t)((vt->style.cell.attr&~KM_ATTR_ALL_UNDERSCORE)|attr);
}
static void sgr_text(KmVt *vt, const char *text) {
    static const uint16_t underlines[]={0,KM_ATTR_UNDERSCORE,KM_ATTR_UNDERSCORE_2,KM_ATTR_UNDERSCORE_3,
                                        KM_ATTR_UNDERSCORE_4,KM_ATTR_UNDERSCORE_5};
    int p[8]; unsigned n=0;
    for(const char *end;text;text=end) {
        char part[VT_PARAMETER_BYTES+1]; int64_t value=-1; size_t size=strcspn(text,":");
        end=text[size]?text+size+1:NULL;
        memcpy(part,text,size); part[size]=0;
        if(size && !km_number(part,0,INT_MAX,&value,NULL)) return;
        p[n++]=(int)value; if(n==KM_COUNT(p)) return;
    }
    if(p[0]==4) { if(n==2 && p[1]>=0 && p[1]<=5) sgr_underline(vt,underlines[p[1]]); return; }
    if(n<3 || (p[0]!=38 && p[0]!=48 && p[0]!=58)) return;
    if(p[1]==5) sgr_256(vt,p[0],p[2]);
    /* There may be a colour space before the three colours. */
    if(p[1]==2) { unsigned i=n==5?2:3; if(n>=i+3) sgr_rgb(vt,p[0],p[i],p[i+1],p[i+2]); }
}
static void sgr(KmVt *vt) {
    static const uint16_t on[]={0,KM_ATTR_BRIGHT,KM_ATTR_DIM,KM_ATTR_ITALICS,0,KM_ATTR_BLINK,KM_ATTR_BLINK,
                                KM_ATTR_REVERSE,KM_ATTR_HIDDEN,KM_ATTR_STRIKETHROUGH};
    KmCell *c=&vt->style.cell;
    if(!vt->count) { *c=KM_CELL_DEFAULT; return; }
    for(unsigned i=0;i<vt->count;++i) {
        if(vt->parameters[i].type==VT_TEXT) { sgr_text(vt,vt->parameters[i].text); continue; }
        int n=vt_get(vt,i,0,0); unsigned off=0;
        switch(n) {
        case 0: { uint32_t link=c->link; *c=KM_CELL_DEFAULT; c->link=link; break; }
        case 1: case 2: case 3: case 5: case 6: case 7: case 8: case 9: c->attr|=on[n]; break;
        case 4: sgr_underline(vt,KM_ATTR_UNDERSCORE); break;
        case 21: sgr_underline(vt,KM_ATTR_UNDERSCORE_2); break;
        case 22: off=KM_ATTR_BRIGHT|KM_ATTR_DIM; break;
        case 23: off=KM_ATTR_ITALICS; break;
        case 24: sgr_underline(vt,0); break;
        case 25: off=KM_ATTR_BLINK; break;
        case 27: off=KM_ATTR_REVERSE; break;
        case 28: off=KM_ATTR_HIDDEN; break;
        case 29: off=KM_ATTR_STRIKETHROUGH; break;
        case 38: case 48: case 58:
            ++i;
            switch(vt_get(vt,i,0,-1)) {
            case 2: if(sgr_rgb(vt,n,vt_get(vt,i+1,0,-1),vt_get(vt,i+2,0,-1),vt_get(vt,i+3,0,-1))) i+=3; break;
            case 5: sgr_256(vt,n,vt_get(vt,i+1,0,-1)); ++i; break;
            }
            break;
        case 39: c->fg=KM_COLOUR_DEFAULT; break;
        case 49: c->bg=KM_COLOUR_DEFAULT; break;
        case 53: c->attr|=KM_ATTR_OVERLINE; break;
        case 55: off=KM_ATTR_OVERLINE; break;
        case 59: c->us=KM_COLOUR_DEFAULT; break;
        default:
            if(n>=30 && n<=37) c->fg=n-30; else if(n>=40 && n<=47) c->bg=n-40;
            else if(n>=90 && n<=97) c->fg=n; else if(n>=100 && n<=107) c->bg=n-10;
        }
        c->attr&=(uint16_t)~off;
    }
}
static void window_reports(KmVt *vt) {
    const KmScreen *s=vt->screen; unsigned w=vt->options.cell_width,h=vt->options.cell_height; int n;
    for(unsigned i=0;(n=vt_get(vt,i,0,-1))!=-1;++i) switch(n) {
    case 3: case 4: case 8: if(vt_get(vt,++i,0,-1)==-1) return; /* fall through */
    case 9: case 10: if(vt_get(vt,++i,0,-1)==-1) return; break;
    case 14: vt_reply(vt,"\033[4;%u;%ut",s->rows*h,s->cols*w); break;
    case 15: vt_reply(vt,"\033[5;%u;%ut",s->rows*h,s->cols*w); break;
    case 16: vt_reply(vt,"\033[6;%u;%ut",h,w); break;
    case 18: vt_reply(vt,"\033[8;%u;%ut",s->rows,s->cols); break;
    case 19: vt_reply(vt,"\033[9;%u;%ut",s->rows,s->cols); break;
    case 22: case 23: {
        int what=vt_get(vt,++i,0,-1);
        if(what==-1) return;
        if(what!=0 && what!=2) break;
        if(n==22) km_screen_push_title(vt->screen); else { km_screen_pop_title(vt->screen); vt_event(vt,KM_VT_TITLE,0); }
    }
    }
}
static void repeat(KmVt *vt, int n) {
    KmScreen *s=vt->screen; int room=(int)s->cols-(int)s->cx;
    if(n>room) n=room;
    if(!vt->has_last) return;
    KmCell *c=&vt->style.cell; set_text(c,vt->last.text,vt->last.size,vt->last.width);
    c->attr&=(uint16_t)~KM_ATTR_CHARSET; if(lines_active(vt)) c->attr|=KM_ATTR_CHARSET;
    if(n>0 && c->size==1 && c->width==1) {
        char *text=km_alloc((size_t)n); memset(text,c->text[0],(size_t)n);
        km_draw_text(s,c,text,(size_t)n,vt->more); km_free(text);
    } else while(n-->0) put(vt);
}
#define CODE(kind,final) ((unsigned)(kind)<<8|(uint8_t)(final))
static void csi(KmVt *vt, uint8_t ch) {
    KmScreen *s=vt->screen; int32_t bg=vt->style.cell.bg; unsigned kind=(uint8_t)vt->intermediate[0];
    if(vt->intermediates==2 && !strcmp(vt->intermediate,"?$") && ch=='p') kind='$'+1;
    else if(vt->intermediates>1) return;
    if(vt->discard || !vt_split(vt)) return;
    /* Most sequences take a count that is at least 1. -1 is one that has colons. */
    int one=vt_get(vt,0,1,1),n=vt_get(vt,0,0,0),m; unsigned count=one<0?0:(unsigned)one; bool bad=one<0;
    switch(CODE(kind,ch)) {
    case '@': if(!bad) km_draw_insert_cells(s,count,bg); break;
    case 'A': if(!bad) km_draw_up(s,count); break;
    case 'B': if(!bad) km_draw_down(s,count); break;
    case 'C': if(!bad) km_draw_right(s,count); break;
    case 'D': if(!bad) km_draw_left(s,count); break;
    case 'E': if(!bad) { km_draw_set_cursor(s,0,-1); km_draw_down(s,count); } break;
    case 'F': if(!bad) { km_draw_set_cursor(s,0,-1); km_draw_up(s,count); } break;
    case 'G': case '`': if(!bad) km_draw_move(s,one-1,-1,true); break;
    case 'H': case 'f': m=vt_get(vt,1,1,1); if(!bad && m>=0) km_draw_move(s,m-1,one-1,true); break;
    case 'J':
        if(n==0) km_draw_erase_screen_after(s,bg,vt->options.scroll_on_clear);
        else if(n==1) km_draw_erase_screen_before(s,bg);
        else if(n==2) km_draw_erase_screen(s,bg,vt->options.scroll_on_clear);
        else if(n==3 && !vt_get(vt,1,0,0)) { km_images_clear(s,true); km_grid_clear_history(s->grid); }
        break;
    case 'K':
        if(n==0) km_draw_erase_line_after(s,bg); else if(n==1) km_draw_erase_line_before(s,bg); else if(n==2) km_draw_erase_line(s,bg);
        break;
    case 'L': if(!bad) km_draw_insert_lines(s,count,bg); break;
    case 'M': if(!bad) km_draw_delete_lines(s,count,bg); break;
    case 'P': if(!bad) km_draw_delete_cells(s,count,bg); break;
    case 'S': if(!bad) km_draw_scroll_up(s,count,bg); break;
    case 'T': if(!bad) km_draw_scroll_down(s,count,bg); break;
    case 'X': if(!bad) km_draw_erase_cells(s,count,bg); break;
    case 'Z': {
        unsigned x=s->cx>s->cols-1?s->cols-1:s->cx;
        if(bad) break;
        for(;x && count;--count) do --x; while(x && !km_screen_has_tab(s,x));
        km_draw_set_cursor(s,x,-1); break;
    }
    case 'b': if(!bad) repeat(vt,one); break;
    case 'c': if(n==0) vt_reply(vt,"\033[?1;2;4c"); break;
    case 'd': if(!bad) km_draw_move(s,-1,one-1,true); break;
    case 'g':
        if(n==0) km_screen_set_tab(s,s->cx,false);
        else if(n==3) for(unsigned x=0;x<s->cols;++x) km_screen_set_tab(s,x,false);
        break;
    case 'h': case 'l':
        for(unsigned i=0;i<vt->count;++i) {
            int mode=vt_get(vt,i,0,-1);
            if(mode==4) set_mode(vt,KM_MODE_INSERT,ch=='h');
            if(mode==34) set_mode(vt,KM_MODE_CURSOR_VERY_VISIBLE,ch=='l');
        }
        break;
    case 'm': sgr(vt); break;
    case 'n':
        if(n==5) vt_reply(vt,"\033[0n"); else if(n==6) vt_reply(vt,"\033[%u;%uR",s->cy+1,s->cx+1);
        break;
    case 'r': m=vt_get(vt,1,1,(int)s->rows); if(!bad && m>=0) km_draw_region(s,count-1,(unsigned)m-1); break;
    case 's': save_cursor(vt); break;
    case 't': window_reports(vt); break;
    case 'u': restore_cursor(vt); break;
    case CODE('?','S'): { /* what Sixel images can be: only the number of colours is known */
        int o=vt_get(vt,2,0,0); m=vt_get(vt,1,0,0); if(vt->count>3) break;
        if(n==1 && (m==1 || m==2 || m==4)) vt_reply(vt,"\033[?1;0;1024S"); else vt_reply(vt,"\033[?%d;3;%dS",n,o);
        break; }
    case CODE('?','h'): case CODE('?','l'):
        for(unsigned i=0;i<vt->count;++i) private_mode(vt,vt_get(vt,i,0,-1),ch=='h');
        break;
    case CODE('?','n'): if(n==996 && vt->host.query) vt->host.query(vt->data,"theme",0,false); break;
    case CODE('>','c'): if(n==0) vt_reply(vt,"\033[>84;0;0c"); break;
    case CODE('>','m'): if(n==4 && vt->options.extended_keys) key_mode(vt,vt_get(vt,1,0,0)); break;
    case CODE('>','n'): if(n==4) key_mode(vt,0); break;
    case CODE('>','q'): if(n==0) vt_reply(vt,"\033P>|tmux 3.8a\033\\"); break;
    case CODE('$','p'): if(n>0) vt_reply(vt,"\033[%d;%d$y",n,n!=4?0:s->mode&KM_MODE_INSERT?1:2); break;
    case CODE('$'+1,'p'): if(n>0) vt_reply(vt,"\033[?%d;%d$y",n,private_mode_state(vt,n)); break;
    case CODE(' ','q'):
        km_screen_set_cursor_style(s,n); if(n==0) set_mode(vt,KM_MODE_CURSOR_BLINKING_SET,false);
        break;
    default: return; /* unknown ones do not even stop REP */
    }
    vt->has_last=false;
}

/* ---- states ---- */

static void clear_sequence(KmVt *vt) {
    km_timer_stop(&vt->string_timer);
    vt->intermediate[0]=vt->parameter[0]=vt->string[0]=0;
    vt->intermediates=vt->parameter_bytes=0; vt->length=0; vt->bel=vt->discard=false;
}
static void string_late(void *data) { km_vt_reset(data,false); }
static void go(KmVt *vt, VtState state) {
    /* Whatever ends a string, even CAN, it counts. */
    if(vt->state==VT_OSC) vt_osc(vt); else if(vt->state==VT_APC) vt_apc(vt); else if(vt->state==VT_RENAME) vt_rename(vt);
    vt->state=state;
    switch(state) {
    case VT_GROUND:
        km_timer_stop(&vt->string_timer);
        if(vt->pending.capacity>PENDING_KEEP) km_buf_free(&vt->pending); else km_buf_clear(&vt->pending);
        if(vt->space>STRING_START) { vt->space=STRING_START; vt->string=km_realloc(vt->string,vt->space,1); vt->string[vt->length=0]=0; }
        break;
    case VT_ESC: case VT_CSI: clear_sequence(vt); break;
    case VT_DCS: case VT_OSC: case VT_APC: case VT_RENAME: case VT_IGNORE_STRING:
        clear_sequence(vt); vt->has_last=false; km_timer_start(&vt->string_timer,STRING_MS,string_late,vt); break;
    default: break;
    }
}
static void add_intermediate(KmVt *vt, uint8_t ch, VtState next) {
    if(vt->intermediates==VT_INTERMEDIATES) vt->discard=true;
    else { vt->intermediate[vt->intermediates++]=(char)ch; vt->intermediate[vt->intermediates]=0; }
    vt->state=next;
}
static void add_parameter(KmVt *vt, uint8_t ch, VtState next) {
    if(vt->parameter_bytes==VT_PARAMETER_BYTES) vt->discard=true;
    else { vt->parameter[vt->parameter_bytes++]=(char)ch; vt->parameter[vt->parameter_bytes]=0; }
    vt->state=next;
}
static size_t string_limit(const KmVt *vt) { return vt->options.buffer_limit?vt->options.buffer_limit:STRING_LIMIT; }
static void add_string(KmVt *vt, const uint8_t *bytes, size_t n) {
    while(n) {
        if(vt->length+1>=vt->space) {
            if(vt->space*2>string_limit(vt)) { vt->discard=true; return; }
            vt->space*=2; vt->string=km_realloc(vt->string,vt->space,1);
        }
        size_t part=vt->space-vt->length-1; if(part>n) part=n;
        memcpy(vt->string+vt->length,bytes,part); vt->length+=part; vt->string[vt->length]=0; bytes+=part; n-=part;
    }
}
/* One byte outside the ground state. */
static void sequence_byte(KmVt *vt, uint8_t ch) {
    bool intermediate=ch>=0x20 && ch<=0x2F,final=ch>=0x40 && ch<=0x7E,mark=ch>=0x3C && ch<=0x3F;
    if(vt->state==VT_DCS_STRING) { if(ch==0x1B) vt->state=VT_DCS_ESCAPE; else add_string(vt,&ch,1); return; }
    if(vt->state==VT_DCS_ESCAPE) {
        /* tmux forgets the ESC, so programs double it inside. */
        if(ch=='\\') { vt_dcs(vt); go(vt,VT_GROUND); } else { add_string(vt,&ch,1); vt->state=VT_DCS_STRING; }
        return;
    }
    if(ch==0x18 || ch==0x1A) { control(vt,ch); go(vt,VT_GROUND); return; }
    if(ch==0x1B) { go(vt,VT_ESC); return; }
    if(ch<0x20) {
        if(vt->state<VT_DCS) control(vt,ch);
        else if(vt->state==VT_OSC && ch==7) { vt->bel=true; go(vt,VT_GROUND); }
        return;
    }
    if(vt->state>=VT_OSC) { if(vt->state!=VT_IGNORE_STRING) add_string(vt,&ch,1); return; }
    if(ch>=0x7F) return;
    switch(vt->state) {
    case VT_ESC:
        if(intermediate) { add_intermediate(vt,ch,VT_ESC_INTERMEDIATE); break; }
        switch(ch) {
        case 'P': go(vt,VT_DCS); break;
        case '[': go(vt,VT_CSI); break;
        case ']': go(vt,VT_OSC); break;
        case '_': go(vt,VT_APC); break;
        case 'k': go(vt,VT_RENAME); break;
        case 'X': case '^': go(vt,VT_IGNORE_STRING); break;
        default: escape(vt,ch); go(vt,VT_GROUND);
        }
        break;
    case VT_ESC_INTERMEDIATE:
        if(intermediate) add_intermediate(vt,ch,vt->state); else { escape(vt,ch); go(vt,VT_GROUND); }
        break;
    case VT_CSI: case VT_CSI_PARAMETER: case VT_CSI_INTERMEDIATE:
        if(intermediate) add_intermediate(vt,ch,VT_CSI_INTERMEDIATE);
        else if(final) { csi(vt,ch); go(vt,VT_GROUND); }
        else if(vt->state==VT_CSI_INTERMEDIATE || (mark && vt->state!=VT_CSI)) vt->state=VT_CSI_IGNORE;
        else if(mark) add_intermediate(vt,ch,VT_CSI_PARAMETER);
        else add_parameter(vt,ch,VT_CSI_PARAMETER);
        break;
    case VT_CSI_IGNORE: if(final) go(vt,VT_GROUND); break;
    case VT_DCS: case VT_DCS_PARAMETER: case VT_DCS_INTERMEDIATE:
        if(intermediate) add_intermediate(vt,ch,VT_DCS_INTERMEDIATE);
        else if(final) { add_string(vt,&ch,1); vt->state=VT_DCS_STRING; }
        else if(vt->state==VT_DCS_INTERMEDIATE || ch==':' || (mark && vt->state!=VT_DCS)) vt->state=VT_DCS_IGNORE;
        else if(mark) add_intermediate(vt,ch,VT_DCS_PARAMETER);
        else add_parameter(vt,ch,VT_DCS_PARAMETER);
        break;
    default: break;
    }
}

void km_vt_feed(KmVt *vt, const void *data, size_t n) {
    const uint8_t *p=data,*end=p+n; uint32_t mode=vt->screen->mode;
    while(p<end) {
        const uint8_t *from=p;
        if(vt->state==VT_GROUND) {
            while(p<end && *p>=0x20 && *p<0x7F) ++p;
            if(p>from) { print(vt,(const char *)from,(size_t)(p-from)); continue; }
            uint8_t ch=*p++;
            if(ch>=0x80) utf8_byte(vt,ch); else if(ch==0x1B) go(vt,VT_ESC); else if(ch<0x20) control(vt,ch);
            if(ch==0x18 || ch==0x1A) go(vt,VT_GROUND);
        } else {
            /* Long strings go in one piece. */
            if(vt->state==VT_DCS_STRING) while(p<end && *p!=0x1B) ++p;
            else if(vt->state>=VT_OSC) while(p<end && *p>=0x20) ++p;
            if(p-from<2) {
                p=from; vt->more=0;
                if(*p=='b') while(p+1+vt->more<end && p[1+vt->more]>=0x20 && p[1+vt->more]<0x7F) ++vt->more;
                sequence_byte(vt,*p);
            }
            else if(vt->state!=VT_IGNORE_STRING) add_string(vt,from,(size_t)(p-from));
            if(p==from) ++p;
        }
        /* A program can keep a string open for five seconds, so this has a limit, too. */
        if(vt->state!=VT_GROUND && km_buf_length(&vt->pending)<string_limit(vt)*2) km_buf_add(&vt->pending,from,(size_t)(p-from));
    }
    if((mode^vt->screen->mode)&~(uint32_t)KM_MODE_SYNC) vt_event(vt,KM_VT_MODES,0);
}

/* ---- a parser ---- */

KmVt *km_vt_new(KmScreen *screen, KmPalette *palette, const KmVtHost *host, void *data) {
    KmVt *vt=km_alloc(sizeof(*vt));
    vt->screen=screen; vt->palette=palette; vt->data=data; if(host) vt->host=*host;
    vt->options=(KmVtOptions){.allow_title=true,.allow_alternate=true,.scroll_on_clear=true,.cell_width=16,.cell_height=32};
    vt->space=STRING_START; vt->string=km_alloc(vt->space); vt->requests_end=&vt->requests;
    km_vt_reset(vt,false); return vt;
}
void km_vt_free(KmVt *vt) {
    if(!vt) return;
    vt_drop_requests(vt); km_timer_stop(&vt->string_timer); km_timer_stop(&vt->sync_timer);
    km_buf_free(&vt->pending); km_free(vt->string); km_free(vt);
}
KmVtOptions *km_vt_options(KmVt *vt) { return &vt->options; }
void km_vt_reset(KmVt *vt, bool clear_screen) {
    reset_style(vt); if(clear_screen) reset_screen(vt);
    clear_sequence(vt); vt->state=VT_GROUND; vt->has_last=false;
}
const KmBuf *km_vt_pending(const KmVt *vt) { return &vt->pending; }
