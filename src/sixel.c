/* SPDX-License-Identifier: ISC */
/* Sixel images, following image-sixel.c of tmux 3.8a.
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
#include "sixel.h"
#include <stdio.h>
#include <string.h>

enum { WIDTH_MAX=10000, HEIGHT_MAX=10000, REGISTERS=1024, BAND=6,
       WORK_MAX=400000000 }; /* pixels written: a short text can ask for the same ones again and again */
typedef struct { unsigned width; uint16_t *data; } Row; /* a register plus 1, or 0 where nothing was drawn */
struct KmSixel {
    unsigned width,height,cell_width,cell_height;
    bool has_size; unsigned size_x,size_y; /* the raster attributes */
    uint32_t *colours; unsigned colour_count,used_colours; int background; /* the second parameter */
    Row *rows; size_t bytes;
};
typedef struct { KmSixel *image; const char *p,*end; unsigned x,y,colour; size_t work; } Parser;

void km_sixel_free(KmSixel *s) {
    if(!s) return;
    for(unsigned y=0;y<s->height;++y) km_free(s->rows[y].data);
    km_free(s->rows); km_free(s->colours); km_free(s);
}
size_t km_sixel_bytes(const KmSixel *s) { return s->bytes; }
void km_sixel_pixels(const KmSixel *s, unsigned *width, unsigned *height) { *width=s->width; *height=s->height; }
void km_sixel_cell_size(const KmSixel *s, unsigned *width, unsigned *height) { *width=s->cell_width; *height=s->cell_height; }
void km_sixel_cells(const KmSixel *s, unsigned *cols, unsigned *rows) {
    *cols=(s->width+s->cell_width-1)/s->cell_width; *rows=(s->height+s->cell_height-1)/s->cell_height;
}

/* ---- parsing */
static bool grow_height(KmSixel *s, unsigned height) {
    if(height<=s->height) return true;
    if(height>HEIGHT_MAX) return false;
    s->rows=km_realloc(s->rows,height,sizeof(Row)); memset(s->rows+s->height,0,(height-s->height)*sizeof(Row));
    s->bytes+=(height-s->height)*sizeof(Row); s->height=height; return true;
}
static bool grow_row(KmSixel *s, Row *row, unsigned width) {
    if(width<=row->width) return true;
    if(width>WIDTH_MAX) return false;
    if(width>s->width) s->width=width;
    row->data=km_realloc(row->data,s->width,sizeof(uint16_t)); memset(row->data+row->width,0,(s->width-row->width)*sizeof(uint16_t));
    s->bytes+=(s->width-row->width)*sizeof(uint16_t); row->width=s->width; return true;
}
/* count times the six pixels of a character. */
static bool draw(Parser *in, unsigned bits, unsigned count) {
    KmSixel *s=in->image; unsigned end;
    if(__builtin_add_overflow(in->x,count,&end)) return false;
    for(unsigned i=0;i<BAND;++i) {
        if(!(bits&1u<<i)) continue;
        if(!grow_height(s,in->y+i+1) || !grow_row(s,&s->rows[in->y+i],end)) return false;
        uint16_t *data=s->rows[in->y+i].data; for(unsigned x=in->x;x<end;++x) data[x]=(uint16_t)in->colour;
        in->work+=count; if(in->work>WORK_MAX) return false;
    }
    in->x=end; return true;
}
static bool is_digit(char c) { return c>='0' && c<='9'; }
/* The numbers of an attribute, separated by semicolons. Returns how many there are, all of them are counted. An
 * empty one is 0, too large ones are cut in the same way as tmux does. */
static unsigned numbers(Parser *in, unsigned *out, unsigned most) {
    unsigned count=1; uint64_t n=0; bool large=false;
    for(;;++in->p) {
        bool more=in->p<in->end && is_digit(*in->p);
        if(more) { if(__builtin_mul_overflow(n,10,&n) || __builtin_add_overflow(n,(uint64_t)(*in->p-'0'),&n)) large=true; continue; }
        if(count<=most) out[count-1]=large?UINT32_MAX:(unsigned)n;
        if(in->p>=in->end || *in->p!=';') return count;
        ++count; n=0; large=false;
    }
}
static bool read_size(Parser *in) {
    KmSixel *s=in->image; unsigned v[4]={0},n=numbers(in,v,4);
    if(n<3) return true; /* the size is not given */
    if(n!=4 || v[2]>WIDTH_MAX || v[3]>HEIGHT_MAX) return false;
    s->width=v[2]; grow_height(s,v[3]); s->has_size=true; s->size_x=v[2]; s->size_y=v[3]; return true;
}
static bool read_colour(Parser *in) {
    KmSixel *s=in->image; unsigned v[5]={0},n=numbers(in,v,5),c=v[0];
    if(c>REGISTERS) return false;
    if(s->used_colours<=c) s->used_colours=c+1;
    in->colour=c+1;
    if(n==1) return true;
    /* 1 is hue, lightness and saturation, 2 is red, green and blue. */
    if(n!=5 || (v[1]!=1 && v[1]!=2) || v[2]>(v[1]==1?360u:100u) || v[3]>100 || v[4]>100) return false;
    if(c>=s->colour_count) {
        s->colours=km_realloc(s->colours,c+1,sizeof(uint32_t)); memset(s->colours+s->colour_count,0,(c+1-s->colour_count)*sizeof(uint32_t));
        s->bytes+=(c+1-s->colour_count)*sizeof(uint32_t); s->colour_count=c+1;
    }
    s->colours[c]=v[1]<<25|v[2]<<16|v[3]<<8|v[4]; return true;
}
static bool read_repeat(Parser *in) {
    enum { DIGITS=30 }; unsigned n=0,digits=0;
    for(;in->p<in->end && is_digit(*in->p);++in->p) {
        if(++digits>DIGITS) return false;
        if(n<=WIDTH_MAX) n=n*10+(unsigned)(*in->p-'0');
    }
    if(!digits || in->p>=in->end || !n || n>WIDTH_MAX) return false;
    return draw(in,(unsigned)(*in->p++-0x3f),n);
}
/* The second parameter of the sequence. False if they cannot be numbers. */
static bool read_background(Parser *in, int *out) {
    enum { MOST=24 }; unsigned count=0; *out=0;
    if(in->p<in->end && *in->p=='q') return true;
    for(;;++in->p) {
        uint64_t n=0; bool text=false;
        if(++count>MOST) return false;
        for(;in->p<in->end && (is_digit(*in->p) || *in->p==':');++in->p) {
            if(*in->p==':') text=true; else if(!text) n=n*10+(uint64_t)(*in->p-'0');
            if(n>INT32_MAX) return false;
        }
        if(count==2 && !text) *out=(int)n;
        if(in->p>=in->end || *in->p!=';') return in->p<in->end && *in->p=='q';
    }
}
KmSixel *km_sixel_parse(const char *text, size_t size, unsigned cell_width, unsigned cell_height) {
    Parser in={.p=text,.end=text+size}; int background;
    if(!cell_width || !cell_height || !read_background(&in,&background) || in.end-in.p<2) return NULL;
    KmSixel *s=in.image=km_alloc(sizeof(*s)); s->cell_width=cell_width; s->cell_height=cell_height; s->background=background; s->bytes=sizeof(*s);
    bool good=true; ++in.p;
    while(good && in.p<in.end) {
        char c=*in.p++;
        switch(c) {
        case '"': good=read_size(&in); break;
        case '#': good=read_colour(&in); break;
        case '!': good=read_repeat(&in); break;
        case '-': in.x=0; in.y+=BAND; break;
        case '$': in.x=0; break;
        default:
            if((uint8_t)c<' ' || (uint8_t)c>=0x80) break;
            good=c>=0x3f && c<=0x7e && draw(&in,(unsigned)(c-0x3f),1);
        }
    }
    if(good && s->width && s->height) return s;
    km_sixel_free(s); return NULL;
}

/* ---- cells */
static uint16_t pixel(const KmSixel *s, unsigned x, unsigned y) {
    return y<s->height && x<s->rows[y].width?s->rows[y].data[x]:0;
}
static unsigned part_of(unsigned all, unsigned from, unsigned most) { unsigned n=all>from?all-from:0; return n<most?n:most; }
KmSixel *km_sixel_scale(const KmSixel *s, unsigned cell_width, unsigned cell_height, unsigned x, unsigned y, unsigned cols, unsigned rows, bool colours) {
    unsigned all_cols,all_rows; km_sixel_cells(s,&all_cols,&all_rows);
    if(x>=all_cols || y>=all_rows) return NULL;
    if(cols>all_cols-x) cols=all_cols-x;
    if(rows>all_rows-y) rows=all_rows-y;
    if(!cell_width) cell_width=s->cell_width;
    if(!cell_height) cell_height=s->cell_height;
    unsigned from_x=x*s->cell_width,from_y=y*s->cell_height,from_width=cols*s->cell_width,from_height=rows*s->cell_height;
    uint64_t width=(uint64_t)cols*cell_width,height=(uint64_t)rows*cell_height;
    KmSixel *to=km_alloc(sizeof(*to)); to->bytes=sizeof(*to);
    to->cell_width=cell_width; to->cell_height=cell_height; to->background=s->background; to->used_colours=s->used_colours;
    to->has_size=s->has_size;
    to->size_x=(unsigned)((uint64_t)part_of(s->size_x,from_x,from_width)*cell_width/s->cell_width);
    to->size_y=(unsigned)((uint64_t)part_of(s->size_y,from_y,from_height)*cell_height/s->cell_height);
    unsigned w=width<WIDTH_MAX?(unsigned)width:WIDTH_MAX,h=height<HEIGHT_MAX?(unsigned)height:HEIGHT_MAX;
    if(w && grow_height(to,h)) for(unsigned i=0;i<h;++i) {
        unsigned line=(unsigned)(from_y+(double)i*from_height/(double)height);
        grow_row(to,&to->rows[i],w);
        for(unsigned n=0;n<w;++n) to->rows[i].data[n]=pixel(s,(unsigned)(from_x+(double)n*from_width/(double)width),line);
    }
    if(colours && s->colour_count) {
        to->colours=km_realloc(NULL,s->colour_count,sizeof(uint32_t)); memcpy(to->colours,s->colours,s->colour_count*sizeof(uint32_t));
        to->colour_count=s->colour_count; to->bytes+=s->colour_count*sizeof(uint32_t);
    }
    return to;
}

/* ---- writing */
typedef struct { unsigned next_x,next_band,count; uint8_t pattern,next_pattern; KmBuf text; } Chunk; /* one colour of a band */
static void repeat(KmBuf *out, unsigned count, uint8_t pattern) {
    if(count>3) km_buf_printf(out,"!%u%c",count,pattern+0x3f);
    else while(count--) km_buf_add_byte(out,(uint8_t)(pattern+0x3f));
}
/* Fills the chunks of the band at y. active gets the colours in it in the order they appear. */
static unsigned write_band(const KmSixel *s, unsigned y, Chunk *chunks, unsigned *active) {
    unsigned count=0;
    for(unsigned x=0;x<s->width;++x) {
        unsigned colours[BAND];
        for(unsigned i=0;i<BAND;++i) if((colours[i]=pixel(s,x,y+i))) chunks[colours[i]-1].next_pattern|=(uint8_t)(1u<<i);
        for(unsigned i=0;i<BAND;++i) {
            if(!colours[i]) continue;
            Chunk *c=&chunks[colours[i]-1];
            if(c->next_x==x+1) continue; /* another pixel of the same column */
            if(c->next_band<y+1) { c->next_band=y+1; active[count++]=colours[i]-1; }
            unsigned gap=x-c->next_x;
            if(c->pattern!=c->next_pattern || gap) {
                repeat(&c->text,c->count,c->pattern); repeat(&c->text,gap,0);
                c->pattern=c->next_pattern; c->count=0;
            }
            ++c->count; c->next_pattern=0; c->next_x=x+1;
        }
    }
    return count;
}
bool km_sixel_print(const KmSixel *s, const KmSixel *colours, KmBuf *out) {
    if(!colours) colours=s;
    if(!s->used_colours) return false;
    km_buf_printf(out,"\033P9;%dq",s->background);
    if(s->has_size) km_buf_printf(out,"\"1;1;%u;%u",s->size_x,s->size_y);
    for(unsigned i=0;i<colours->colour_count;++i) {
        uint32_t c=colours->colours[i]; km_buf_printf(out,"#%u;%u;%u;%u;%u",i,c>>25,c>>16&0x1ff,c>>8&0xff,c&0xff);
    }
    Chunk *chunks=km_alloc(s->used_colours*sizeof(*chunks)); unsigned *active=km_alloc(s->used_colours*sizeof(*active));
    for(unsigned y=0;y<s->height;y+=BAND) {
        unsigned count=write_band(s,y,chunks,active);
        if(y) km_buf_add_byte(out,'-');
        for(unsigned i=0;i<count;++i) {
            Chunk *c=&chunks[active[i]];
            if(i) km_buf_add_byte(out,'$');
            km_buf_printf(out,"#%u",active[i]); km_buf_add(out,km_buf_data(&c->text),km_buf_length(&c->text)); repeat(out,c->count,c->pattern);
            km_buf_clear(&c->text); c->next_x=c->count=0;
        }
    }
    km_buf_add_string(out,"\033\\");
    for(unsigned i=0;i<s->used_colours;++i) km_buf_free(&chunks[i].text);
    km_free(chunks); km_free(active); return true;
}

/* ---- for terminals that take pixels */
static uint8_t percent(double v) { return (uint8_t)(v<0?0:v>100?255:v*255/100+0.5); }
static void to_rgb(uint32_t c, uint8_t rgb[3]) {
    double a=c>>16&0x1ff,b=c>>8&0xff,s=c&0xff;
    if(c>>25==2) { rgb[0]=percent(a); rgb[1]=percent(b); rgb[2]=percent(s); return; }
    /* Hue 0 is blue here, and red is at 120 degrees. */
    double high=b<=50?b*(1+s/100):b+s-b*s/100,low=2*b-high;
    for(int i=0;i<3;++i) {
        double h=a+240+120-120*i; while(h>=360) h-=360;
        rgb[i]=percent(h<60?low+(high-low)*h/60:h<180?high:h<240?low+(high-low)*(240-h)/60:low);
    }
}
uint8_t *km_sixel_rgba(const KmSixel *s) {
    /* The registers of a VT340 that an image does not set. */
    static const uint8_t first[16][3]={{0,0,0},{20,20,80},{80,13,13},{20,80,20},{80,20,80},{20,80,80},{80,80,20},{53,53,53},
        {26,26,26},{33,33,60},{60,26,26},{33,60,33},{60,33,60},{33,60,60},{60,60,33},{80,80,80}};
    uint8_t *out=km_alloc((size_t)s->width*s->height*4),(*table)[3]=km_alloc((REGISTERS+1)*sizeof(*table));
    for(unsigned i=0;i<=REGISTERS;++i) {
        if(i<s->colour_count && s->colours[i]) to_rgb(s->colours[i],table[i]);
        else if(i<KM_COUNT(first)) for(int n=0;n<3;++n) table[i][n]=percent(first[i][n]);
    }
    for(unsigned y=0;y<s->height;++y) for(unsigned x=0;x<s->rows[y].width && x<s->width;++x) {
        unsigned c=s->rows[y].data[x]; if(!c) continue;
        uint8_t *to=out+((size_t)y*s->width+x)*4; memcpy(to,table[c-1],3); to[3]=255;
    }
    km_free(table); return out;
}
