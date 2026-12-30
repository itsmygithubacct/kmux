/* SPDX-License-Identifier: ISC */
/* Attributes and colours, following tty_attributes() and its helpers in tty.c of tmux 3.8a.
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
#include "utf8.h"
#include <string.h>

/* Attributes and colours: first what the terminal can show at all, then how to get there
 * from what it has now. */

static bool is_default(int32_t c) { return c==KM_COLOUR_DEFAULT || c==KM_COLOUR_TERMINAL; }
static bool is_bright(int32_t c) { return c>=90 && c<=97; }
static bool blank_text(const KmCell *c) { return c->size==1 && c->text[0]==' '; }

/* The text as this terminal can show it, always one or two columns of printable bytes. */
static void resolve_text(const KmTty *t, KmCell *c) {
    static const KmCell blank={.text={' '},.size=1,.width=1};
    int letter=-1; const char *text;
    if(c->size>KM_CELL_BYTES) c->size=KM_CELL_BYTES;
    if(c->width>2) c->width=2;
    bool bad=!c->size || !c->width || c->flags&(KM_CELL_TAB|KM_CELL_PADDING);
    for(unsigned i=0;i<c->size && !bad;) {
        uint32_t code=(uint8_t)c->text[i]; int n=1;
        if(code>=0x80) n=km_utf8_decode(c->text+i,c->size-i,&code);
        /* C0, DEL and C1 would act instead of being shown. */
        bad=n<1 || code<' ' || (code>=0x7f && code<0xa0);
        i+=n<1?1:(unsigned)n;
    }
    if(bad) {
        /* Something that cannot be shown keeps its colours, not its letter. */
        memcpy(c->text,blank.text,sizeof(c->text)); c->size=1; c->width=1; c->attr&=(uint16_t)~KM_ATTR_CHARSET;
        return;
    }
    if(c->attr&KM_ATTR_CHARSET && c->size==1) letter=(uint8_t)c->text[0];
    c->attr&=(uint16_t)~KM_ATTR_CHARSET;
    if(letter<0) {
        if((c->size==1 && !(c->text[0]&0x80)) || t->utf8) return;
        letter=km_acs_letter(c->text,c->size);
        if(letter<0) {
            c->size=c->width=1; c->text[0]='_'; return; /* one for each column, see tty_draw.c */
        }
    }
    c->width=1;
    if(!km_tty_acs_needed(t)) {
        if((text=km_acs_utf8((uint8_t)letter))) { c->size=(uint8_t)strlen(text); memcpy(c->text,text,c->size); }
        else { c->size=1; c->text[0]=letter<128?(char)letter:' '; }
        return;
    }
    c->size=1;
    if(letter<128 && t->acs[letter]) c->text[0]=t->acs[letter];
    else c->text[0]=letter<128?(char)letter:' ';
    if(km_tty_has(t,KM_TTYC_ACSC)) c->attr|=KM_ATTR_CHARSET;
}

/* One colour reduced to what there is: RGB, 256, 16 or 8 colours. */
static int32_t resolve_colour(const KmTty *t, int32_t c, int colours) {
    if(is_default(c) || c<0) return KM_COLOUR_DEFAULT;
    if(c&KM_COLOUR_RGB) {
        if(t->rgb) return KM_COLOUR_RGB|(c&0xffffff);
        c=km_colour_find_rgb((uint8_t)(c>>16),(uint8_t)(c>>8),(uint8_t)c);
    }
    if(c&KM_COLOUR_256) {
        if(colours>=256) return KM_COLOUR_256|(c&0xff);
        c=km_colour_256_to_16(c)&0xf;
        return c&8?(colours>=16?90:0)+(c&7):c;
    }
    if(c<8 || is_bright(c)) return c;
    return KM_COLOUR_DEFAULT; /* there is no such colour */
}
static void resolve_foreground(const KmTty *t, KmCell *c, int colours) {
    bool reduced=c->fg>=0 && !is_default(c->fg) && c->fg&(KM_COLOUR_256|KM_COLOUR_RGB) && colours<16;
    int32_t before=c->fg;
    c->fg=resolve_colour(t,c->fg,colours);
    if(reduced && !(c->fg&(KM_COLOUR_256|KM_COLOUR_RGB))) {
        /* Black on black and white on white are not much use. tmux looks only at bright colours. */
        int32_t index=before&KM_COLOUR_RGB?km_colour_find_rgb((uint8_t)(before>>16),(uint8_t)(before>>8),(uint8_t)before):before;
        if(km_colour_256_to_16(index)&8) {
            if(c->fg==0 && c->bg==0) c->fg=7;
            else if(c->fg==7 && c->bg==7) c->fg=0;
        }
    } else if(is_bright(c->fg) && colours<16) { c->fg-=90; c->attr|=KM_ATTR_BRIGHT; }
}
static int32_t resolve_underline(const KmTty *t, int32_t c) {
    bool rgb=km_tty_has(t,KM_TTYC_SETULC) || (km_tty_has(t,KM_TTYC_SETAL) && km_tty_has(t,KM_TTYC_RGB));
    if(c<0 || is_default(c)) return KM_COLOUR_DEFAULT;
    if(!km_tty_has(t,KM_TTYC_SETULC1) && !(c&KM_COLOUR_RGB)) c=km_colour_to_rgb(c);
    if(c<0 || (c&KM_COLOUR_RGB && !rgb)) return KM_COLOUR_DEFAULT;
    if(!(c&(KM_COLOUR_RGB|KM_COLOUR_256)) && c>=8 && !is_bright(c)) return KM_COLOUR_DEFAULT;
    return c;
}
/* Attributes that do not go with colours on this terminal. */
static uint16_t without_colour_video(const KmTty *t, uint16_t attr) {
    static const struct { int bit; uint16_t attr; } table[]={{2,KM_ATTR_ALL_UNDERSCORE},{4,KM_ATTR_REVERSE},{8,KM_ATTR_BLINK},
        {16,KM_ATTR_DIM},{32,KM_ATTR_BRIGHT},{64,KM_ATTR_HIDDEN},{256,KM_ATTR_CHARSET},{32768,KM_ATTR_ITALICS}};
    int bits=km_tty_number(t,KM_TTYC_NCV);
    for(size_t i=0;i<KM_COUNT(table);++i) if(bits&table[i].bit) attr&=(uint16_t)~table[i].attr;
    return attr;
}
/* Attributes the terminal has no string for would only make cells look different to us. */
static uint16_t possible(const KmTty *t, uint16_t attr) {
    static const struct { uint16_t attr; KmTtyCode code,other; } table[]={
        {KM_ATTR_BRIGHT,KM_TTYC_BOLD,KM_TTYC_BOLD},{KM_ATTR_DIM,KM_TTYC_DIM,KM_TTYC_DIM},{KM_ATTR_ITALICS,KM_TTYC_SITM,KM_TTYC_SMSO},
        {KM_ATTR_BLINK,KM_TTYC_BLINK,KM_TTYC_BLINK},{KM_ATTR_REVERSE,KM_TTYC_REV,KM_TTYC_SMSO},{KM_ATTR_HIDDEN,KM_TTYC_INVIS,KM_TTYC_INVIS},
        {KM_ATTR_STRIKETHROUGH,KM_TTYC_SMXX,KM_TTYC_SMXX},{KM_ATTR_OVERLINE,KM_TTYC_SMOL,KM_TTYC_SMOL},
        {KM_ATTR_CHARSET,KM_TTYC_SMACS,KM_TTYC_SMACS},{KM_ATTR_UNDERSCORE,KM_TTYC_SMUL,KM_TTYC_SMUL},
        {KM_ATTR_ALL_UNDERSCORE&~KM_ATTR_UNDERSCORE,KM_TTYC_SMULX,KM_TTYC_SMULX}};
    uint16_t out=0,lines=attr&KM_ATTR_ALL_UNDERSCORE;
    /* Only one kind of underline: the first. */
    attr=(uint16_t)((attr&~KM_ATTR_ALL_UNDERSCORE)|(lines&-lines));
    for(size_t i=0;i<KM_COUNT(table);++i)
        if(attr&table[i].attr && (km_tty_has(t,table[i].code) || km_tty_has(t,table[i].other))) out|=attr&table[i].attr;
    return out;
}

void km_tty_resolve(KmTty *t, const KmCell *in, KmCell *out) {
    enum { VISIBLE_ON_BLANK=KM_ATTR_REVERSE|KM_ATTR_ALL_UNDERSCORE|KM_ATTR_STRIKETHROUGH|KM_ATTR_OVERLINE|KM_ATTR_ITALICS|KM_ATTR_BLINK };
    int colours=t->palette_256?256:km_tty_number(t,KM_TTYC_COLORS);
    *out=*in;
    resolve_text(t,out);
    if(!km_tty_has(t,KM_TTYC_SETAB)) {
        /* Without background colours, reverse is better than nothing. */
        if(out->attr&KM_ATTR_REVERSE) { if(out->fg!=7 && !is_default(out->fg)) out->attr&=(uint16_t)~KM_ATTR_REVERSE; }
        else if(out->bg!=0 && !is_default(out->bg)) out->attr|=KM_ATTR_REVERSE;
    }
    resolve_foreground(t,out,colours);
    out->bg=resolve_colour(t,out->bg,colours);
    if(is_bright(out->bg) && colours<16) out->bg-=90;
    if(out->fg!=KM_COLOUR_DEFAULT || out->bg!=KM_COLOUR_DEFAULT) out->attr=without_colour_video(t,out->attr);
    if(!km_tty_has(t,out->fg&KM_COLOUR_RGB?KM_TTYC_SETRGBF:KM_TTYC_SETAF)) out->fg=KM_COLOUR_DEFAULT;
    if(!km_tty_has(t,out->bg&KM_COLOUR_RGB?KM_TTYC_SETRGBB:KM_TTYC_SETAB)) out->bg=KM_COLOUR_DEFAULT;
    out->attr=possible(t,out->attr);
    out->us=out->attr&KM_ATTR_ALL_UNDERSCORE?resolve_underline(t,out->us):KM_COLOUR_DEFAULT;
    if(!km_tty_has(t,KM_TTYC_HLS)) out->link=0;
    if(blank_text(out) && !(out->attr&VISIBLE_ON_BLANK)) {
        out->attr=0;
        if(!out->link) out->fg=KM_COLOUR_DEFAULT;
    }
    out->flags=0;
    /* So that cells can be compared as memory. */
    memset(out->text+out->size,0,sizeof(out->text)-out->size);
}

/* Back to plain text. A link is not an attribute and goes on. */
static void clear_style(KmTty *t) {
    KmCell plain=KM_CELL_DEFAULT; const KmCell *pen=&t->pen;
    if(!t->pen_known || pen->attr || pen->fg!=plain.fg || pen->bg!=plain.bg || pen->us!=plain.us) {
        if(t->pen_known?pen->attr&KM_ATTR_CHARSET:km_tty_acs_needed(t)) km_tty_put(t,KM_TTYC_RMACS);
        km_tty_put(t,KM_TTYC_SGR0);
    }
    plain.link=t->pen_known?pen->link:0; t->pen=plain;
}
void km_tty_reset_pen(KmTty *t) {
    if(!t->pen_known || t->pen.link) km_tty_put_strings(t,KM_TTYC_HLS,"","");
    clear_style(t);
    t->pen.link=0; t->pen_known=true;
}
static void set_colour(KmTty *t, int32_t c, bool background) {
    if(c&KM_COLOUR_RGB)
        km_tty_put_n(t,background?KM_TTYC_SETRGBB:KM_TTYC_SETRGBF,(int[]){c>>16&0xff,c>>8&0xff,c&0xff},3);
    else if(is_bright(c) && t->palette_256) km_buf_printf(t->out,"\033[%dm",background?c+10:c);
    else km_tty_put_1(t,background?KM_TTYC_SETAB:KM_TTYC_SETAF,is_bright(c)?c-90+8:c&0xff);
}
static void set_colours(KmTty *t, const KmCell *c) {
    KmCell *pen=&t->pen; const int32_t none=KM_COLOUR_DEFAULT;
    if((c->fg==none && pen->fg!=none) || (c->bg==none && pen->bg!=none)) {
        /* Only some terminals can go back to one default colour. */
        if(!km_tty_number(t,KM_TTYC_AX)) clear_style(t);
        else {
            if(c->fg==none && pen->fg!=none) { km_buf_add_string(t->out,"\033[39m"); pen->fg=none; }
            if(c->bg==none && pen->bg!=none) { km_buf_add_string(t->out,"\033[49m"); pen->bg=none; }
        }
    }
    if(c->fg!=pen->fg) {
        /* Some terminals keep the brightness of a bright colour. */
        if(is_bright(pen->fg) && !is_bright(c->fg)) clear_style(t);
        set_colour(t,c->fg,false); pen->fg=c->fg;
    }
    if(c->bg!=pen->bg) { set_colour(t,c->bg,true); pen->bg=c->bg; }
    if(c->us!=pen->us) {
        if(c->us==none) km_tty_put(t,KM_TTYC_OL);
        else if(c->us&KM_COLOUR_RGB) km_tty_put_1(t,km_tty_has(t,KM_TTYC_SETULC)?KM_TTYC_SETULC:KM_TTYC_SETAL,c->us&0xffffff);
        else km_tty_put_1(t,KM_TTYC_SETULC1,c->us&KM_COLOUR_256?c->us&0xff:is_bright(c->us)?c->us-90+8:c->us);
        pen->us=c->us;
    }
}
void km_tty_set_pen(KmTty *t, const KmCell *c) {
    static const struct { uint16_t attr; KmTtyCode code; int n; } strings[]={
        {KM_ATTR_BRIGHT,KM_TTYC_BOLD,0},{KM_ATTR_DIM,KM_TTYC_DIM,0},{KM_ATTR_ITALICS,KM_TTYC_SITM,0},{KM_ATTR_UNDERSCORE,KM_TTYC_SMUL,0},
        {KM_ATTR_UNDERSCORE_2,KM_TTYC_SMULX,2},{KM_ATTR_UNDERSCORE_3,KM_TTYC_SMULX,3},{KM_ATTR_UNDERSCORE_4,KM_TTYC_SMULX,4},
        {KM_ATTR_UNDERSCORE_5,KM_TTYC_SMULX,5},{KM_ATTR_BLINK,KM_TTYC_BLINK,0},{KM_ATTR_REVERSE,KM_TTYC_REV,0},
        {KM_ATTR_HIDDEN,KM_TTYC_INVIS,0},{KM_ATTR_STRIKETHROUGH,KM_TTYC_SMXX,0},{KM_ATTR_OVERLINE,KM_TTYC_SMOL,0},{KM_ATTR_CHARSET,KM_TTYC_SMACS,0}};
    KmCell *pen=&t->pen;
    if(!t->pen_known) km_tty_reset_pen(t);
    if(pen->attr==c->attr && pen->fg==c->fg && pen->bg==c->bg && pen->us==c->us && pen->link==c->link) return;
    /* There is no way to turn off just one attribute. */
    if(pen->attr&~c->attr || (c->us!=pen->us && c->us==KM_COLOUR_DEFAULT && !km_tty_has(t,KM_TTYC_OL))) clear_style(t);
    set_colours(t,c);
    /* set_colours() may have reset the attributes as well. */
    uint16_t added=c->attr&(uint16_t)~pen->attr;
    for(size_t i=0;i<KM_COUNT(strings);++i) {
        if(!(added&strings[i].attr)) continue;
        KmTtyCode code=strings[i].code;
        if((code==KM_TTYC_SITM && (t->options.standout_italics || !km_tty_has(t,code))) ||
           (code==KM_TTYC_REV && !km_tty_has(t,code))) code=KM_TTYC_SMSO;
        if(strings[i].n) km_tty_put_1(t,code,strings[i].n); else km_tty_put(t,code);
    }
    pen->attr=c->attr;
    if(pen->link!=c->link) {
        const KmTtyLink *l=c->link?&t->links[c->link-1]:NULL;
        km_tty_put_strings(t,KM_TTYC_HLS,l?l->id:"",l?l->uri:"");
        pen->link=c->link;
    }
}
