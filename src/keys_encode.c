/* SPDX-License-Identifier: ISC */
/* What keys send to a pane, following input-keys.c of tmux 3.8a.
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
#include "screen.h"
#include "utf8.h"
#include <stdio.h>
#include <string.h>

/* What a key sends normally, in application keypad or cursor mode, and with modifiers.
 * The _ in the last one stands for the modifier number. */
static const struct { KmKey key; const char *plain,*application,*modified; } sequences[]={
    {KM_KEY_PASTE_START,"\033[200~",NULL,NULL},{KM_KEY_PASTE_END,"\033[201~",NULL,NULL},
    {KM_KEY_F1,"\033OP",NULL,"\033[1;_P"},{KM_KEY_F2,"\033OQ",NULL,"\033[1;_Q"},
    {KM_KEY_F3,"\033OR",NULL,"\033[1;_R"},{KM_KEY_F4,"\033OS",NULL,"\033[1;_S"},
    {KM_KEY_F5,"\033[15~",NULL,"\033[15;_~"},{KM_KEY_F6,"\033[17~",NULL,"\033[17;_~"},
    {KM_KEY_F7,"\033[18~",NULL,"\033[18;_~"},{KM_KEY_F8,"\033[19~",NULL,"\033[19;_~"},
    {KM_KEY_F9,"\033[20~",NULL,"\033[20;_~"},{KM_KEY_F10,"\033[21~",NULL,"\033[21;_~"},
    {KM_KEY_F11,"\033[23~",NULL,"\033[23;_~"},{KM_KEY_F12,"\033[24~",NULL,"\033[24;_~"},
    {KM_KEY_IC,"\033[2~",NULL,"\033[2;_~"},{KM_KEY_DC,"\033[3~",NULL,"\033[3;_~"},
    {KM_KEY_HOME,"\033[1~",NULL,"\033[1;_H"},{KM_KEY_END,"\033[4~",NULL,"\033[1;_F"},
    {KM_KEY_NPAGE,"\033[6~",NULL,"\033[6;_~"},{KM_KEY_PPAGE,"\033[5~",NULL,"\033[5;_~"},
    {KM_KEY_BTAB,"\033[Z",NULL,NULL},
    {KM_KEY_UP,"\033[A","\033OA","\033[1;_A"},{KM_KEY_DOWN,"\033[B","\033OB","\033[1;_B"},
    {KM_KEY_RIGHT,"\033[C","\033OC","\033[1;_C"},{KM_KEY_LEFT,"\033[D","\033OD","\033[1;_D"},
    {KM_KEY_KP_SLASH,"/","\033Oo",NULL},{KM_KEY_KP_STAR,"*","\033Oj",NULL},
    {KM_KEY_KP_MINUS,"-","\033Om",NULL},{KM_KEY_KP_SEVEN,"7","\033Ow",NULL},
    {KM_KEY_KP_EIGHT,"8","\033Ox",NULL},{KM_KEY_KP_NINE,"9","\033Oy",NULL},
    {KM_KEY_KP_PLUS,"+","\033Ok",NULL},{KM_KEY_KP_FOUR,"4","\033Ot",NULL},
    {KM_KEY_KP_FIVE,"5","\033Ou",NULL},{KM_KEY_KP_SIX,"6","\033Ov",NULL},
    {KM_KEY_KP_ONE,"1","\033Oq",NULL},{KM_KEY_KP_TWO,"2","\033Or",NULL},
    {KM_KEY_KP_THREE,"3","\033Os",NULL},{KM_KEY_KP_ENTER,"\n","\033OM",NULL},
    {KM_KEY_KP_ZERO,"0","\033Op",NULL},{KM_KEY_KP_PERIOD,".","\033On",NULL},
};
/* 2 for Shift, 3 for Meta, 5 for Ctrl and their sums, as xterm numbers them. */
static int modifier_number(KmKey key) {
    return 1+(key&KM_KEY_SHIFT?1:0)+(key&KM_KEY_META?2:0)+(key&KM_KEY_CTRL?4:0);
}
/* The sequence for exactly this key, its modifiers and its flags. */
static bool find(KmKey key, char out[16]) {
    KmKey code=key&KM_KEY_CODE,modifiers=key&KM_KEY_MODIFIERS,flags=key&KM_KEY_FLAGS;
    for(size_t i=0;i<KM_COUNT(sequences);++i) {
        const char *s=NULL;
        if(sequences[i].key!=code) continue;
        if(modifiers) {
            /* Meta inside a sequence counts only if it is known to belong there. */
            if(flags==(key&KM_KEY_META?KM_KEY_IMPLIED_META:0)) s=sequences[i].modified;
        } else if(!flags || (flags==KM_KEY_IMPLIED_META && code<=KM_KEY_PASTE_END)) s=sequences[i].plain;
        else if(flags==KM_KEY_CURSOR || flags==KM_KEY_KEYPAD) s=sequences[i].application;
        if(!s) return false;
        snprintf(out,16,"%s",s);
        if(modifiers) *strchr(out,'_')=(char)('0'+modifier_number(key));
        return true;
    }
    return false;
}

static void add_character(KmBuf *out, KmKey code) {
    char text[4];
    if(code<0xd800 || code>0xdfff) km_buf_add(out,text,km_utf8_encode((uint32_t)code,text));
}
/* The old way, with many keys that share a code. */
static bool encode_old(KmBuf *out, KmKey key) {
    static const char from[]="1!9(0)=+;:'\",<.>/-8? 2",to[]="119900=+;;'',,..\x1f\x1f\x7f\x7f\0\0";
    KmKey code=key&KM_KEY_CODE;
    if(key&KM_KEY_META) km_buf_add_byte(out,033);
    if(km_key_is_unicode(code)) { add_character(out,code); return true; }
    if(key&KM_KEY_CTRL && code!='\r' && code!='\n' && code!='\t') {
        const char *p=strchr(from,(int)code);
        if(p) code=(KmKey)to[p-from];
        else if(code>='3' && code<='7') code-=030;
        else if(code>='@' && code<='~') code&=0x1f;
        else return false;
    }
    km_buf_add_byte(out,(uint8_t)(code&0x7f));
    return true;
}
static bool encode_extended(KmBuf *out, KmKey key, int format) {
    KmKey code=key&KM_KEY_CODE;
    if(!(key&KM_KEY_MODIFIERS) || (code>=0xd800 && code<=0xdfff)) return false;
    if(format==2) km_buf_printf(out,"\033[%llu;%du",(unsigned long long)code,modifier_number(key));
    else km_buf_printf(out,"\033[27;%d;%llu~",modifier_number(key),(unsigned long long)code);
    return true;
}
/* Keys that stay in the old form while a program asks only for modifyOtherKeys 1. */
static bool is_old_in_mode_1(KmKey key) {
    KmKey code=key&KM_KEY_CODE;
    if((key&(KM_KEY_CTRL|KM_KEY_META))==KM_KEY_META) return true;
    return key&KM_KEY_CTRL && (code==' ' || code=='/' || code=='@' || code=='^' ||
        (code>='2' && code<='8') || (code>='@' && code<='~'));
}

bool km_key_encode(KmBuf *out, KmKey key, const KmKeyTarget *target) {
    char text[16];
    if(key&KM_KEY_LITERAL) { km_buf_add_byte(out,(uint8_t)key); return true; }
    if(km_key_is_mouse(key)) return false; /* needs a place, see km_mouse_encode() */
    key&=~(KM_KEY_VI|KM_KEY_SENT);
    if((key&KM_KEY_CODE)==KM_KEY_BACKSPACE) {
        KmKey to=target->backspace,code=to&KM_KEY_CODE;
        if(!(key&KM_KEY_MODIFIERS)) {
            int byte=-1;
            if(!(to&KM_KEY_MODIFIERS)) byte=(uint8_t)to;
            else if((to&KM_KEY_MODIFIERS)==KM_KEY_CTRL) {
                if(code=='?') byte=0x7f;
                else if(code>='@' && code<='_') byte=(int)code-0x40;
                else if(code>='a' && code<='z') byte=(int)code-0x60;
            }
            if(byte>=0 && byte!=0xff) km_buf_add_byte(out,(uint8_t)byte);
            return true;
        }
        key=to|(key&(KM_KEY_FLAGS|KM_KEY_MODIFIERS));
    }
    if((key&KM_KEY_CODE)==KM_KEY_BTAB) {
        if(target->mode&KM_MODE_KEYS_EXTENDED_2) key='\t'|(key&~KM_KEY_CODE)|KM_KEY_SHIFT;
        else key&=~KM_KEY_MODIFIERS;
    }
    if(!(key&~KM_KEY_CODE)) {
        if(key=='\t' || key=='\r' || key==033 || (key>=0x20 && key<=0x7f)) {
            km_buf_add_byte(out,(uint8_t)key); return true;
        }
        if(km_key_is_unicode(key)) { add_character(out,key); return true; }
    }
    if(!(target->mode&KM_MODE_KKEYPAD)) key&=~KM_KEY_KEYPAD;
    if(!(target->mode&KM_MODE_KCURSOR)) key&=~KM_KEY_CURSOR;
    bool escape=key&KM_KEY_META && !(key&KM_KEY_IMPLIED_META);
    if(find(key,text) || (escape && find(key&~KM_KEY_META,text)) ||
       (key&KM_KEY_CURSOR && find(key&~KM_KEY_CURSOR,text)) ||
       (key&KM_KEY_KEYPAD && find(key&~KM_KEY_KEYPAD,text))) {
        KmKey code=key&KM_KEY_CODE;
        if((code==KM_KEY_PASTE_START || code==KM_KEY_PASTE_END) && !(target->mode&KM_MODE_BRACKETPASTE)) return true;
        if(escape) km_buf_add_byte(out,033);
        km_buf_add_string(out,text); return true;
    }
    if((key&KM_KEY_CODE)>=KM_KEY_USER_BASE) return true;
    if(target->mode&KM_MODE_KEYS_EXTENDED_2) return encode_extended(out,key,target->extended_format);
    else if(target->mode&KM_MODE_KEYS_EXTENDED && !is_old_in_mode_1(key))
        return encode_extended(out,key,target->extended_format);
    return encode_old(out,key);
}

enum { BUTTON_MASK=195, DRAG=32, BUTTON_OFFSET=0x20, POSITION_OFFSET=0x21, OLD_MAX=0xff, UTF8_MAX=0x7ff };
static bool is_release(unsigned button) { return (button&BUTTON_MASK)==3; }
static void add_split(KmBuf *out, unsigned c) {
    if(c>0x7f) { km_buf_add_byte(out,(uint8_t)(c>>6|0xc0)); km_buf_add_byte(out,(uint8_t)((c&0x3f)|0x80)); }
    else km_buf_add_byte(out,(uint8_t)c);
}
void km_mouse_encode(KmBuf *out, const KmMouse *m, unsigned x, unsigned y, uint32_t mode) {
    unsigned button=m->sgr && m->release?3:m->button; /* the button as the old formats say it */
    if(!(mode&KM_MODES_MOUSE)) return;
    if(button&DRAG && !(mode&(KM_MODE_MOUSE_BUTTON|KM_MODE_MOUSE_ALL))) return;
    /* Movement without a button is only for programs that asked for all of it. */
    if(!(mode&KM_MODE_MOUSE_ALL)) {
        if(m->sgr) { if(m->button&DRAG && is_release(m->button)) return; }
        else if(button&DRAG && is_release(button) && is_release(m->last_button)) return;
    }
    /* An old report does not say which button was released, so it cannot become an SGR one. */
    if(m->sgr && mode&KM_MODE_MOUSE_SGR) {
        km_buf_printf(out,"\033[<%u;%u;%u%c",m->button,x+1,y+1,m->release?'m':'M');
    } else if(mode&KM_MODE_MOUSE_UTF8) {
        if(button>UTF8_MAX-BUTTON_OFFSET || x>UTF8_MAX-POSITION_OFFSET || y>UTF8_MAX-POSITION_OFFSET) return;
        km_buf_add_string(out,"\033[M");
        add_split(out,button+BUTTON_OFFSET); add_split(out,x+POSITION_OFFSET); add_split(out,y+POSITION_OFFSET);
    } else {
        if(button>OLD_MAX-BUTTON_OFFSET) return;
        km_buf_add_string(out,"\033[M");
        km_buf_add_byte(out,(uint8_t)(button+BUTTON_OFFSET));
        km_buf_add_byte(out,(uint8_t)(x>OLD_MAX-POSITION_OFFSET?OLD_MAX:x+POSITION_OFFSET));
        km_buf_add_byte(out,(uint8_t)(y>OLD_MAX-POSITION_OFFSET?OLD_MAX:y+POSITION_OFFSET));
    }
}
