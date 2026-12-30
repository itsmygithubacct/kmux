/* SPDX-License-Identifier: ISC */
/* The layout rules are those of format-draw.c in tmux 3.8a:
 *
 * Copyright (c) 2019 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "styled.h"
#include "format.h"
#include "style.h"
#include "utf8.h"
#include <string.h>

size_t km_styled_character(const char *text, unsigned *width, size_t *skip) {
    unsigned char lead=(unsigned char)*text; uint32_t code;
    size_t n=lead>=0xc2 && lead<=0xdf?2:lead>=0xe0 && lead<=0xef?3:lead>=0xf0 && lead<=0xf4?4:0;
    if(!n) { if(skip) *skip=1; return 0; }
    size_t have=0; while(have<n && text[have]) ++have;
    if(skip) *skip=have;
    if(have<n || km_utf8_decode(text,n,&code)!=(int)n) return 0;
    int columns=km_utf8_width(code);
    *width=columns<0?0:(unsigned)columns;
    return n;
}
KmStyledSizes km_styled_fit(unsigned left, unsigned centre, unsigned right, unsigned width) {
    KmStyledSizes s={left,centre,right};
    /* Each on its own, so that the sum of hostile sizes cannot overflow. */
    if(s.left>width) s.left=width;
    if(s.right>width-s.left) s.right=width-s.left;
    if(s.centre>width-s.left-s.right) s.centre=width-s.left-s.right;
    return s;
}

/* Some #s. *shown is how many are drawn. Returns where the text goes on: at the # of a style, or after them. */
static const char *hashes(const char *text, size_t *count, unsigned *shown) {
    size_t n=strspn(text,"#");
    *count=n;
    if(text[n]!='[') { *shown=(unsigned)((n+1)/2); return text+n; }
    *shown=(unsigned)(n/2);
    return text+n-n%2;
}
unsigned km_styled_width(const char *text) {
    unsigned total=0,width; size_t n,skip;
    while(*text) {
        if(*text=='#') {
            text=hashes(text,&n,&width); total+=width;
            if(*text=='#') {
                if(!(text=km_format_skip(text+2,"]"))) return 0;
                ++text;
            }
        } else if((n=km_styled_character(text,&width,&skip))) { total+=width; text+=n; }
        else { if(*text>0x1f && *text<0x7f) ++total; text+=skip; }
    }
    return total;
}
/* The columns from first up to end. Styles stay, also those of what is left out, as long as the text goes on. */
static char *cut(const char *text, unsigned first, unsigned end) {
    KmBuf out={0}; unsigned at=0,width; size_t n,skip;
    while(*text && at<end) {
        if(*text=='#') {
            text=hashes(text,&n,&width);
            unsigned shown=width,limit=end-at;
            if(shown>limit) shown=limit;
            if(at<=first) shown=first-at>=shown?0:shown-(first-at);
            /* They are still escaped, except that a lone # needs no other. */
            if(shown && n==1) km_buf_add_byte(&out,'#');
            else for(unsigned i=0;i<shown*2;++i) km_buf_add_byte(&out,'#');
            at+=width;
            if(*text=='#') {
                const char *close=km_format_skip(text+2,"]");
                if(!close) break;
                km_buf_add(&out,text,(size_t)(close+1-text)); text=close+1;
            }
            continue;
        }
        if(!(n=km_styled_character(text,&width,&skip))) {
            if(*text<=0x1f || *text>=0x7f) { ++text; continue; }
            n=width=1;
        }
        if(at>=first && (end-at)>=width) km_buf_add(&out,text,n);
        at+=width; text+=n;
    }
    return km_buf_take(&out);
}
char *km_styled_trim_left(const char *text, unsigned width) { return cut(text,0,width); }
char *km_styled_trim_right(const char *text, unsigned width) {
    unsigned total=km_styled_width(text);
    return total<=width?km_strdup(text):cut(text,total-width,UINT32_MAX);
}
