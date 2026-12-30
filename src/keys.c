/* SPDX-License-Identifier: ISC */
/* Key names, following key-string.c of tmux 3.8a.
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
#include "keys.h"
#include "utf8.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

typedef struct { const char *name; KmKey key; } Name;
#define META KM_KEY_IMPLIED_META
/* The first name of a key is the one that is printed. */
static const Name names[]={
    {"F1",KM_KEY_F1|META},{"F2",KM_KEY_F2|META},{"F3",KM_KEY_F3|META},{"F4",KM_KEY_F4|META},
    {"F5",KM_KEY_F5|META},{"F6",KM_KEY_F6|META},{"F7",KM_KEY_F7|META},{"F8",KM_KEY_F8|META},
    {"F9",KM_KEY_F9|META},{"F10",KM_KEY_F10|META},{"F11",KM_KEY_F11|META},{"F12",KM_KEY_F12|META},
    {"IC",KM_KEY_IC|META},{"Insert",KM_KEY_IC|META},{"DC",KM_KEY_DC|META},{"Delete",KM_KEY_DC|META},
    {"Home",KM_KEY_HOME|META},{"End",KM_KEY_END|META},
    {"NPage",KM_KEY_NPAGE|META},{"PageDown",KM_KEY_NPAGE|META},{"PgDn",KM_KEY_NPAGE|META},
    {"PPage",KM_KEY_PPAGE|META},{"PageUp",KM_KEY_PPAGE|META},{"PgUp",KM_KEY_PPAGE|META},
    {"BTab",KM_KEY_BTAB},{"Space",' '},{"BSpace",KM_KEY_BACKSPACE},
    /* Only Tab, Enter and Escape are real keys. The others help to read a log. */
    {"[NUL]",0},{"[SOH]",1},{"[STX]",2},{"[ETX]",3},{"[EOT]",4},{"[ENQ]",5},{"[ASC]",6},{"[BEL]",7},
    {"[BS]",8},{"Tab",9},{"[LF]",10},{"[VT]",11},{"[FF]",12},{"Enter",13},{"[SO]",14},{"[SI]",15},
    {"[DLE]",16},{"[DC1]",17},{"[DC2]",18},{"[DC3]",19},{"[DC4]",20},{"[NAK]",21},{"[SYN]",22},
    {"[ETB]",23},{"[CAN]",24},{"[EM]",25},{"[SUB]",26},{"Escape",27},{"[FS]",28},{"[GS]",29},
    {"[RS]",30},{"[US]",31},
    {"Up",KM_KEY_UP|KM_KEY_CURSOR|META},{"Down",KM_KEY_DOWN|KM_KEY_CURSOR|META},
    {"Left",KM_KEY_LEFT|KM_KEY_CURSOR|META},{"Right",KM_KEY_RIGHT|KM_KEY_CURSOR|META},
    {"KP/",KM_KEY_KP_SLASH|KM_KEY_KEYPAD},{"KP*",KM_KEY_KP_STAR|KM_KEY_KEYPAD},
    {"KP-",KM_KEY_KP_MINUS|KM_KEY_KEYPAD},{"KP7",KM_KEY_KP_SEVEN|KM_KEY_KEYPAD},
    {"KP8",KM_KEY_KP_EIGHT|KM_KEY_KEYPAD},{"KP9",KM_KEY_KP_NINE|KM_KEY_KEYPAD},
    {"KP+",KM_KEY_KP_PLUS|KM_KEY_KEYPAD},{"KP4",KM_KEY_KP_FOUR|KM_KEY_KEYPAD},
    {"KP5",KM_KEY_KP_FIVE|KM_KEY_KEYPAD},{"KP6",KM_KEY_KP_SIX|KM_KEY_KEYPAD},
    {"KP1",KM_KEY_KP_ONE|KM_KEY_KEYPAD},{"KP2",KM_KEY_KP_TWO|KM_KEY_KEYPAD},
    {"KP3",KM_KEY_KP_THREE|KM_KEY_KEYPAD},{"KPEnter",KM_KEY_KP_ENTER|KM_KEY_KEYPAD},
    {"KP0",KM_KEY_KP_ZERO|KM_KEY_KEYPAD},{"KP.",KM_KEY_KP_PERIOD|KM_KEY_KEYPAD},
};
/* Printed, but not accepted as input. */
static const Name print_only[]={
    {"Unknown",KM_KEY_UNKNOWN},{"FocusIn",KM_KEY_FOCUS_IN},
    {"FocusOut",KM_KEY_FOCUS_OUT},{"PasteStart",KM_KEY_PASTE_START},{"PasteEnd",KM_KEY_PASTE_END},
    {"ReportDarkTheme",KM_KEY_REPORT_DARK},{"ReportLightTheme",KM_KEY_REPORT_LIGHT},
    {"Mouse",KM_KEY_MOUSE},{"Dragging",KM_KEY_DRAGGING},
};
#undef META

/* Mouse keys are named event, button, place. */
static const struct { const char *name; KmMouseWhat what; bool buttons; } mouse_events[]={
    {"MouseDown",KM_MOUSE_DOWN,true},{"MouseUp",KM_MOUSE_UP,true},
    {"MouseDragEnd",KM_MOUSE_DRAG_END,true},{"MouseDrag",KM_MOUSE_DRAG,true}, /* longer name first */
    {"WheelUp",KM_MOUSE_WHEEL_UP,false},{"WheelDown",KM_MOUSE_WHEEL_DOWN,false},
    {"SecondClick",KM_MOUSE_SECOND_CLICK,true},{"DoubleClick",KM_MOUSE_DOUBLE_CLICK,true},
    {"TripleClick",KM_MOUSE_TRIPLE_CLICK,true},
};
static const char *const mouse_places[]={
    [KM_AT_PANE]="Pane",[KM_AT_STATUS]="Status",[KM_AT_STATUS_LEFT]="StatusLeft",
    [KM_AT_STATUS_RIGHT]="StatusRight",[KM_AT_STATUS_DEFAULT]="StatusDefault",[KM_AT_BORDER]="Border",
    [KM_AT_SCROLLBAR_UP]="ScrollbarUp",[KM_AT_SCROLLBAR_SLIDER]="ScrollbarSlider",
    [KM_AT_SCROLLBAR_DOWN]="ScrollbarDown",[KM_AT_EMPTY]="Empty",
    [KM_AT_CONTROL0]="Control0","Control1","Control2","Control3","Control4","Control5","Control6",
    "Control7","Control8","Control9",
};
static bool real_button(unsigned b) { return (b>=1 && b<=3) || (b>=6 && b<=11); }

static KmKey parse_mouse(const char *s) {
    for(size_t i=0;i<KM_COUNT(mouse_events);++i) {
        size_t n=strlen(mouse_events[i].name); unsigned button=0;
        if(strncasecmp(s,mouse_events[i].name,n)) continue;
        const char *rest=s+n;
        if(mouse_events[i].buttons) {
            if(!isdigit((unsigned char)*rest) || *rest=='0') continue;
            button=(unsigned)(*rest++-'0');
            if(isdigit((unsigned char)*rest)) button=button*10+(unsigned)(*rest++-'0');
            if(!real_button(button)) continue;
        }
        for(size_t p=0;p<KM_COUNT(mouse_places);++p)
            if(!strcasecmp(rest,mouse_places[p])) return KM_KEY_MOUSE_CODE(mouse_events[i].what,p,button);
    }
    return KM_KEY_UNKNOWN;
}
static bool print_mouse(KmKey key, char *out, size_t size) {
    unsigned what=(unsigned)(key>>12&0xf),button=(unsigned)(key>>8&0xf),place=(unsigned)(key&0xff);
    if(key<KM_KEY_MOUSE_BASE || key>>16!=KM_KEY_MOUSE_BASE>>16 || place>=KM_COUNT(mouse_places)) return false;
    if(what==KM_MOUSE_MOVE) {
        if(button || place==KM_AT_STATUS_DEFAULT || place>KM_AT_BORDER) return false;
        snprintf(out,size,"MouseMove%s",mouse_places[place]); return true;
    }
    for(size_t i=0;i<KM_COUNT(mouse_events);++i) {
        if(mouse_events[i].what!=what) continue;
        if(mouse_events[i].buttons?!real_button(button):button!=0) return false;
        if(button) snprintf(out,size,"%s%u%s",mouse_events[i].name,button,mouse_places[place]);
        else snprintf(out,size,"%s%s",mouse_events[i].name,mouse_places[place]);
        return true;
    }
    return false;
}

static KmKey parse_name(const char *s) {
    unsigned user;
    for(size_t i=0;i<KM_COUNT(names);++i) if(!strcasecmp(s,names[i].name)) return names[i].key;
    KmKey key=parse_mouse(s);
    if(key!=KM_KEY_UNKNOWN) return key;
    if(sscanf(s,"User%u",&user)==1 && user<=KM_USER_KEYS) return KM_KEY_USER_BASE+user;
    return KM_KEY_UNKNOWN;
}
KmKey km_key_parse(const char *s) {
    KmKey modifiers=0,key;
    if(!strcasecmp(s,"None")) return KM_KEY_NONE;
    if(!strcasecmp(s,"Any")) return KM_KEY_ANY;
    if(s[0]=='0' && s[1]=='x') {
        unsigned u;
        if(sscanf(s+2,"%x",&u)!=1 || u>0x10ffff || (u>=0xd800 && u<=0xdfff)) return KM_KEY_UNKNOWN;
        return u;
    }
    if(s[0]=='^' && s[1]) {
        if(!s[2]) return (KmKey)tolower((unsigned char)s[1])|KM_KEY_CTRL;
        modifiers=KM_KEY_CTRL; ++s;
    }
    for(;s[0] && s[1]=='-';s+=2) switch(s[0]) {
        case 'C': case 'c': modifiers|=KM_KEY_CTRL; break;
        case 'M': case 'm': modifiers|=KM_KEY_META; break;
        case 'S': case 's': modifiers|=KM_KEY_SHIFT; break;
        default: return KM_KEY_UNKNOWN;
    }
    if(!s[0]) return KM_KEY_UNKNOWN;
    if(!s[1] && (unsigned char)s[0]<=127) return (unsigned char)s[0]<32?KM_KEY_UNKNOWN:((KmKey)s[0]|modifiers);
    if((unsigned char)s[0]>127) {
        uint32_t c; size_t n=strlen(s);
        if(km_utf8_decode(s,n,&c)!=(int)n) return KM_KEY_UNKNOWN;
        return c|modifiers;
    }
    key=parse_name(s);
    if(key==KM_KEY_UNKNOWN) return key;
    if(!(modifiers&KM_KEY_META)) key&=~KM_KEY_IMPLIED_META;
    return key|modifiers;
}

static const char *find_name(const Name *table, size_t count, KmKey code) {
    for(size_t i=0;i<count;++i) if((table[i].key&KM_KEY_CODE)==code) return table[i].name;
    return NULL;
}
const char *km_key_name(KmKey key, bool with_flags) {
    static char out[64];
    char text[40]=""; const char *s=text; KmKey code=key&KM_KEY_CODE,shown=key;
    if(key&KM_KEY_LITERAL) { text[0]=(char)(key&0xff); shown=0; }
    else if(code==KM_KEY_NONE) s="None";
    else if(code==KM_KEY_ANY) s="Any";
    else if((s=find_name(print_only,KM_COUNT(print_only),code))) ;
    else if((s=find_name(names,KM_COUNT(names),code))) ;
    else {
        s=text;
        if(km_key_is_user(code)) {
            /* tmux has room for seven characters and prints User1000 as User100. */
            snprintf(text,sizeof(text),"User%u",(unsigned)(code-KM_KEY_USER_BASE)); text[7]=0;
        }
        else if(km_key_is_unicode(code)) {
            /* A stray byte has no name. */
            if(code<0xd800 || code>0xdfff) text[km_utf8_encode((uint32_t)code,text)]=0;
        } else if(code>127) {
            if(!print_mouse(code,text,sizeof(text))) {
                snprintf(text,sizeof(text),"Invalid#%llx",(unsigned long long)key); shown=0;
            }
        } else if(code==127) s="C-?";
        else text[0]=(char)code;
    }
    snprintf(out,sizeof(out),"%s%s%s%s",shown&KM_KEY_CTRL?"C-":"",shown&KM_KEY_META?"M-":"",
             shown&KM_KEY_SHIFT?"S-":"",s);
    if(with_flags && key&KM_KEY_FLAGS) {
        size_t n=strlen(out);
        snprintf(out+n,sizeof(out)-n,"[%s%s%s%s%s]",key&KM_KEY_LITERAL?"L":"",key&KM_KEY_KEYPAD?"K":"",
                 key&KM_KEY_CURSOR?"C":"",key&KM_KEY_IMPLIED_META?"I":"",key&KM_KEY_SENT?"S":"");
    }
    return out;
}
