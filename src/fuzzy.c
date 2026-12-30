/* SPDX-License-Identifier: ISC */
/* The rules and scores are those of fuzzy.c in tmux 3.8a:
 *
 * Copyright (c) 2026 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "fuzzy.h"
#include "format.h"
#include "style.h"
#include "styled.h"
#include <string.h>

enum { EXACT=1000, PREFIX=200, SUFFIX=100, START=12, BOUNDARY=8, CONSECUTIVE=6, LEADING_MAX=10 };
enum { ALIGNS=KM_ALIGN_ABSOLUTE_CENTRE+1 };

typedef struct { const char *text; uint8_t size; uint8_t width; KmAlign align; unsigned offset; } Character;
typedef struct { Character *items; size_t count,capacity; unsigned widths[ALIGNS]; } Characters;
typedef struct { const char *text; size_t length; bool inverse,exact,prefix,suffix; } Term;

static void add(Characters *out, KmAlign align, const char *text, size_t size, unsigned width) {
    if(out->count==out->capacity) {
        out->capacity=out->capacity?out->capacity*2:64;
        out->items=km_realloc(out->items,out->capacity,sizeof *out->items);
    }
    out->items[out->count++]=(Character){text,(uint8_t)size,(uint8_t)width,align,out->widths[align]};
    out->widths[align]+=width;
}
/* The characters that can be seen, and where each is within its part of the line. */
static Characters scan(const char *text) {
    Characters out={0}; KmAlign align=KM_ALIGN_LEFT; KmStyle style; const KmCell base=KM_CELL_DEFAULT;
    km_style_from_cell(&style,&base);
    while(*text) {
        if(*text=='#') {
            size_t n=strspn(text,"#"); bool style_follows=text[n]=='[' && n%2;
            for(size_t i=text[n]=='['?n/2:(n+1)/2;i--;) add(&out,align,text,1,1);
            text+=n;
            if(*text!='[') continue;
            if(!style_follows) { add(&out,align,text++,1,1); continue; }
            const char *end=km_format_skip(++text,"]");
            if(!end) break;
            char *inside=km_strndup(text,(size_t)(end-text));
            if(km_style_parse(&style,&base,inside)) align=style.align==KM_ALIGN_DEFAULT?KM_ALIGN_LEFT:style.align;
            km_free(inside); text=end+1;
            continue;
        }
        unsigned width; size_t n=km_styled_character(text,&width,NULL);
        if(n) add(&out,align,text,n,width);
        else if(*text>0x1f && *text<0x7f) add(&out,align,text,n=1,1);
        text+=n?n:1;
    }
    return out;
}
static int lower(char c) { return c>='A' && c<='Z'?c+('a'-'A'):(unsigned char)c; }
static bool equal(const Character *a, const Character *b, bool fold) {
    if(a->size!=b->size) return false;
    if(fold && a->size==1) return lower(*a->text)==lower(*b->text);
    return !memcmp(a->text,b->text,a->size);
}
static bool boundary(const Character *c) { return c->size==1 && *c->text && strchr(" -_/.:",*c->text); }

static int score_start(const Characters *text, size_t at) {
    int score=at==0?START:boundary(&text->items[at-1])?BOUNDARY:0;
    return score-(int)(at<LEADING_MAX?at:LEADING_MAX);
}
/* A subsequence. */
static bool match_loose(const Character *word, size_t count, const Characters *text, bool fold, int *score, bool *matched) {
    size_t *at,i,c=0;
    if(!count || !text->count) return false;
    at=km_alloc(count*sizeof *at);
    for(i=0;i<count;++i,++c) {
        while(c<text->count && !equal(&word[i],&text->items[c],fold)) ++c;
        if(c==text->count) { km_free(at); return false; }
        at[i]=c;
    }
    /* That found the first end. Go back from there, for the shortest span. */
    c=at[count-1];
    for(i=count;i--;) {
        while(!equal(&word[i],&text->items[c],fold)) --c; /* never passes the first match */
        at[i]=c;
        if(i) --c;
    }
    *score+=score_start(text,at[0]);
    for(i=1;i<count;++i) {
        if(at[i]==at[i-1]+1) *score+=CONSECUTIVE;
        else if(boundary(&text->items[at[i]-1])) *score+=BOUNDARY;
    }
    *score-=(int)(at[count-1]-at[0]+1-count);
    if(matched) for(i=0;i<count;++i) matched[at[i]]=true;
    km_free(at);
    return true;
}
static bool match_exact(const Term *term, const Character *word, size_t count, const Characters *text, bool fold,
                        int *score, bool *matched) {
    size_t first=0,last,best=0; int best_score=0; bool found=false;
    if(!count || count>text->count) return false;
    last=text->count-count;
    if(term->prefix && term->suffix && last) return false;
    if(term->prefix) last=0; else if(term->suffix) first=last;
    for(size_t i=first;i<=last;++i) {
        size_t j=0;
        while(j<count && equal(&word[j],&text->items[i+j],fold)) ++j;
        if(j<count) continue;
        int value=EXACT+(int)count*CONSECUTIVE+(term->prefix?PREFIX:0)+(term->suffix?SUFFIX:0)+score_start(text,i);
        if(!term->prefix && !term->suffix) value-=(int)(text->count-(i+count));
        if(!found || value>best_score) { found=true; best=i; best_score=value; }
    }
    if(!found) return false;
    *score+=best_score;
    if(matched) for(size_t i=0;i<count;++i) matched[best+i]=true;
    return true;
}
static bool parse_term(const char *text, size_t n, Term *term) {
    *term=(Term){0};
    if(n && *text=='!') { term->inverse=term->exact=true; ++text; --n; }
    if(n && *text=='\'') { term->exact=true; ++text; --n; }
    else if(n && *text=='^') { term->exact=term->prefix=true; ++text; --n; }
    if(n && text[n-1]=='$') { term->exact=term->suffix=true; --n; }
    term->text=text; term->length=n;
    return n!=0;
}
/* word has room for as many characters as the text has: a longer term cannot match. */
static bool match_term(const Term *term, Character *word, const Characters *text, bool fold, int *score, bool *matched) {
    size_t count=0; int value=0; bool good;
    for(size_t at=0;at<term->length;) {
        if(count==text->count) return term->inverse;
        unsigned width; size_t n=km_styled_character(term->text+at,&width,NULL);
        if(!n || n>term->length-at) n=1;
        word[count++]=(Character){.text=term->text+at,.size=(uint8_t)n}; at+=n;
    }
    if(term->inverse) matched=NULL;
    good=term->exact?match_exact(term,word,count,text,fold,&value,matched):match_loose(word,count,text,fold,&value,matched);
    if(term->inverse) return !good;
    if(good) *score+=value;
    return good;
}
/* All words up to end. */
static bool match_group(const char *at, const char *end, Character *word, const Characters *text, bool fold, int *score,
                        bool *matched) {
    bool any=false; Term term;
    *score=0;
    for(;;) {
        while(at<end && *at==' ') ++at;
        if(at==end) return any;
        const char *from=at;
        while(at<end && *at!=' ') ++at;
        if(!parse_term(from,(size_t)(at-from),&term) || !match_term(&term,word,text,fold,score,matched)) return false;
        any=true;
    }
}

bool *km_fuzzy_match(const char *pattern, const char *text, unsigned width, unsigned *score) {
    if(!width) return NULL;
    if(!pattern[strspn(pattern," |")]) { if(score) *score=0; return km_alloc(width*sizeof(bool)); }
    bool fold=!pattern[strcspn(pattern,"ABCDEFGHIJKLMNOPQRSTUVWXYZ")],found=false; int best_score=0,value;
    Characters all=scan(text); size_t room=all.count?all.count:1;
    bool *matched=km_alloc(room*sizeof *matched),*best=km_alloc(room*sizeof *best);
    Character *word=km_alloc(room*sizeof *word);
    for(const char *at=pattern;;) {
        at+=strspn(at," |");
        if(!*at) break;
        const char *end=at+strcspn(at,"|");
        memset(matched,0,room*sizeof *matched);
        if(match_group(at,end,word,&all,fold,&value,matched) && (!found || value>best_score)) {
            found=true; best_score=value; memcpy(best,matched,room*sizeof *best);
        }
        at=end;
    }
    km_free(word); km_free(matched);
    bool *columns=NULL;
    if(found) {
        /* Where km_styled_draw() puts each part of a line without a list. */
        unsigned start[ALIGNS]={0},skip[ALIGNS]={0},shown[ALIGNS];
        memcpy(shown,all.widths,sizeof shown);
        KmStyledSizes sizes=km_styled_fit(shown[KM_ALIGN_LEFT],shown[KM_ALIGN_CENTRE],shown[KM_ALIGN_RIGHT],width);
        shown[KM_ALIGN_LEFT]=sizes.left; shown[KM_ALIGN_CENTRE]=sizes.centre; shown[KM_ALIGN_RIGHT]=sizes.right;
        if(shown[KM_ALIGN_ABSOLUTE_CENTRE]>width) shown[KM_ALIGN_ABSOLUTE_CENTRE]=width;
        start[KM_ALIGN_RIGHT]=width-sizes.right;
        skip[KM_ALIGN_RIGHT]=all.widths[KM_ALIGN_RIGHT]-sizes.right;
        start[KM_ALIGN_CENTRE]=sizes.left+(width-sizes.right-sizes.left)/2-sizes.centre/2;
        skip[KM_ALIGN_CENTRE]=all.widths[KM_ALIGN_CENTRE]/2-sizes.centre/2;
        start[KM_ALIGN_ABSOLUTE_CENTRE]=(width-shown[KM_ALIGN_ABSOLUTE_CENTRE])/2;
        columns=km_alloc(width*sizeof *columns);
        for(size_t i=0;i<all.count;++i) {
            const Character *c=&all.items[i]; KmAlign a=c->align;
            if(!best[i] || c->offset<skip[a] || c->offset>=skip[a]+shown[a]) continue;
            unsigned column=start[a]+c->offset-skip[a];
            for(unsigned j=0;j<c->width && column+j<width;++j) columns[column+j]=true;
        }
        if(score) *score=best_score<0?0:(unsigned)best_score;
    }
    km_free(best); km_free(all.items);
    return columns;
}
