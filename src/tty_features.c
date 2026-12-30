/* SPDX-License-Identifier: ISC */
/* Terminal features and overrides, following tty-features.c and tty-term.c of tmux 3.8a.
 *
 * Copyright (c) 2020 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "tty_internal.h"
#include <fnmatch.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

/* What the terminal can do: the capabilities from terminfo, changed by features that were
 * asked for or detected, changed by terminal-overrides, which have the last word. */

/* KEEP: only fills in capabilities that are missing. */
enum { KEEP=1 };
typedef struct { const char *name,*capabilities; unsigned flags; } Feature;
#define SET_256 "setab=\\E[%?%p1%{8}%<%t4%p1%d%e%p1%{16}%<%t10%p1%{8}%-%d%e48;5;%p1%d%;m:" \
                "setaf=\\E[%?%p1%{8}%<%t3%p1%d%e%p1%{16}%<%t9%p1%{8}%-%d%e38;5;%p1%d%;m"
/* The order is tmux's and gives the order of names in client_termfeatures. The capabilities
 * are in the format of terminal-overrides. ignorefkeys and utf8 have code of their own. */
static const Feature features[]={
    {"256","AX:" SET_256,0},
    {"appesc","Enesc=\\E[?7727h:Dsesc=\\E[?7727l",0},
    {"bpaste","Enbp=\\E[?2004h:Dsbp=\\E[?2004l",0},
    {"ccolour","Cs=\\E]12;%p1%s\\a:Cr=\\E]112\\a",0},
    {"clipboard","Ms=\\E]52;%p1%s;%p2%s\\a",0},
    {"hyperlinks","Hls=\\E]8;%?%p1%l%tid=%p1%s%;;%p2%s\\E\\\\",0},
    {"cstyle","Ss=\\E[%p1%d q:Se=\\E[2 q",KEEP},
    {"extkeys","Eneks=\\E[>4;2m:Dseks=\\E[>4m",0},
    {"focus","Enfcs=\\E[?1004h:Dsfcs=\\E[?1004l",0},
    {"ignorefkeys",NULL,0},
    {"margins","Enmg=\\E[?69h:Dsmg=\\E[?69l:Clmg=\\E[s:Cmg=\\E[%i%p1%d;%p2%ds",0},
    {"mouse","kmous=\\E[M",0},
    {"osc7","Swd=\\E]7;:fsl=\\a",0},
    {"overline","Smol=\\E[53m",0},
    {"progressbar","Spb=\\E]9;4;%p1%d;%p2%d\\E\\\\",0},
    {"rectfill","Rect",0},
    /* Also setab and setaf, since some terminals with RGB cannot use the 256 colour palette. */
    {"RGB","AX:setrgbf=\\E[38;2;%p1%d;%p2%d;%p3%dm:setrgbb=\\E[48;2;%p1%d;%p2%d;%p3%dm:" SET_256,0},
    {"sixel","Sxl",0},
    {"strikethrough","smxx=\\E[9m",0},
    {"sync","Sync=\\E[?2026%?%p1%{1}%-%tl%eh%;",0},
    {"title","tsl=\\E]0;:fsl=\\a",0},
    {"usstyle","Smulx=\\E[4::%p1%dm:Setulc=\\E[58::2::%p1%{65536}%/%d::%p1%{256}%/%{255}%&%d::%p1%{255}%&%d%;m:"
               "Setulc1=\\E[58::5::%p1%dm:ol=\\E[59m",0},
    {"utf8",NULL,0},
    /* Not in tmux: the Kitty graphics protocol. Placeholders have numbers as colours. */
    {"kitty","setrgbf=\\E[38;2;%p1%d;%p2%d;%p3%dm:setrgbb=\\E[48;2;%p1%d;%p2%d;%p3%dm:Setulc=\\E[58::2::%p1%{65536}%/%d::%p1%{256}%/%{255}%&%d::%p1%{255}%&%d%;m",0},
};
enum { FEATURE_256=0, FEATURE_CSTYLE=6, FEATURE_IGNOREFKEYS=9, FEATURE_RGB=16, FEATURE_SIXEL=17, FEATURE_UTF8=22, FEATURE_KITTY=23 };
_Static_assert(KM_COUNT(features)==FEATURE_KITTY+1,"feature numbers");

static int find_feature(const char *name, bool ignore_case) {
    for(size_t i=0;i<KM_COUNT(features);++i)
        if(!(ignore_case?strcasecmp:strcmp)(features[i].name,name)) return (int)i;
    return -1;
}
/* An unknown name ends the list, as in tmux. */
bool km_tty_enable_features(KmTty *t, const char *list, char separator) {
    uint32_t before=t->features;
    for(;;) {
        const char *end=strchrnul(list,separator); size_t n=(size_t)(end-list);
        bool off=n && list[n-1]=='@'; char *name=km_strndup(list,off?n-1:n);
        int i=find_feature(name,true);
        km_free(name);
        if(i<0) break;
        if(off) { t->features&=~(1u<<i); t->disabled|=1u<<i; }
        else if(!(t->disabled&1u<<i)) t->features|=1u<<i;
        if(!*end) break;
        list=end+1;
    }
    return (t->features&~before)!=0;
}
char *km_tty_feature_names(const KmTty *t) {
    KmBuf b={0};
    for(size_t i=0;i<KM_COUNT(features);++i)
        if(t->features&1u<<i) km_buf_printf(&b,"%s%s",km_buf_length(&b)?",":"",features[i].name);
    return km_buf_take(&b);
}

static void set_value(KmTtyValue *v, KmTtyCodeType type, int number, char *string) {
    km_free(v->string); v->type=type; v->number=number; v->string=string;
}
void km_tty_free_values(KmTty *t) {
    for(int i=0;i<KM_TTYC_COUNT;++i) set_value(&t->values[i],KM_TTY_NONE,0,NULL);
}
static int find_code(const char *name, size_t n) {
    for(int i=0;i<KM_TTYC_COUNT;++i)
        if(!strncmp(km_tty_codes[i].name,name,n) && !km_tty_codes[i].name[n]) return i;
    return -1;
}
/* Without the $<..> that asks for a delay. */
static char *without_padding(const char *s) {
    KmBuf b={0};
    for(;*s;++s) {
        if(s[0]=='$' && s[1]=='<') {
            s=strchrnul(s,'>');
            if(!*s) break;
            continue;
        }
        km_buf_add_byte(&b,(uint8_t)*s);
    }
    return km_buf_take(&b);
}
void km_tty_load(KmTty *t, const char *const *capabilities) {
    for(;capabilities && *capabilities;++capabilities) {
        const char *equals=strchr(*capabilities,'='),*error; int64_t n;
        int code=equals?find_code(*capabilities,(size_t)(equals-*capabilities)):-1;
        if(code<0) continue;
        KmTtyValue *v=&t->values[code];
        switch(km_tty_codes[code].type) {
            case KM_TTY_STRING: set_value(v,KM_TTY_STRING,0,without_padding(equals+1)); break;
            case KM_TTY_NUMBER: if(km_number(equals+1,0,INT_MAX,&n,&error)) set_value(v,KM_TTY_NUMBER,(int)n,NULL); break;
            case KM_TTY_FLAG: set_value(v,KM_TTY_FLAG,equals[1]=='1',NULL); break;
            default: break;
        }
    }
}

/* The next part of "a:b:c", where "::" is a colon. NULL at the end; the caller frees. */
static char *next_part(const char **p) {
    KmBuf b={0}; const char *s=*p;
    if(!*s) return NULL;
    for(;*s;++s) {
        if(*s==':' && *++s!=':') break;
        km_buf_add_byte(&b,(uint8_t)*s);
    }
    *p=s; return km_buf_take(&b);
}
/* Undo vis(3): the escapes that unvis(3) knows. If one is wrong the text is used as it is. */
static char *decode_escapes(const char *text) {
    static const char names[]="\\nrbavtfsE",bytes[]="\\\n\r\b\a\v\t\f \033";
    KmBuf b={0};
    for(const char *s=text;*s;++s) {
        const char *name; unsigned c=0;
        if(*s!='\\') { km_buf_add_byte(&b,(uint8_t)*s); continue; }
        if(!*++s) goto bad;
        if(*s=='\n' || *s=='$') continue;
        if(*s>='0' && *s<='7') {
            for(int i=0;i<3 && *s>='0' && *s<='7';++i) c=c*8+(unsigned)(*s++-'0');
            --s;
        } else if((name=strchr(names,*s))) c=(uint8_t)bytes[name-names];
        else if(*s=='M' || *s=='^') {
            if(*s=='M') {
                c=0200; ++s;
                if(*s=='-') { if(!s[1]) goto bad; c|=(uint8_t)*++s; km_buf_add_byte(&b,(uint8_t)c); continue; }
                if(*s!='^') goto bad;
            }
            if(!*++s) goto bad;
            c|=*s=='?'?0177:(unsigned)*s&037;
        } else goto bad;
        km_buf_add_byte(&b,(uint8_t)c);
    }
    return km_buf_take(&b); /* what follows a NUL is lost, like in tmux */
bad:
    km_buf_free(&b); return km_strdup(text);
}
static void apply(KmTty *t, const char *list, bool keep) {
    for(char *part;(part=next_part(&list));km_free(part)) {
        size_t n=strcspn(part,"="); bool has_value=part[n]=='=',off=!has_value && n && part[n-1]=='@';
        int code=n?find_code(part,off?n-1:n):-1; const char *error; int64_t number;
        if(code<0) continue;
        KmTtyValue *v=&t->values[code];
        if(keep && v->type!=KM_TTY_NONE) continue;
        if(off) { set_value(v,KM_TTY_NONE,0,NULL); continue; }
        char *value=decode_escapes(has_value?part+n+1:"");
        switch(km_tty_codes[code].type) {
            case KM_TTY_STRING: set_value(v,KM_TTY_STRING,0,value); value=NULL; break;
            case KM_TTY_NUMBER: if(km_number(value,0,INT_MAX,&number,&error)) set_value(v,KM_TTY_NUMBER,(int)number,NULL); break;
            case KM_TTY_FLAG: set_value(v,KM_TTY_FLAG,1,NULL); break;
            default: break;
        }
        km_free(value);
    }
}
/* The items of a "pattern:item:item" option if the pattern matches this terminal. */
static const char *matching_items(const KmTty *t, const char *option) {
    char *pattern=next_part(&option); bool match=pattern && !fnmatch(pattern,t->term,0);
    km_free(pattern); return match?option:NULL;
}
void km_tty_apply_overrides(KmTty *t) {
    for(size_t i=0;i<t->overrides.count;++i) apply(t,t->overrides.items[i],false);
    t->rgb=km_tty_has(t,KM_TTYC_SETRGBF) && km_tty_has(t,KM_TTYC_SETRGBB);
    /* The nearest ASCII characters if there is no line drawing. */
    const char *acs=km_tty_has(t,KM_TTYC_ACSC)?km_tty_string(t,KM_TTYC_ACSC):"a#j+k+l+m+n+o-p-q-r-s-t+u+v+w+x|y<z>~.";
    memset(t->acs,0,sizeof(t->acs));
    for(;acs[0] && acs[1];acs+=2)
        if((uint8_t)acs[0]<128 && (uint8_t)acs[1]>=' ' && acs[1]!=0177) t->acs[(uint8_t)acs[0]]=acs[1];
    if(km_tty_has(t,KM_TTYC_MS)) {
        KmBuf b={0};
        if(!km_terminfo_expand_strings(&b,km_tty_string(t,KM_TTYC_MS),(const char *[]){"c","?"},2))
            { set_value(&t->values[KM_TTYC_MS],KM_TTY_NONE,0,NULL); t->bad_clipboard=true; }
        else t->bad_clipboard=false;
        km_buf_free(&b);
    }
}
bool km_tty_apply_features(KmTty *t) {
    uint32_t wanted=t->features&~t->disabled&~t->applied;
    for(size_t i=0;i<KM_COUNT(features);++i) {
        if(!(wanted&1u<<i)) continue;
        if(features[i].capabilities) apply(t,features[i].capabilities,features[i].flags&KEEP);
        if(i==FEATURE_IGNOREFKEYS)
            for(int code=KM_TTYC_KF1;code<=KM_TTYC_KF9;++code) set_value(&t->values[code],KM_TTY_NONE,0,NULL);
        if(i==FEATURE_UTF8) t->utf8=true;
        if(i==FEATURE_256 || i==FEATURE_RGB) t->palette_256=true;
    }
    t->applied|=wanted; return wanted!=0;
}
bool km_tty_set_up_features(KmTty *t, const KmTtyConfig *config, char **error) {
    const char *items;
    km_tty_load(t,config->capabilities);
    if(config->features) km_tty_enable_features(t,config->features,',');
    for(const char *const *o=config->terminal_features;o && *o;++o)
        if((items=matching_items(t,*o))) km_tty_enable_features(t,items,':');
    if(config->colorterm) {
        if(!strcasecmp(config->colorterm,"truecolor") || !strcasecmp(config->colorterm,"24bit"))
            km_tty_enable_features(t,"RGB",',');
        else if(strstr(config->colorterm,"256")) km_tty_enable_features(t,"256",',');
    }
    for(const char *const *o=config->terminal_overrides;o && *o;++o)
        if((items=matching_items(t,*o))) km_strings_add(&t->overrides,items);
    km_tty_apply_overrides(t);
    if(!km_tty_has(t,KM_TTYC_CLEAR) || !km_tty_has(t,KM_TTYC_CUP)) {
        if(error) *error=km_printf("terminal does not support %s",km_tty_has(t,KM_TTYC_CLEAR)?"cup":"clear");
        return false;
    }
    /* Terminals like the VT100 can be asked what they are, and support or ignore these. */
    if(km_tty_number(t,KM_TTYC_XT) || !strncmp(km_tty_string(t,KM_TTYC_CLEAR),"\033[",2)) {
        t->vt100=true; km_tty_enable_features(t,"bpaste,focus,title",',');
    }
    if((km_tty_number(t,KM_TTYC_TC) || km_tty_has(t,KM_TTYC_RGB)) && !t->rgb) km_tty_enable_features(t,"RGB",',');
    if(km_tty_apply_features(t)) km_tty_apply_overrides(t);
    return true;
}

/* Features of terminals that say who they are. */
void km_tty_identify(KmTty *t, const char *program) {
#define MODERN "256,RGB,bpaste,clipboard,mouse,strikethrough,title,"
    static const struct { const char *name,*features; } known[]={
        {"mintty",MODERN "appesc,ccolour,cstyle,extkeys,margins,overline,usstyle"},
        {"tmux",MODERN "ccolour,cstyle,extkeys,focus,overline,usstyle,hyperlinks,progressbar"},
        {"rxvt-unicode","256,bpaste,ccolour,cstyle,mouse,title,ignorefkeys"},
        {"iTerm2",MODERN "cstyle,extkeys,margins,usstyle,sync,osc7,hyperlinks,progressbar"},
        {"foot",MODERN "ccolour,cstyle,extkeys,usstyle,sync,osc7,hyperlinks"},
        {"WezTerm",MODERN "ccolour,cstyle,extkeys,focus,hyperlinks,margins,usstyle"},
        {"ghostty",MODERN "ccolour,cstyle,extkeys,focus,margins,overline,hyperlinks,osc7,sync,usstyle,progressbar"},
        {"Rio",MODERN "ccolour,cstyle,focus,overline,hyperlinks,osc7,sync,usstyle,progressbar"},
        {"XTerm",MODERN "ccolour,cstyle,extkeys,focus"},
        /* Not in tmux: Kitty, and Kilix, which is built on it and gives the same answer. */
        {"kitty",MODERN "ccolour,cstyle,extkeys,focus,hyperlinks,osc7,overline,progressbar,sync,usstyle"},
    };
#undef MODERN
    for(size_t i=0;i<KM_COUNT(known);++i)
        if(!strcmp(known[i].name,program)) km_tty_enable_features(t,known[i].features,',');
    /* Kitty has a protocol of its own for extended keys, which sends CSI u as well. What the user
     * says in terminal-overrides comes later and wins. */
    if(!strcmp(program,"kitty")) {
        km_strings_add(&t->overrides,"Eneks=\\E[=1u:Dseks=\\E[=0u");
        char *item=t->overrides.items[t->overrides.count-1];
        memmove(t->overrides.items+1,t->overrides.items,(t->overrides.count-1)*sizeof(char *));
        t->overrides.items[0]=item;
    }
}

void km_tty_apply(KmTty *t, const char *override) {
    KmBuf b={0};
    for(const char *s=override;*s;++s) { if(*s==':') km_buf_add_byte(&b,':'); km_buf_add_byte(&b,(uint8_t)*s); }
    char *item=km_buf_take(&b);
    /* The last one wins, so a repeated one moves to the end. */
    for(size_t i=0;i<t->overrides.count;++i) if(!strcmp(t->overrides.items[i],item)) {
        char *old=t->overrides.items[i];
        memmove(t->overrides.items+i,t->overrides.items+i+1,(t->overrides.count-i)*sizeof(char *));
        --t->overrides.count; km_free(old); break;
    }
    km_strings_take(&t->overrides,item);
    km_tty_apply_overrides(t); km_tty_features_changed(t);
}
void km_tty_add_features(KmTty *t, const char *list) {
    km_tty_enable_features(t,list,',');
    if(km_tty_apply_features(t)) { km_tty_apply_overrides(t); km_tty_features_changed(t); }
}
bool km_tty_has_capability(const KmTty *t, const char *name) {
    int code=find_code(name,strlen(name));
    return code>=0 && code<KM_TTYC_TMUX_COUNT && km_tty_has(t,(KmTtyCode)code);
}
/* Applied, or everything it would set is there already. */
bool km_tty_has_feature(const KmTty *t, const char *name) {
    int i=find_feature(name,false);
    if(i==FEATURE_UTF8) return t->utf8;
    if(i<0) return false;
    if(t->applied&1u<<i) return true;
    if(i==FEATURE_IGNOREFKEYS || i==FEATURE_CSTYLE || i==FEATURE_SIXEL || i==FEATURE_KITTY) return false;
    if((i==FEATURE_256 || i==FEATURE_RGB) && !t->palette_256) return false;
    const char *list=features[i].capabilities; bool all=true;
    for(char *part;(part=next_part(&list));km_free(part)) {
        int code=find_code(part,strcspn(part,"="));
        if(code<0 || !km_tty_has(t,(KmTtyCode)code)) all=false;
    }
    return all;
}
/* At most 127 characters, cut between two of them, like tmux. */
static void add_visible(KmBuf *out, const char *s) {
    size_t used=0;
    for(;*s;++s) {
        static const char bytes[]="\n\r\b\a\v\t\f",names[]="nrbavtf";
        char one[5]; const char *special=strchr(bytes,*s); size_t n;
        if(special) n=(size_t)snprintf(one,sizeof(one),"\\%c",names[special-bytes]);
        else if(*s=='\\') n=(size_t)snprintf(one,sizeof(one),"\\\\");
        else if(*s>=' ' && *s<0177) n=(size_t)snprintf(one,sizeof(one),"%c",*s);
        else n=(size_t)snprintf(one,sizeof(one),"\\%03o",(uint8_t)*s);
        if((used+=n)>127) break;
        km_buf_add(out,one,n);
    }
}
unsigned km_tty_flags(const KmTty *t) {
    enum { COLOURS_256=1, NO_AM=2, MARGINS=4, RECTANGLES=8, RGB=0x10, VT100=0x20, SIXEL=0x40 };
    unsigned flags=0;
    if(t->palette_256) flags|=COLOURS_256;
    if(!km_tty_number(t,KM_TTYC_AM)) flags|=NO_AM;
    if(km_tty_has(t,KM_TTYC_CMG) && km_tty_has(t,KM_TTYC_CLMG)) flags|=MARGINS;
    if(km_tty_has(t,KM_TTYC_RECT)) flags|=RECTANGLES;
    if(t->rgb) flags|=RGB;
    if(t->vt100) flags|=VT100;
    if(t->applied&1u<<FEATURE_SIXEL) flags|=SIXEL;
    return flags|(t->bad_clipboard?KM_TTY_BAD_CLIPBOARD:0);
}
char *km_tty_describe(const KmTty *t, unsigned index) {
    if(index>=KM_TTYC_TMUX_COUNT) return NULL;
    const KmTtyValue *v=&t->values[index]; KmBuf b={0};
    km_buf_printf(&b,"%4u: %s: ",index,km_tty_codes[index].name);
    switch(v->type) {
        case KM_TTY_STRING: km_buf_add_string(&b,"(string) "); add_visible(&b,v->string); break;
        case KM_TTY_NUMBER: km_buf_printf(&b,"(number) %d",v->number); break;
        case KM_TTY_FLAG: km_buf_printf(&b,"(flag) %s",v->number?"true":"false"); break;
        default: km_buf_add_string(&b,"[missing]"); break;
    }
    return km_buf_take(&b);
}
