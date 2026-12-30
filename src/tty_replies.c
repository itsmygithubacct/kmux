/* SPDX-License-Identifier: ISC */
/* Answers from the terminal, following tty-keys.c of tmux 3.8a.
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
#include "colour.h"
#include "tty_internal.h"
#include <string.h>

/* Answers from the terminal, which arrive between the keys. Each function returns REPLY and the
 * size if the answer is complete, PARTIAL if it could become one, or NO. */
enum { NO=-1, REPLY=0, PARTIAL=1, REPLY_MAX=127, CLIPBOARD_MAX=8*1024*1024 };

/* Whether the bytes start with prefix. PARTIAL if they end too early to say. */
int km_tty_match(const char *p, size_t n, const char *prefix) {
    size_t want=strlen(prefix);
    if(memcmp(p,prefix,n<want?n:want)) return NO;
    return n<want?PARTIAL:REPLY;
}
/* The text up to ESC \ and, if bell is set, BEL. text has room for REPLY_MAX+1 bytes. */
static int take_text(const char *p, size_t n, size_t start, bool bell, char *text, size_t *size) {
    for(size_t i=start;i<start+REPLY_MAX;++i) {
        if(i>=n) return PARTIAL;
        bool st=i>start && p[i-1]=='\033' && p[i]=='\\';
        if(st || (bell && p[i]=='\a')) {
            size_t length=i-start-(st?1:0);
            memcpy(text,p+start,length); text[length]=0; *size=i+1; return REPLY;
        }
    }
    return NO;
}
/* "1;22;c": numbers up to a final letter, which has to be the given one. */
static int take_numbers(const char *p, size_t n, size_t start, char final, unsigned char *out, unsigned *count, size_t *size) {
    enum { NUMBERS_MAX=32 };
    unsigned value=0; *count=0;
    for(size_t i=start;i<start+REPLY_MAX+1;++i) {
        if(i>=n) return PARTIAL;
        bool letter=p[i]>='a' && p[i]<='z';
        if(letter && p[i]!=final) return NO;
        if(letter || p[i]==';') {
            if(*count<NUMBERS_MAX) out[(*count)++]=(unsigned char)value;
            value=0;
            if(letter) { *size=i+1; return REPLY; }
        } else if(p[i]>='0' && p[i]<='9') { if(value<100000) value=value*10+(unsigned)(p[i]-'0'); }
        else value=0;
    }
    return NO;
}
static void apply_new_features(KmTty *t) {
    if(!km_tty_apply_features(t)) return;
    km_tty_apply_overrides(t); km_tty_features_changed(t);
}

static int base64_digit(char c) {
    if(c>='A' && c<='Z') return c-'A';
    if(c>='a' && c<='z') return c-'a'+26;
    if(c>='0' && c<='9') return c-'0'+52;
    return c=='+'?62:c=='/'?63:-1;
}
static bool decode_base64(KmBuf *out, const char *p, size_t n) {
    uint32_t bits=0; unsigned digits=0,padding=0;
    for(size_t i=0;i<n;++i) {
        if(p[i]==' ' || (p[i]>='\t' && p[i]<='\r')) continue;
        if(p[i]=='=') { ++padding; continue; }
        int digit=base64_digit(p[i]);
        if(digit<0 || padding) return false;
        bits=bits<<6|(uint32_t)digit;
        /* Every digit but the first of four completes a byte. */
        unsigned at=digits++%4;
        if(at) km_buf_add_byte(out,(uint8_t)(bits>>(6-2*at)));
    }
    return (digits+padding)%4==0 && padding<3;
}
static int clipboard(KmTty *t, const char *p, size_t n, size_t *size) {
    int match=km_tty_match(p,n,"\033]52;");
    if(match) return match;
    size_t i=t->scanned>5?t->scanned:5,end;
    for(;i<n;++i) if(p[i]=='\a' || (i>5 && p[i-1]=='\033' && p[i]=='\\')) break;
    if(i>=n) { t->scanned=n; return n>CLIPBOARD_MAX?NO:PARTIAL; }
    *size=i+1; t->scanned=0;
    end=p[i]=='\a'?i:i-1;
    const char *data=memchr(p+5,';',end-5);
    if(!data || data+1>=p+end) return REPLY;
    char target=data==p+6?p[5]:0; KmBuf bytes={0};
    ++data;
    if(decode_base64(&bytes,data,(size_t)(p+end-data))) {
        t->wait_clipboard=false; km_timer_stop(&t->clipboard_timer);
        if(t->host.clipboard) t->host.clipboard(t->data,target,km_buf_data(&bytes),km_buf_length(&bytes));
    }
    km_buf_free(&bytes); return REPLY;
}
static int synchronized(KmTty *t, const char *p, size_t n, size_t *size) {
    int match=t->have_sync?NO:km_tty_match(p,n,"\033[?2026;");
    if(match) return match;
    if(n==8) return PARTIAL;
    if(p[8]<'0' || p[8]>'4') return NO;
    match=km_tty_match(p+9,n-9,"$y");
    if(match) return match;
    *size=11; t->have_sync=true;
    if(p[8]>='1' && p[8]<='3') { km_tty_enable_features(t,"sync",','); apply_new_features(t); }
    return REPLY;
}
static int attributes(KmTty *t, const char *p, size_t n, size_t *size) {
    static const struct { unsigned char number; const char *feature; } features[]={{4,"sixel"},{21,"margins"},{28,"rectfill"},{52,"clipboard"}};
    unsigned char numbers[32]; unsigned count; int match=t->have_da?NO:km_tty_match(p,n,"\033[?");
    if(match || (match=take_numbers(p,n,3,'c',numbers,&count,size))) return match;
    t->have_da=true;
    if(numbers[0]>=61 && numbers[0]<=65)
        for(unsigned i=1;i<count;++i) for(size_t j=0;j<KM_COUNT(features);++j)
            if(numbers[i]==features[j].number) km_tty_enable_features(t,features[j].feature,',');
    apply_new_features(t); return REPLY;
}
static int secondary_attributes(KmTty *t, const char *p, size_t n, size_t *size) {
    unsigned char numbers[32]; unsigned count; int match=t->have_da2?NO:km_tty_match(p,n,"\033[>");
    if(match || (match=take_numbers(p,n,3,'c',numbers,&count,size))) return match;
    t->have_da2=true;
    if(numbers[0]=='M') km_tty_identify(t,"mintty");
    if(numbers[0]=='T') km_tty_identify(t,"tmux");
    if(numbers[0]=='U') km_tty_identify(t,"rxvt-unicode");
    apply_new_features(t); return REPLY;
}
static int version(KmTty *t, const char *p, size_t n, size_t *size) {
    static const struct { const char *start,*program; } programs[]={{"iTerm2 ","iTerm2"},{"tmux ","tmux"},{"XTerm(","XTerm"},
        {"mintty ","mintty"},{"foot(","foot"},{"WezTerm ","WezTerm"},{"ghostty ","ghostty"},{"Rio ","Rio"},{"kitty(","kitty"}};
    char text[REPLY_MAX+1]; int match=t->have_xda?NO:km_tty_match(p,n,"\033P>|");
    if(match || (match=take_text(p,n,4,false,text,size))) return match;
    t->have_xda=true;
    for(size_t i=0;i<KM_COUNT(programs);++i)
        if(!strncmp(text,programs[i].start,strlen(programs[i].start))) km_tty_identify(t,programs[i].program);
    km_free(t->type); t->type=km_strdup(text);
    apply_new_features(t); return REPLY;
}
/* An answer to OSC 10 or 11. What it does not say stays. */
static int read_colours(const char *p, size_t n, size_t *size, int32_t *fg, int32_t *bg) {
    char text[REPLY_MAX+1]; int first=km_tty_match(p,n,"\033]10;"),match=first==NO?km_tty_match(p,n,"\033]11;"):first;
    if(match || (match=take_text(p,n,5,true,text,size))) return match;
    int32_t c=km_colour_parse_x11(text);
    if(c!=KM_COLOUR_NONE) *(first==REPLY?fg:bg)=c;
    return REPLY;
}
bool km_tty_read_colours(const char *text, int32_t *fg, int32_t *bg) { size_t size; return read_colours(text,strlen(text),&size,fg,bg)==REPLY; }
static int colours(KmTty *t, const char *p, size_t n, size_t *size) {
    int32_t fg=KM_COLOUR_NONE,bg=KM_COLOUR_NONE; int match=read_colours(p,n,size,&fg,&bg);
    if(match!=REPLY || (fg==KM_COLOUR_NONE && bg==KM_COLOUR_NONE)) return match;
    if(fg!=KM_COLOUR_NONE) { t->fg=fg; t->wait_fg=false; } else { t->bg=bg; t->wait_bg=false; }
    if(t->host.colours) t->host.colours(t->data,t->fg,t->bg);
    return REPLY;
}
static int palette(KmTty *t, const char *p, size_t n, size_t *size) {
    char text[REPLY_MAX+1],*rest; int match=km_tty_match(p,n,"\033]4;"); unsigned index=0;
    if(match || (match=take_text(p,n,4,true,text,size))) return match;
    for(rest=text;*rest>='0' && *rest<='9' && index<256;++rest) index=index*10+(unsigned)(*rest-'0');
    if(rest==text || *rest!=';' || index>255) return NO;
    if(t->wait_palette!=UINT32_MAX && !--t->wait_palette) t->wait_palette=UINT32_MAX;
    int32_t c=km_colour_parse_x11(rest+1);
    if(c!=KM_COLOUR_NONE && t->host.palette) t->host.palette(t->data,index,c);
    return REPLY;
}
int km_tty_reply(KmTty *t, const char *p, size_t n, size_t *size) {
    static int (*const replies[])(KmTty *, const char *, size_t, size_t *)=
        {clipboard,synchronized,attributes,secondary_attributes,version,colours,palette,km_tty_images_reply};
    if(p[0]!='\033') return NO;
    for(size_t i=0;i<KM_COUNT(replies);++i) {
        int result=replies[i](t,p,n,size);
        if(result!=NO || t->freed) return result;
    }
    return NO;
}
/* The size in characters or pixels, only if we asked. */
int km_tty_reply_size(KmTty *t, const char *p, size_t n, size_t *size) {
    unsigned values[3]={0},count=0; int match=t->wait_size?km_tty_match(p,n,"\033["):NO;
    if(match) return match;
    for(size_t i=2;i<64;++i) {
        if(i>=n) return PARTIAL;
        if(p[i]>='0' && p[i]<='9') { if(count<3 && values[count]<1000000) values[count]=values[count]*10+(unsigned)(p[i]-'0'); continue; }
        if(p[i]!=';' && p[i]!='t') return NO;
        ++count;
        if(p[i]==';') continue;
        if(count<3 || (values[0]!=8 && values[0]!=4)) return NO;
        *size=i+1;
        /* The client tells us the size in characters, so only the pixels are news. */
        if(values[0]==4) {
            t->wait_size=false;
            if(t->host.size && t->cols && t->rows) t->host.size(t->data,values[2]/t->cols,values[1]/t->rows);
        }
        return REPLY;
    }
    return NO;
}
