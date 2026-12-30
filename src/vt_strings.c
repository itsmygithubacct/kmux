/* SPDX-License-Identifier: MIT */
/* The long sequences: OSC, DCS, APC and ESC k. Their text is in string. */
#include "utf8.h"
#include "vt_state.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

static void set_title(KmVt *vt) {
    const char *text=vt->string; if(vt->state==VT_OSC) text=strchr(text,';')?strchr(text,';')+1:"";
    if(vt->options.allow_title && km_screen_set_title(vt->screen,text)) vt_event(vt,KM_VT_TITLE,0);
}
static bool ask(KmVt *vt, const char *what, unsigned index) {
    return vt->host.query && vt->host.query(vt->data,what,index,vt->bel);
}

/* ---- colours ---- */

static void osc_palette(KmVt *vt, const char *text) {
    char *copy=km_strdup(text),*p=copy,*end; bool changed=false;
    while(p && *p) {
        long index=strtol(p,&end,10);
        if(*end!=';' || index<0 || index>255) break;
        p=end+1; end=strchr(p,';'); if(end) *end++=0;
        if(!strcmp(p,"?")) {
            int32_t c=km_palette_get(vt->palette,(int32_t)index|KM_COLOUR_256);
            if(c!=KM_COLOUR_NONE) km_vt_send_colour(vt,"palette",(unsigned)index,c,vt->bel);
            else ask(vt,"palette",(unsigned)index);
        } else {
            int32_t c=km_colour_parse_x11(p);
            if(c!=KM_COLOUR_NONE && vt->palette && km_palette_set(vt->palette,(unsigned)index,c)) changed=true;
        }
        p=end;
    }
    km_free(copy); if(changed) vt_event(vt,KM_VT_COLOURS,0);
}
static void osc_palette_reset(KmVt *vt, const char *p) {
    bool changed=!*p;
    if(!vt->palette) return;
    if(!*p) km_palette_clear(vt->palette);
    while(*p) {
        char *end; long index=strtol(p,&end,10);
        if((*end && *end!=';') || index<0 || index>255) break;
        if(km_palette_set(vt->palette,(unsigned)index,KM_COLOUR_NONE)) changed=true;
        p=*end?end+1:end;
    }
    if(changed) vt_event(vt,KM_VT_COLOURS,0);
}
static void osc_colour(KmVt *vt, const char *what, int32_t *colour, const char *text) {
    if(!strcmp(text,"?")) { ask(vt,what,0); return; }
    int32_t c=km_colour_parse_x11(text);
    if(c!=KM_COLOUR_NONE && colour) { *colour=c; vt_event(vt,KM_VT_COLOURS,0); }
}
static void osc_colour_reset(KmVt *vt, int32_t *colour, const char *text) {
    if(!*text && colour) { *colour=KM_COLOUR_DEFAULT; vt_event(vt,KM_VT_COLOURS,0); }
}
static void osc_cursor(KmVt *vt, const char *text) {
    int32_t now=vt->screen->cursor_colour;
    if(!strcmp(text,"?")) {
        if(now!=KM_COLOUR_NONE) km_vt_send_colour(vt,"cursor",0,now,vt->bel); else ask(vt,"cursor",0);
        return;
    }
    int32_t c=km_colour_parse_x11(text); if(c!=KM_COLOUR_NONE) vt->screen->cursor_colour=c;
}

/* ---- the others ---- */

static void osc_link(KmVt *vt, const char *text) {
    char *id=NULL; const char *p=text,*end;
    while((end=strpbrk(p,":;"))) {
        if(end-p>=4 && !strncmp(p,"id=",3)) {
            if(id) { km_free(id); return; }
            id=km_strndup(p+3,(size_t)(end-p-3));
        }
        if(*end==';') break;
        p=end+1;
    }
    if(end) vt->style.cell.link=end[1]?km_links_put(vt->screen->links,end+1,id):0;
    km_free(id);
}
static void osc_progress(KmVt *vt, const char *p) {
    int value=-1;
    if(p[0]!='4' || p[1]!=';' || p[2]<'0' || p[2]>'4') return;
    KmProgress state=(KmProgress)(p[2]-'0'); p+=3;
    if(*p && *p!=';') return;
    if(*p && p[1]) {
        for(value=0,++p;isdigit((uint8_t)*p);++p) { if(value>100) return; value=value*10+*p-'0'; }
        if(*p || value>100) return;
    }
    km_screen_set_progress(vt->screen,state,value); vt_event(vt,KM_VT_PROGRESS,0);
}
static int exit_status(const char *p) {
    if(p[1]!=';') return 0;
    size_t n=strcspn(p+2,";"); char text[32]; int64_t status;
    if(!n || memchr(p+2,'=',n)) return 0;
    if(n>=sizeof(text)) return 255;
    memcpy(text,p+2,n); text[n]=0;
    return km_number(text,0,255,&status,NULL)?(int)status:255;
}
/* Marks that shells put around prompts, commands and their output. */
static void osc_shell(KmVt *vt, const char *p) {
    KmScreen *s=vt->screen; unsigned y=km_grid_history(s->grid)+s->cy,flag=0; const char *kind;
    KmLineMarks m=km_grid_line_marks(s->grid,y); uint16_t x=(uint16_t)s->cx; int status=0;
    switch(*p) {
    case 'A': case 'N': m=(KmLineMarks){.prompt=x}; flag=KM_LINE_PROMPT; break;
    case 'P':
        kind=strstr(p,";k=s"); m.prompt=x;
        flag=kind && (kind[4]==';' || !kind[4])?KM_LINE_SECOND_PROMPT:KM_LINE_PROMPT; break;
    case 'B': case 'I': m.command=x; flag=KM_LINE_COMMAND; break;
    case 'C': m.output=x; flag=KM_LINE_OUTPUT; break;
    case 'D': status=exit_status(p); m.output_end=x; m.status=(uint8_t)status; flag=KM_LINE_OUTPUT_END; break;
    default: return;
    }
    km_grid_set_line_flags(s->grid,y,km_grid_line_flags(s->grid,y)|flag); km_grid_set_line_marks(s->grid,y,m);
    if(*p=='A' || *p=='N') vt_event(vt,KM_VT_PROMPT,0);
    if(*p=='C') vt_event(vt,KM_VT_COMMAND_START,0);
    if(*p=='D') vt_event(vt,KM_VT_COMMAND_END,status);
}

/* Decodes in place, as strictly as the C library's b64_pton(). -1 if it is not base64. */
static ssize_t decode_base64(char *text) {
    uint8_t *out=(uint8_t *)text; size_t n=0; unsigned bits=0,have=0; char *p=text;
    for(;*p && *p!='=';++p) {
        unsigned v; char c=*p;
        if(isspace((uint8_t)c)) continue;
        if(c>='A' && c<='Z') v=(unsigned)(c-'A'); else if(c>='a' && c<='z') v=(unsigned)(c-'a')+26;
        else if(c>='0' && c<='9') v=(unsigned)(c-'0')+52; else if(c=='+') v=62; else if(c=='/') v=63; else return -1;
        bits=bits<<6|v; have+=6;
        if(have>=8) { have-=8; out[n++]=(uint8_t)(bits>>have); bits&=(1u<<have)-1; }
    }
    if(!*p) return have?-1:(ssize_t)n;
    /* have is 6 after one letter of a group, 4 after two and 2 after three. */
    if(have==0 || have==6 || bits) return -1;
    ++p; while(isspace((uint8_t)*p)) ++p;
    if(have==4) { if(*p++!='=') return -1; while(isspace((uint8_t)*p)) ++p; }
    return *p?-1:(ssize_t)n;
}
static void osc_clipboard(KmVt *vt, const char *text) {
    const char *end=strchr(text,';'); char targets[sizeof("cpqs01234567")]=""; size_t n=0;
    if(!end || !end[1]) return;
    for(const char *p=text;p<end;++p) if(strchr("cpqs01234567",*p) && !strchr(targets,*p)) { targets[n++]=*p; targets[n]=0; }
    if(!strcmp(++end,"?")) { if(vt->host.clipboard_query) vt->host.clipboard_query(vt->data,targets,vt->bel); return; }
    char *copy=km_strdup(end); ssize_t bytes=decode_base64(copy);
    if(bytes>=0 && vt->host.clipboard) vt->host.clipboard(vt->data,targets,copy,(size_t)bytes);
    km_free(copy);
}

void vt_osc(KmVt *vt) {
    const char *p=vt->string; uint32_t number=0;
    if(vt->discard || !isdigit((uint8_t)*p)) return;
    for(;isdigit((uint8_t)*p);++p) number=number*10+(uint32_t)(*p-'0'); /* tmux lets it wrap */
    if(*p && *p!=';') return;
    if(*p) ++p;
    KmPalette *palette=vt->palette;
    switch(number) {
    case 0: case 2: set_title(vt); break;
    case 4: osc_palette(vt,p); break;
    case 7: if(km_screen_set_path(vt->screen,p)) vt_event(vt,KM_VT_PATH,0); break;
    case 8: osc_link(vt,p); break;
    case 9: osc_progress(vt,p); break;
    case 10: osc_colour(vt,"fg",palette?&palette->fg:NULL,p); break;
    case 11: osc_colour(vt,"bg",palette?&palette->bg:NULL,p); break;
    case 12: osc_cursor(vt,p); break;
    case 52: osc_clipboard(vt,p); break;
    case 104: osc_palette_reset(vt,p); break;
    case 110: osc_colour_reset(vt,palette?&palette->fg:NULL,p); break;
    case 111: osc_colour_reset(vt,palette?&palette->bg:NULL,p); break;
    case 112: if(!*p) vt->screen->cursor_colour=KM_COLOUR_NONE; break;
    case 133: osc_shell(vt,p); break;
    }
}
void vt_apc(KmVt *vt) {
    if(vt->discard) return;
    if(vt->string[0]=='G' && vt->host.graphics) vt->host.graphics(vt->data,'G',vt->string+1,vt->length-1);
    else set_title(vt);
}
void vt_rename(KmVt *vt) {
    if(!vt->discard && vt->options.allow_rename && km_utf8_valid(vt->string) && vt->host.rename) vt->host.rename(vt->data,vt->string);
}
/* DECRQSS. Only the cursor style can be asked for. */
static void report_setting(KmVt *vt) {
    const KmScreen *s=vt->screen;
    if(vt->length<3 || vt->string[1]!=' ' || vt->string[2]!='q') { vt_reply(vt,"\033P0$r\033\\"); return; }
    int style=vt->options.cursor_style>6?0:vt->options.cursor_style;
    if(s->cursor_style!=KM_CURSOR_DEFAULT)
        style=(s->cursor_style==KM_CURSOR_BLOCK?1:s->cursor_style==KM_CURSOR_UNDERLINE?3:5)+!(s->mode&KM_MODE_CURSOR_BLINKING);
    vt_reply(vt,"\033P1$r q%d q\033\\",style);
}
void vt_dcs(KmVt *vt) {
    static const char prefix[]="tmux;"; enum { PREFIX=sizeof(prefix)-1 };
    if(vt->discard) return;
    if(vt->string[0]=='q' && !vt->intermediates && vt->host.graphics) {
        KmBuf all={0}; km_buf_add_string(&all,vt->parameter); km_buf_add(&all,vt->string,vt->length);
        vt->host.graphics(vt->data,'q',km_buf_data(&all),km_buf_length(&all)); km_buf_free(&all);
    }
    if(vt->intermediates==1 && vt->intermediate[0]=='$' && vt->string[0]=='q') { report_setting(vt); return; }
    if(vt->options.allow_passthrough && vt->host.passthrough && vt->length>=PREFIX && !memcmp(vt->string,prefix,PREFIX))
        vt->host.passthrough(vt->data,vt->string+PREFIX,vt->length-PREFIX);
}
