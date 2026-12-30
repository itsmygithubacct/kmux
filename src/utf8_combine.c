/* SPDX-License-Identifier: ISC */
/* Which characters join into one cell. The rules and the emoji list are those of tmux.
 *
 * Copyright (c) 2023 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "utf8.h"
#include <string.h>

static bool selector_wide=true;
void km_utf8_set_selector_wide(bool on) { selector_wide=on; }

/* Emoji that take a skin tone. */
static const struct { uint32_t first,last; } toned[]={
    {0x1F44B,0x1F450}, {0x1F466,0x1F469}, {0x1F46E,0x1F46E}, {0x1F470,0x1F478}, {0x1F47C,0x1F47C},
    {0x1F481,0x1F483}, {0x1F485,0x1F487}, {0x1F4AA,0x1F4AA}, {0x1F575,0x1F575}, {0x1F57A,0x1F57A},
    {0x1F590,0x1F590}, {0x1F595,0x1F596}, {0x1F645,0x1F647}, {0x1F64B,0x1F64F}, {0x1F6B4,0x1F6B6},
    {0x1F926,0x1F926}, {0x1F937,0x1F939}, {0x1F93D,0x1F93E}, {0x1F9B5,0x1F9B6}, {0x1F9B8,0x1F9B9},
    {0x1F9CD,0x1F9CF}, {0x1F9D1,0x1F9DF},
};
static bool takes_tone(uint32_t c) {
    for(size_t i=0;i<KM_COUNT(toned);++i) if(c>=toned[i].first && c<=toned[i].last) return true;
    return false;
}
static bool is_tone(uint32_t c) { return c>=0x1F3FB && c<=0x1F3FF; }
static bool is_regional(uint32_t c) { return c>=0x1F1E6 && c<=0x1F1FF; }
static unsigned regional_count(const KmCell *cell) {
    unsigned n=0; uint32_t c;
    for(unsigned i=0;i+4<=cell->size;++i)
        if(km_utf8_decode(cell->text+i,4,&c)==4 && is_regional(c)) ++n;
    return n;
}

/* Korean syllables are written as a leading consonant, a vowel and a final consonant. */
enum { NOT_JAMO, LEADING, VOWEL, FINAL };
static int jamo(uint32_t c) {
    if((c>=0x1100 && c<=0x115F) || (c>=0xA960 && c<=0xA97C)) return LEADING;
    if((c>=0x1160 && c<=0x11A7) || (c>=0xD7B0 && c<=0xD7C6)) return VOWEL;
    if((c>=0x11A8 && c<=0x11FF) || (c>=0xD7CB && c<=0xD7FB)) return FINAL;
    return NOT_JAMO;
}
/* The code point in the last three bytes, 0 if there is none of that length. */
static uint32_t last_of_three(const KmCell *cell) {
    uint32_t c;
    return cell->size>=3 && km_utf8_decode(cell->text+cell->size-3,3,&c)==3?c:0;
}

KmCombine km_utf8_combine(KmCell *last, const KmCell *add) {
    uint32_t a=0,l=0;
    if(km_utf8_decode(add->text,add->size,&a)<1) a=0;
    if(a==0x3164 && add->size==3) return KM_COMBINE_DROP; /* Hangul filler */
    bool joiner=a==0x200D && add->size==3,selector=a==0xFE0F && add->size==3;
    bool widthless=joiner || selector || !add->width,wide=selector && selector_wide;
    KmCombine alone=widthless?KM_COMBINE_DROP:KM_COMBINE_NONE;
    if(!last || add->size<2) return alone;
    if(!widthless) {
        int kind=add->size==3?jamo(a):NOT_JAMO,before=jamo(last_of_three(last));
        if(kind==LEADING) return KM_COMBINE_NONE;
        if(kind!=NOT_JAMO) {
            if(before!=(kind==VOWEL?LEADING:VOWEL)) return KM_COMBINE_DROP;
        } else {
            if(km_utf8_decode(last->text,last->size,&l)<1) l=0;
            if((is_regional(a) && is_regional(l))?regional_count(last)==1 && regional_count(add)==1:
               (takes_tone(a) && is_tone(l)) || (takes_tone(l) && is_tone(a))) wide=true;
            else if(last_of_three(last)!=0x200D) return KM_COMBINE_NONE;
        }
    }
    if(last->size+add->size>KM_CELL_BYTES) return alone;
    memcpy(last->text+last->size,add->text,add->size);
    last->size=(uint8_t)(last->size+add->size);
    if(last->width!=1 || !wide) return KM_COMBINE_ADDED;
    last->width=2; return KM_COMBINE_WIDER;
}
