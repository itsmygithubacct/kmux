/* SPDX-License-Identifier: ISC */
/* Keys and mouse from the terminal, following tty-keys.c of tmux 3.8a.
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
#define _GNU_SOURCE
#include "tty_internal.h"
#include "utf8.h"
#include <stdio.h>
#include <string.h>

/* Keys, mouse and pasted text. Bytes wait in t->in until they make a whole key. What could be the
 * start of a longer sequence waits for the escape time, then counts as what it is. */

enum { NO=-1, FOUND=0, PARTIAL=1, IGNORED=2, SEQUENCE_MAX=64, QUERY_DELAY_MS=500 };
#define CTRL KM_KEY_CTRL
#define SHIFT KM_KEY_SHIFT
#define META (KM_KEY_META|KM_KEY_IMPLIED_META) /* the sequence includes it */

/* Sequences that all terminals are taken to use. */
static const struct { const char *sequence; KmKey key; } fixed_keys[]={
    {"\033O[",'\033'}, /* Escape in application mode */
    {"\033Oo",KM_KEY_KP_SLASH|KM_KEY_KEYPAD},{"\033Oj",KM_KEY_KP_STAR|KM_KEY_KEYPAD},{"\033Om",KM_KEY_KP_MINUS|KM_KEY_KEYPAD},
    {"\033Ow",KM_KEY_KP_SEVEN|KM_KEY_KEYPAD},{"\033Ox",KM_KEY_KP_EIGHT|KM_KEY_KEYPAD},{"\033Oy",KM_KEY_KP_NINE|KM_KEY_KEYPAD},
    {"\033Ok",KM_KEY_KP_PLUS|KM_KEY_KEYPAD},{"\033Ot",KM_KEY_KP_FOUR|KM_KEY_KEYPAD},{"\033Ou",KM_KEY_KP_FIVE|KM_KEY_KEYPAD},
    {"\033Ov",KM_KEY_KP_SIX|KM_KEY_KEYPAD},{"\033Oq",KM_KEY_KP_ONE|KM_KEY_KEYPAD},{"\033Or",KM_KEY_KP_TWO|KM_KEY_KEYPAD},
    {"\033Os",KM_KEY_KP_THREE|KM_KEY_KEYPAD},{"\033OM",KM_KEY_KP_ENTER|KM_KEY_KEYPAD},{"\033Op",KM_KEY_KP_ZERO|KM_KEY_KEYPAD},
    {"\033On",KM_KEY_KP_PERIOD|KM_KEY_KEYPAD},
    {"\033OA",KM_KEY_UP|KM_KEY_CURSOR},{"\033OB",KM_KEY_DOWN|KM_KEY_CURSOR},{"\033OC",KM_KEY_RIGHT|KM_KEY_CURSOR},{"\033OD",KM_KEY_LEFT|KM_KEY_CURSOR},
    {"\033[A",KM_KEY_UP|KM_KEY_CURSOR},{"\033[B",KM_KEY_DOWN|KM_KEY_CURSOR},{"\033[C",KM_KEY_RIGHT|KM_KEY_CURSOR},{"\033[D",KM_KEY_LEFT|KM_KEY_CURSOR},
    /* Escape and then an arrow has to stay that, and not become the xterm form of M-Up. */
    {"\033\033OA",KM_KEY_UP|KM_KEY_CURSOR|KM_KEY_META},{"\033\033OB",KM_KEY_DOWN|KM_KEY_CURSOR|KM_KEY_META},
    {"\033\033OC",KM_KEY_RIGHT|KM_KEY_CURSOR|KM_KEY_META},{"\033\033OD",KM_KEY_LEFT|KM_KEY_CURSOR|KM_KEY_META},
    {"\033\033[A",KM_KEY_UP|KM_KEY_CURSOR|KM_KEY_META},{"\033\033[B",KM_KEY_DOWN|KM_KEY_CURSOR|KM_KEY_META},
    {"\033\033[C",KM_KEY_RIGHT|KM_KEY_CURSOR|KM_KEY_META},{"\033\033[D",KM_KEY_LEFT|KM_KEY_CURSOR|KM_KEY_META},
    {"\033OH",KM_KEY_HOME},{"\033OF",KM_KEY_END},{"\033\033OH",KM_KEY_HOME|META},{"\033\033OF",KM_KEY_END|META},
    {"\033[H",KM_KEY_HOME},{"\033[F",KM_KEY_END},{"\033\033[H",KM_KEY_HOME|META},{"\033\033[F",KM_KEY_END|META},
    /* rxvt arrows */
    {"\033Oa",KM_KEY_UP|CTRL},{"\033Ob",KM_KEY_DOWN|CTRL},{"\033Oc",KM_KEY_RIGHT|CTRL},{"\033Od",KM_KEY_LEFT|CTRL},
    {"\033[a",KM_KEY_UP|SHIFT},{"\033[b",KM_KEY_DOWN|SHIFT},{"\033[c",KM_KEY_RIGHT|SHIFT},{"\033[d",KM_KEY_LEFT|SHIFT},
    {"\033[I",KM_KEY_FOCUS_IN},{"\033[O",KM_KEY_FOCUS_OUT},
    {"\033[200~",KM_KEY_PASTE_START|KM_KEY_IMPLIED_META},{"\033[201~",KM_KEY_PASTE_END|KM_KEY_IMPLIED_META},
    {"\033[1;5Z",'\t'|CTRL|SHIFT},
    {"\033[?997;1n",KM_KEY_REPORT_DARK},{"\033[?997;2n",KM_KEY_REPORT_LIGHT},
};
/* The number of each function key in rxvt sequences such as ESC [ 11 ~. */
static const uint8_t function_numbers[12]={11,12,13,14,15,17,18,19,20,21,23,24};
static const uint8_t shifted_numbers[10]={23,24,25,26,28,29,31,32,33,34};
/* xterm keys with modifiers. The parameter goes where the underscore is. */
static const struct { const char *sequence; KmKey key; } modified_keys[]={
    {"\033[1;_P",KM_KEY_F1},{"\033O1;_P",KM_KEY_F1},{"\033O_P",KM_KEY_F1},{"\033[1;_Q",KM_KEY_F2},{"\033O1;_Q",KM_KEY_F2},{"\033O_Q",KM_KEY_F2},
    {"\033[1;_R",KM_KEY_F3},{"\033O1;_R",KM_KEY_F3},{"\033O_R",KM_KEY_F3},{"\033[1;_S",KM_KEY_F4},{"\033O1;_S",KM_KEY_F4},{"\033O_S",KM_KEY_F4},
    {"\033[15;_~",KM_KEY_F5},{"\033[17;_~",KM_KEY_F6},{"\033[18;_~",KM_KEY_F7},{"\033[19;_~",KM_KEY_F8},{"\033[20;_~",KM_KEY_F9},
    {"\033[21;_~",KM_KEY_F10},{"\033[23;_~",KM_KEY_F11},{"\033[24;_~",KM_KEY_F12},
    {"\033[1;_A",KM_KEY_UP},{"\033[1;_B",KM_KEY_DOWN},{"\033[1;_C",KM_KEY_RIGHT},{"\033[1;_D",KM_KEY_LEFT},{"\033[1;_H",KM_KEY_HOME},
    {"\033[1;_F",KM_KEY_END},{"\033[5;_~",KM_KEY_PPAGE},{"\033[6;_~",KM_KEY_NPAGE},{"\033[2;_~",KM_KEY_IC},{"\033[3;_~",KM_KEY_DC},
};
static const KmKey modifiers[]={0,0,SHIFT,META,SHIFT|META,CTRL,SHIFT|CTRL,META|CTRL,SHIFT|META|CTRL,META};
/* What terminfo calls the keys. kf1 to kf63 are done by number. */
static const struct { KmTtyCode code; KmKey key,flags; } named_keys[]={
    {KM_TTYC_KICH1,KM_KEY_IC,0},{KM_TTYC_KDCH1,KM_KEY_DC,0},{KM_TTYC_KHOME,KM_KEY_HOME,0},
    {KM_TTYC_KEND,KM_KEY_END,0},{KM_TTYC_KNP,KM_KEY_NPAGE,0},{KM_TTYC_KPP,KM_KEY_PPAGE,0},
    {KM_TTYC_KCBT,KM_KEY_BTAB,0},{KM_TTYC_KCUU1,KM_KEY_UP,KM_KEY_CURSOR},
    {KM_TTYC_KCUD1,KM_KEY_DOWN,KM_KEY_CURSOR},{KM_TTYC_KCUB1,KM_KEY_LEFT,KM_KEY_CURSOR},
    {KM_TTYC_KCUF1,KM_KEY_RIGHT,KM_KEY_CURSOR},{KM_TTYC_KDC2,KM_KEY_DC,SHIFT},{KM_TTYC_KDC3,KM_KEY_DC,META},
    {KM_TTYC_KDC4,KM_KEY_DC,SHIFT|META},{KM_TTYC_KDC5,KM_KEY_DC,CTRL},{KM_TTYC_KDC6,KM_KEY_DC,SHIFT|CTRL},
    {KM_TTYC_KDC7,KM_KEY_DC,META|CTRL},{KM_TTYC_KIND,KM_KEY_DOWN,SHIFT},{KM_TTYC_KDN2,KM_KEY_DOWN,SHIFT},
    {KM_TTYC_KDN3,KM_KEY_DOWN,META},{KM_TTYC_KDN4,KM_KEY_DOWN,SHIFT|META},{KM_TTYC_KDN5,KM_KEY_DOWN,CTRL},
    {KM_TTYC_KDN6,KM_KEY_DOWN,SHIFT|CTRL},{KM_TTYC_KDN7,KM_KEY_DOWN,META|CTRL},{KM_TTYC_KEND2,KM_KEY_END,SHIFT},
    {KM_TTYC_KEND3,KM_KEY_END,META},{KM_TTYC_KEND4,KM_KEY_END,SHIFT|META},{KM_TTYC_KEND5,KM_KEY_END,CTRL},
    {KM_TTYC_KEND6,KM_KEY_END,SHIFT|CTRL},{KM_TTYC_KEND7,KM_KEY_END,META|CTRL},{KM_TTYC_KHOM2,KM_KEY_HOME,SHIFT},
    {KM_TTYC_KHOM3,KM_KEY_HOME,META},{KM_TTYC_KHOM4,KM_KEY_HOME,SHIFT|META},{KM_TTYC_KHOM5,KM_KEY_HOME,CTRL},
    {KM_TTYC_KHOM6,KM_KEY_HOME,SHIFT|CTRL},{KM_TTYC_KHOM7,KM_KEY_HOME,META|CTRL},{KM_TTYC_KIC2,KM_KEY_IC,SHIFT},
    {KM_TTYC_KIC3,KM_KEY_IC,META},{KM_TTYC_KIC4,KM_KEY_IC,SHIFT|META},{KM_TTYC_KIC5,KM_KEY_IC,CTRL},
    {KM_TTYC_KIC6,KM_KEY_IC,SHIFT|CTRL},{KM_TTYC_KIC7,KM_KEY_IC,META|CTRL},{KM_TTYC_KLFT2,KM_KEY_LEFT,SHIFT},
    {KM_TTYC_KLFT3,KM_KEY_LEFT,META},{KM_TTYC_KLFT4,KM_KEY_LEFT,SHIFT|META},{KM_TTYC_KLFT5,KM_KEY_LEFT,CTRL},
    {KM_TTYC_KLFT6,KM_KEY_LEFT,SHIFT|CTRL},{KM_TTYC_KLFT7,KM_KEY_LEFT,META|CTRL},
    {KM_TTYC_KNXT2,KM_KEY_NPAGE,SHIFT},{KM_TTYC_KNXT3,KM_KEY_NPAGE,META},{KM_TTYC_KNXT4,KM_KEY_NPAGE,SHIFT|META},
    {KM_TTYC_KNXT5,KM_KEY_NPAGE,CTRL},{KM_TTYC_KNXT6,KM_KEY_NPAGE,SHIFT|CTRL},
    {KM_TTYC_KNXT7,KM_KEY_NPAGE,META|CTRL},{KM_TTYC_KPRV2,KM_KEY_PPAGE,SHIFT},{KM_TTYC_KPRV3,KM_KEY_PPAGE,META},
    {KM_TTYC_KPRV4,KM_KEY_PPAGE,SHIFT|META},{KM_TTYC_KPRV5,KM_KEY_PPAGE,CTRL},
    {KM_TTYC_KPRV6,KM_KEY_PPAGE,SHIFT|CTRL},{KM_TTYC_KPRV7,KM_KEY_PPAGE,META|CTRL},
    {KM_TTYC_KRIT2,KM_KEY_RIGHT,SHIFT},{KM_TTYC_KRIT3,KM_KEY_RIGHT,META},{KM_TTYC_KRIT4,KM_KEY_RIGHT,SHIFT|META},
    {KM_TTYC_KRIT5,KM_KEY_RIGHT,CTRL},{KM_TTYC_KRIT6,KM_KEY_RIGHT,SHIFT|CTRL},
    {KM_TTYC_KRIT7,KM_KEY_RIGHT,META|CTRL},{KM_TTYC_KRI,KM_KEY_UP,SHIFT},{KM_TTYC_KUP2,KM_KEY_UP,SHIFT},
    {KM_TTYC_KUP3,KM_KEY_UP,META},{KM_TTYC_KUP4,KM_KEY_UP,SHIFT|META},{KM_TTYC_KUP5,KM_KEY_UP,CTRL},
    {KM_TTYC_KUP6,KM_KEY_UP,SHIFT|CTRL},{KM_TTYC_KUP7,KM_KEY_UP,META|CTRL},
};

/* The key table: sorted sequences. It behaves like tmux's tree of characters. */

typedef struct { bool found,known,longer; size_t size,index; KmKey key; } Match;
/* Follows the bytes as far as they go. found: every byte so far is the start of some sequence, and
 * either the bytes or the sequences ended here. index is where a new entry would go. */
static Match find_key(const KmTty *t, const char *p, size_t n) {
    size_t low=0,high=t->key_count; Match m={0};
    for(size_t i=0;i<n;++i) {
        while(low<high && (t->keys[low].length<=i || (uint8_t)t->keys[low].sequence[i]<(uint8_t)p[i])) ++low;
        size_t end=low;
        while(end<high && t->keys[end].length>i && t->keys[end].sequence[i]==p[i]) ++end;
        m.index=low;
        if(low==end) return m;
        high=end; m.known=t->keys[low].length==i+1; m.longer=high-low>1 || !m.known;
        if(i+1==n || !m.longer) { m.found=true; m.size=i+1; m.key=m.known?t->keys[low].key:KM_KEY_UNKNOWN; return m; }
    }
    return m;
}
static void add_key(KmTty *t, const char *sequence, KmKey key) {
    size_t n=strlen(sequence); Match m=find_key(t,sequence,n);
    if(!n || n>SEQUENCE_MAX) return;
    /* As in tmux, a sequence that begins with a complete other one takes its place. */
    if(m.found && m.known) { t->keys[m.index].key=key; return; }
    if(!(t->key_count&(t->key_count-1))) t->keys=km_realloc(t->keys,t->key_count?t->key_count*2:1,sizeof(*t->keys));
    memmove(t->keys+m.index+1,t->keys+m.index,(t->key_count-m.index)*sizeof(*t->keys));
    t->keys[m.index]=(KmTtyKey){km_strdup(sequence),n,key}; ++t->key_count;
}
static void free_keys(KmTty *t) {
    for(size_t i=0;i<t->key_count;++i) km_free(t->keys[i].sequence);
    km_free(t->keys); t->keys=NULL; t->key_count=0;
}
static void add_function_keys(KmTty *t) {
    char s[16];
    for(int i=0;i<12;++i) {
        KmKey key=KM_KEY_F1+(KmKey)i; int n=function_numbers[i];
        if(i<10) { snprintf(s,sizeof(s),"\033[%d~",n); add_key(t,s,key); }
        if(i<10) { snprintf(s,sizeof(s),"\033[%d~",shifted_numbers[i]); add_key(t,s,key|SHIFT); }
        else { snprintf(s,sizeof(s),"\033[%d$",n); add_key(t,s,key|SHIFT); }
        snprintf(s,sizeof(s),"\033[%d^",n); add_key(t,s,key|CTRL);
        snprintf(s,sizeof(s),"\033[%d@",n); add_key(t,s,key|CTRL|SHIFT);
    }
}
void km_tty_build_keys(KmTty *t) {
    static const KmKey groups[]={0,SHIFT,CTRL,SHIFT|CTRL,META,META|SHIFT}; /* kf1-12, kf13-24 and so on */
    t->keys_changed=false;
    free_keys(t);
    for(size_t i=0;i<KM_COUNT(modified_keys);++i)
        for(size_t j=2;j<KM_COUNT(modifiers);++j) {
            char s[16]; snprintf(s,sizeof(s),"%s",modified_keys[i].sequence);
            *strchr(s,'_')=(char)('0'+j); add_key(t,s,modified_keys[i].key|modifiers[j]);
        }
    for(size_t i=0;i<KM_COUNT(fixed_keys);++i) add_key(t,fixed_keys[i].sequence,fixed_keys[i].key);
    add_function_keys(t);
    for(int i=0;i<63;++i) {
        char name[16]; snprintf(name,sizeof(name),"kf%d",i+1);
        for(int code=KM_TTYC_KF1;code<=KM_TTYC_KF9;++code)
            if(!strcmp(km_tty_codes[code].name,name)) add_key(t,km_tty_string(t,(KmTtyCode)code),(KM_KEY_F1+(KmKey)(i%12))|groups[i/12]);
    }
    for(size_t i=0;i<KM_COUNT(named_keys);++i) add_key(t,km_tty_string(t,named_keys[i].code),named_keys[i].key|named_keys[i].flags);
    for(size_t i=0;i<t->user_keys.count;++i) add_key(t,t->user_keys.items[i],KM_KEY_USER_BASE+i);
}
void km_tty_user_key(KmTty *t, unsigned index, const char *sequence) {
    if(index>KM_USER_KEYS || (!sequence && index>=t->user_keys.count)) return;
    while(t->user_keys.count<=index) km_strings_add(&t->user_keys,"");
    km_free(t->user_keys.items[index]); t->user_keys.items[index]=km_strdup(sequence?sequence:"");
    t->keys_changed=true;
}

/* A key from the table, or one character. */
static int plain_key(const KmTty *t, const char *p, size_t n, KmKey *key, size_t *size, bool expired) {
    Match m=find_key(t,p,n); uint32_t code;
    if(m.found && m.known) {
        if(m.longer && !expired) return PARTIAL;
        *key=m.key; *size=m.size; return FOUND;
    }
    if(!((uint8_t)*p&0x80)) return NO;
    int used=km_utf8_decode(p,n,&code);
    if(!used) return expired?NO:PARTIAL;
    if(used<0 || code<0xa0) return NO;
    *key=code; *size=(size_t)used; return FOUND;
}
/* A single byte, maybe after an escape. */
static KmKey byte_key(const KmTty *t, const char *p, size_t n, size_t *size) {
    KmKey meta=0,key=(uint8_t)*p; *size=1;
    if(*p=='\033' && n>1) { meta=KM_KEY_META; key=(uint8_t)p[1]; *size=2; }
    if(t->options.erase && key==t->options.erase) return KM_KEY_BACKSPACE|meta;
    if(!key) return ' '|CTRL|meta;
    if(key>=0x80) return KM_KEY_BYTE(key)|meta;
    if(key<' ' && key!='\t' && key!='\r' && key!='\033') {
        key|=0x40;
        if(key>='A' && key<='Z') key|=0x20;
        key|=CTRL;
    }
    return key|meta;
}

/* Kitty's numbers for keys that have no character, from 57344. Only the keypad is of use to us. */
static KmKey kitty_key(unsigned number) {
    static const uint32_t keypad[]={KM_KEY_KP_ZERO,KM_KEY_KP_ONE,KM_KEY_KP_TWO,KM_KEY_KP_THREE,KM_KEY_KP_FOUR,KM_KEY_KP_FIVE,KM_KEY_KP_SIX,
        KM_KEY_KP_SEVEN,KM_KEY_KP_EIGHT,KM_KEY_KP_NINE,KM_KEY_KP_PERIOD,KM_KEY_KP_SLASH,KM_KEY_KP_STAR,KM_KEY_KP_MINUS,KM_KEY_KP_PLUS,
        KM_KEY_KP_ENTER,'=',',',KM_KEY_LEFT,KM_KEY_RIGHT,KM_KEY_UP,KM_KEY_DOWN,KM_KEY_PPAGE,KM_KEY_NPAGE,KM_KEY_HOME,KM_KEY_END,KM_KEY_IC,KM_KEY_DC};
    if(number<57399 || number>=57399+KM_COUNT(keypad)) return KM_KEY_UNKNOWN;
    KmKey key=keypad[number-57399];
    if(key>=KM_KEY_KP_SLASH && key<=KM_KEY_KP_PERIOD) return key|KM_KEY_KEYPAD;
    return key>=KM_KEY_UP && key<=KM_KEY_RIGHT?key|KM_KEY_CURSOR:key;
}
/* ESC [ 27 ; modifiers ; number ~ and ESC [ number ; modifiers u, which Kitty sends as well. */
static int extended_key(const KmTty *t, const char *p, size_t n, KmKey *key, size_t *size) {
    enum { LOCKS=64|128, VALUE_MAX=0x110000 };
    unsigned v[3]={0},count=0; bool digits=false; size_t end; int match=km_tty_match(p,n,"\033[");
    if(match) return match;
    for(end=2;end<n && end<SEQUENCE_MAX;++end) {
        if(p[end]>='0' && p[end]<='9') { digits=true; if(count<3 && v[count]<VALUE_MAX) v[count]=v[count]*10+(unsigned)(p[end]-'0'); }
        else if(p[end]==';' && digits) { ++count; digits=false; }
        else break;
    }
    if(end==n) return PARTIAL;
    if(end==SEQUENCE_MAX) return NO;
    if(digits) ++count;
    char final=p[end]; *size=end+1;
    unsigned number,mods;
    if(final=='~' && count>=3 && v[0]==27) { mods=v[1]; number=v[2]; }
    else if(final=='u' && count>=1) { number=v[0]; mods=count>1?v[1]:1; }
    else {
        /* Kitty adds Caps Lock and Num Lock to other keys too. Look the key up without them. */
        if(count!=2 || !v[1] || !strchr("ABCDFHPQRS~",final) || !((v[1]-1)&LOCKS)) return NO;
        char s[SEQUENCE_MAX]; int length; mods=((v[1]-1)&~(unsigned)LOCKS)+1;
        if(mods>1) length=snprintf(s,sizeof(s),"\033[%u;%u%c",v[0],mods,final);
        else if(final=='~') length=snprintf(s,sizeof(s),"\033[%u~",v[0]);
        else length=snprintf(s,sizeof(s),"\033%c%c",final>='P'?'O':'[',final);
        Match m=find_key(t,s,(size_t)length);
        if(!m.found || !m.known) return NO;
        *key=m.key; return FOUND;
    }
    KmKey k=number;
    if(t->options.erase && number==t->options.erase) k=KM_KEY_BACKSPACE;
    else if(number>=57344 && number<63744) { if((k=kitty_key(number))==KM_KEY_UNKNOWN) { *key=k; return FOUND; } }
    else if(number>0x10ffff || (number>=0x80 && number<0xa0) || (number>=0xd800 && number<0xe000)) return NO;
    if(mods) --mods;
    if(mods&1) k|=SHIFT;
    if(mods&(2|8|32)) k|=META;
    if(mods&4) k|=CTRL;
    KmKey only=k&KM_KEY_CODE;
    if(only=='\t' && k&SHIFT) k=KM_KEY_BTAB|(k&~(KM_KEY_CODE|SHIFT));
    /* Shift alone is part of the character: some terminals send S-A and some A. */
    if(((only>' ' && only<0x7f) || km_key_is_unicode(only)) && (k&KM_KEY_MODIFIERS)==SHIFT) k&=~SHIFT;
    *key=k; return FOUND;
}

/* ESC [ M and three bytes, or ESC [ < button ; x ; y and M or m. */
static int mouse(KmTty *t, const char *p, size_t n, KmMouse *m, size_t *size) {
    unsigned v[3]={0}; int match=km_tty_match(p,n,"\033["); size_t i=3; char final=0;
    if(match) return match;
    if(n<3) return PARTIAL;
    if(p[2]=='M') {
        if(n<6) return PARTIAL;
        *size=6;
        for(int j=0;j<3;++j) { if((uint8_t)p[3+j]<32) return IGNORED; v[j]=(uint8_t)p[3+j]-32u; }
    } else if(p[2]=='<') {
        for(int j=0;j<3;++i) {
            if(i>=n) return PARTIAL;
            if(i>=SEQUENCE_MAX) return NO;
            if(p[i]>='0' && p[i]<='9') { if(v[j]<100000) v[j]=v[j]*10+(unsigned)(p[i]-'0'); continue; }
            if(j<2?p[i]!=';':p[i]!='M' && p[i]!='m') return NO;
            final=p[i]; ++j;
        }
        *size=i;
        /* PuTTY sends releases for the wheel. */
        if(final=='m' && (v[0]&195)>=64 && (v[0]&195)<=65) return IGNORED;
    } else return NO;
    if(v[1]<1 || v[2]<1) return IGNORED;
    *m=(KmMouse){.valid=true,.x=v[1]-1,.y=v[2]-1,.button=v[0],.last_x=t->last_x,.last_y=t->last_y,.last_button=t->last_button,
                 .release=final=='m',.sgr=p[2]=='<'};
    t->last_x=m->x; t->last_y=m->y; t->last_button=m->release?3:m->button;
    return FOUND;
}

/* The loop that takes keys from the buffer. */

static bool waits_for_answer(const KmTty *t) {
    return t->wait_fg || t->wait_bg || t->wait_size || t->wait_clipboard || t->wait_palette!=UINT32_MAX ||
        !t->have_da || !t->have_da2 || !t->have_xda || !t->have_sync;
}
static void process(KmTty *t);
static void key_timeout(void *data) { process(data); }
/* Waits for more bytes. True if there was time enough already. */
static bool wait_expired(KmTty *t, const char *p, size_t n) {
    if(t->waiting && !km_timer_running(&t->key_timer)) return true;
    bool clipboard=km_tty_match(p,n,"\033]52;")==FOUND; /* long, and may take a while to arrive */
    if(t->waiting && !clipboard) return false;
    unsigned delay=t->options.escape_time_ms?t->options.escape_time_ms:1;
    if(delay<QUERY_DELAY_MS && (waits_for_answer(t) || clipboard || t->pasting)) delay=QUERY_DELAY_MS;
    km_timer_start(&t->key_timer,delay,key_timeout,t); t->waiting=true;
    return false;
}
static void done_waiting(KmTty *t) { km_timer_stop(&t->key_timer); t->waiting=false; }
static void consume(KmTty *t, size_t n) { if(n<=km_buf_length(&t->in)) km_buf_consume(&t->in,n); else km_buf_clear(&t->in); }

/* On a terminal without bracketed paste, keys that arrive faster than anyone types are a paste. */
static bool is_assumed_paste(KmTty *t, KmKey key) {
    uint64_t now=km_now_ms(),before=t->last_key_ms; KmKey code=key&KM_KEY_CODE;
    if(km_key_is_mouse(key) || code==KM_KEY_FOCUS_IN || code==KM_KEY_FOCUS_OUT) return false;
    t->last_key_ms=now;
    if(!t->options.assume_paste_ms || !t->host.paste || km_tty_has(t,KM_TTYC_ENBP)) return false;
    bool fast=now-before<t->options.assume_paste_ms,was=t->assume_paste;
    t->assume_paste=fast; return fast && was;
}
static void send_key(KmTty *t, KmKey key, const KmMouse *m, const char *p, size_t n) {
    KmKey code=key&KM_KEY_CODE;
    if(code==KM_KEY_UNKNOWN) return;
    if(code==KM_KEY_REPORT_DARK || code==KM_KEY_REPORT_LIGHT) { if(t->host.theme) t->host.theme(t->data,code==KM_KEY_REPORT_DARK); return; }
    if(code==KM_KEY_PASTE_START) t->pasting=true;
    if(code==KM_KEY_PASTE_END) t->pasting=false;
    if(is_assumed_paste(t,key)) t->host.paste(t->data,p,n);
    else if(t->host.key) t->host.key(t->data,key,m);
}
/* Between the paste marks. False if more is needed. */
static bool take_paste(KmTty *t, const char *p, size_t n) {
    static const char end[]="\033[201~"; const size_t length=sizeof(end)-1;
    const char *found=memmem(p,n,end,length); size_t size=found?(size_t)(found-p):n;
    if(found==p) { done_waiting(t); send_key(t,KM_KEY_PASTE_END|KM_KEY_IMPLIED_META,NULL,p,length); consume(t,length); return true; }
    if(!found) {
        size_t held=n<length?n:length-1; /* maybe the start of the mark */
        while(held && memcmp(p+n-held,end,held)) --held;
        size-=held;
        if(!size) { if(!wait_expired(t,p,n)) return false; size=n; }
    }
    done_waiting(t); t->host.paste(t->data,p,size); consume(t,size); return true;
}
/* One key or answer from the start of the buffer. False if there is nothing complete. */
static bool take_one(KmTty *t) {
    const char *p=(const char *)km_buf_data(&t->in); size_t n=km_buf_length(&t->in),size=0;
    KmKey key=KM_KEY_UNKNOWN; KmMouse m={0}; int result; bool expired=false;
    if(!n) return false;
    if(t->pasting && t->host.paste) return take_paste(t,p,n);
    if(t->waiting && !km_timer_running(&t->key_timer)) expired=true;
    result=expired?NO:km_tty_reply(t,p,n,&size);
    if(t->freed) return false;
    if(result==FOUND) { done_waiting(t); consume(t,size); return true; }
    if(result==NO && !expired) {
        result=mouse(t,p,n,&m,&size);
        if(result==IGNORED) { consume(t,size); return true; }
        if(result==FOUND) key=KM_KEY_MOUSE;
        if(result==NO) result=extended_key(t,p,n,&key,&size);
        if(result==NO) {
            result=km_tty_reply_size(t,p,n,&size);
            if(result==FOUND) { done_waiting(t); consume(t,size); return true; }
        }
    }
    if(result==PARTIAL) { if(!wait_expired(t,p,n)) return false; expired=true; result=NO; }
    if(result==NO) result=plain_key(t,p,n,&key,&size,expired);
    if(result==NO && *p=='\033' && n>1) {
        result=plain_key(t,p+1,n-1,&key,&size,expired);
        if(result==FOUND) {
            /* The escape of a sequence that means Meta by itself is a key of its own. */
            if(key&KM_KEY_IMPLIED_META) { key='\033'; size=1; } else { key|=KM_KEY_META; ++size; }
        }
    }
    if(result==PARTIAL && !wait_expired(t,p,n)) return false;
    if(result!=FOUND) key=byte_key(t,p,n,&size);
    done_waiting(t);
    send_key(t,key,m.valid?&m:NULL,p,size);
    consume(t,size); return true;
}
static void process(KmTty *t) {
    km_tty_enter(t);
    if(t->keys_changed) km_tty_build_keys(t);
    while(!t->freed && take_one(t)) {}
    km_tty_leave(t);
}
void km_tty_input(KmTty *t, const void *p, size_t n) {
    if(!n) return;
    km_buf_add(&t->in,p,n); process(t);
}
void km_tty_stop_input(KmTty *t) {
    done_waiting(t); km_buf_clear(&t->in);
    t->pasting=t->assume_paste=false; t->scanned=0;
}
void km_tty_free_input(KmTty *t) {
    km_timer_stop(&t->key_timer); free_keys(t); km_strings_free(&t->user_keys); km_buf_free(&t->in);
}
