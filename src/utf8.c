/* SPDX-License-Identifier: MIT */
#include "utf8.h"
#include <string.h>

typedef struct { uint32_t first,last; } KmRange;
#include "utf8_table.h"

/* Widths set by the user, sorted and without overlaps. */
typedef struct { uint32_t first,last; int width; } KmWidth;
static KmWidth *custom; static size_t custom_count;

int km_utf8_decode(const char *text, size_t n, uint32_t *codepoint) {
    const uint8_t *s=(const uint8_t *)text;
    if(!n) return 0;
    if(s[0]<0x80) { *codepoint=s[0]; return 1; }
    int size=s[0]<0xC2?0:s[0]<0xE0?2:s[0]<0xF0?3:s[0]<0xF5?4:0;
    if(!size) return -1;
    uint32_t c=s[0]&(0x7Fu>>size);
    for(int i=1;i<size;++i) {
        if((size_t)i==n) return 0;
        if((s[i]&0xC0)!=0x80) return -1;
        c=c<<6|(s[i]&0x3Fu);
        /* Overlong forms and surrogates. Above U+10FFFF is let through, as the C library
         * under tmux does. */
        if(i==1 && ((size==3 && (c<0x20 || (c>=0x360 && c<0x380))) || (size==4 && c<0x10))) return -1;
    }
    *codepoint=c; return size;
}
size_t km_utf8_encode(uint32_t c, char out[4]) {
    if(c<0x80) { out[0]=(char)c; return 1; }
    if(c<0x800) { out[0]=(char)(0xC0|c>>6); out[1]=(char)(0x80|(c&0x3F)); return 2; }
    if(c>=0xD800 && c<0xE000) return 0;
    if(c<0x10000) {
        out[0]=(char)(0xE0|c>>12); out[1]=(char)(0x80|(c>>6&0x3F)); out[2]=(char)(0x80|(c&0x3F));
        return 3;
    }
    if(c>0x10FFFF) return 0;
    out[0]=(char)(0xF0|c>>18); out[1]=(char)(0x80|(c>>12&0x3F));
    out[2]=(char)(0x80|(c>>6&0x3F)); out[3]=(char)(0x80|(c&0x3F));
    return 4;
}

static bool in_ranges(const KmRange *ranges, size_t count, uint32_t c) {
    size_t low=0,high=count;
    while(low<high) {
        size_t middle=(low+high)/2;
        if(c>ranges[middle].last) low=middle+1; else high=middle;
    }
    return low<count && c>=ranges[low].first;
}
/* First custom range that ends at or after c. */
static size_t custom_find(uint32_t c) {
    size_t low=0,high=custom_count;
    while(low<high) {
        size_t middle=(low+high)/2;
        if(c>custom[middle].last) low=middle+1; else high=middle;
    }
    return low;
}
int km_utf8_width(uint32_t c) {
    if(c<0x80) return c<0x20 || c==0x7F?-1:1;
    if(custom_count) {
        size_t i=custom_find(c);
        if(i<custom_count && c>=custom[i].first) return custom[i].width;
    }
    if(c>=0xA0 && c<0x300) return 1;
    if(in_ranges(zero_width,KM_COUNT(zero_width),c)) return 0;
    return in_ranges(double_width,KM_COUNT(double_width),c)?2:1;
}
void km_utf8_set_width(uint32_t first, uint32_t last, int width) {
    if(width<0) { km_free(custom); custom=NULL; custom_count=0; return; }
    if(first>last || width>2) return;
    /* The newest setting wins, so cut a hole in what is there. That adds two at most. */
    KmWidth *next=km_realloc(NULL,custom_count+2,sizeof(*next)); size_t n=0,i=0;
    for(;i<custom_count && custom[i].first<first;++i) {
        next[n]=custom[i];
        if(next[n].last>=first) next[n].last=first-1;
        ++n;
    }
    next[n++]=(KmWidth){first,last,width};
    if(i && custom[i-1].last>last) next[n++]=(KmWidth){last+1,custom[i-1].last,custom[i-1].width};
    for(;i<custom_count;++i) {
        if(custom[i].last<=last) continue;
        next[n]=custom[i];
        if(next[n].first<=last) next[n].first=last+1;
        ++n;
    }
    km_free(custom); custom=next; custom_count=n;
}

/* Length of the multi-byte character here, 0 if it is a single or bad byte. */
static size_t multibyte(const char *s, size_t n, unsigned *width) {
    uint32_t c; int size=km_utf8_decode(s,n,&c);
    if(size<2) return 0;
    if(width) *width=(unsigned)km_utf8_width(c);
    return (size_t)size;
}
static bool printable(char c) { return c>=0x20 && c<0x7F; }

bool km_utf8_valid(const char *s) {
    size_t n=strlen(s);
    while(n) {
        size_t size=multibyte(s,n,NULL);
        if(!size) { if(!printable(*s)) return false; size=1; }
        s+=size; n-=size;
    }
    return true;
}
unsigned km_utf8_string_width(const char *s) {
    unsigned total=0,width; size_t n=strlen(s);
    while(n) {
        size_t size=multibyte(s,n,&width);
        if(size) total+=width; else { size=1; total+=printable(*s); }
        s+=size; n-=size;
    }
    return total;
}
size_t km_utf8_next_codepoint(const char *s, size_t n, KmCell *out) {
    if(!n) return 0;
    unsigned width; size_t size=multibyte(s,n,&width);
    *out=KM_CELL_DEFAULT;
    if(!size) { out->text[0]=*s; return 1; }
    memcpy(out->text,s,size); out->size=(uint8_t)size; out->width=(uint8_t)width;
    return size;
}
size_t km_utf8_next(const char *s, size_t n, KmCell *out) {
    size_t used=km_utf8_next_codepoint(s,n,out),more; KmCell add;
    if(!used) return 0;
    while((more=km_utf8_next_codepoint(s+used,n-used,&add))) {
        /* Something of no width at the start has nothing to join, and stays alone. */
        if(add.size<2 || !out->width || km_utf8_combine(out,&add)==KM_COMBINE_NONE) break;
        used+=more;
    }
    return used;
}
bool km_utf8_is_space(const char *s, size_t n) {
    while(n) {
        uint32_t c; int size=km_utf8_decode(s,n,&c);
        if(size<1) return false;
        if((c>=9 && c<=13) || c==0x20 || c==0x85 || c==0xA0 || c==0x1680 || (c>=0x2000 && c<=0x200A) ||
           c==0x2028 || c==0x2029 || c==0x202F || c==0x205F || c==0x3000) return true;
        s+=size; n-=(size_t)size;
    }
    return false;
}

static void vis_byte(KmBuf *out, uint8_t c, uint8_t next, unsigned flags) {
    bool keep=c>0x20 && c<0x7F;
    if(c==' ') keep=true;
    if(c=='\t') keep=!(flags&KM_VIS_TAB);
    if(c=='\n') keep=!(flags&KM_VIS_NL);
    if((flags&KM_VIS_SAFE) && (c=='\b' || c=='\a' || c=='\r')) keep=true;
    if(keep) {
        if((c=='"' && (flags&KM_VIS_DQ)) || (c=='\\' && !(flags&KM_VIS_NOSLASH))) km_buf_add_byte(out,'\\');
        km_buf_add_byte(out,c); return;
    }
    if(flags&KM_VIS_CSTYLE) {
        static const char codes[]="\n\r\b\a\v\t\f",names[]="nrbavtf";
        const char *at=c?strchr(codes,c):NULL;
        if(at) { km_buf_printf(out,"\\%c",names[at-codes]); return; }
        /* A digit after \0 would be read as part of it. */
        if(!c) { km_buf_add_string(out,next>='0' && next<='7'?"\\000":"\\0"); return; }
    }
    if((flags&KM_VIS_OCTAL) || (c&0x7F)==' ') { km_buf_printf(out,"\\%03o",c); return; }
    if(!(flags&KM_VIS_NOSLASH)) km_buf_add_byte(out,'\\');
    if(c&0x80) { c&=0x7F; km_buf_add_byte(out,'M'); }
    if(c<0x20 || c==0x7F) { km_buf_add_byte(out,'^'); km_buf_add_byte(out,c==0x7F?'?':(uint8_t)(c+'@')); }
    else { km_buf_add_byte(out,'-'); km_buf_add_byte(out,c); }
}
char *km_utf8_vis(const char *s, size_t n, unsigned flags) {
    KmBuf out={0};
    while(n) {
        size_t size=multibyte(s,n,NULL);
        if(size) { km_buf_add(&out,s,size); s+=size; n-=size; continue; }
        uint8_t next=n>1?(uint8_t)s[1]:0;
        if((flags&KM_VIS_DQ) && *s=='$' && n>1) {
            if((next>='a' && next<='z') || (next>='A' && next<='Z') || next=='_' || next=='{')
                km_buf_add_byte(&out,'\\');
            km_buf_add_byte(&out,'$');
        } else vis_byte(&out,(uint8_t)*s,next,flags);
        ++s; --n;
    }
    return km_buf_take(&out);
}
char *km_utf8_sanitise(const char *s) {
    return km_utf8_vis(s,strlen(s),KM_VIS_OCTAL|KM_VIS_CSTYLE|KM_VIS_TAB|KM_VIS_NL);
}
char *km_utf8_visible(const char *s, size_t n) { return km_utf8_vis(s,n,KM_VIS_OCTAL|KM_VIS_CSTYLE); }
char *km_utf8_underscores(const char *s) {
    KmBuf out={0}; size_t n=strlen(s); unsigned width;
    while(n) {
        size_t size=multibyte(s,n,&width);
        if(size) while(width--) km_buf_add_byte(&out,'_');
        else { size=1; km_buf_add_byte(&out,printable(*s)?(uint8_t)*s:'_'); }
        s+=size; n-=size;
    }
    return km_buf_take(&out);
}

char *km_utf8_trim(const char *s, unsigned limit) {
    KmBuf out={0}; size_t n=strlen(s); unsigned at=0,width;
    while(n && at<limit) {
        size_t size=multibyte(s,n,&width);
        if(!size) { size=1; width=printable(*s); if(!width) { ++s; --n; continue; } }
        if(at+width<=limit) km_buf_add(&out,s,size);
        at+=width; s+=size; n-=size;
    }
    return km_buf_take(&out);
}
char *km_utf8_rtrim(const char *s, unsigned limit) {
    unsigned total=km_utf8_string_width(s),at=0,width;
    if(total<=limit) return km_strdup(s);
    KmBuf out={0}; size_t n=strlen(s);
    while(n) {
        size_t size=multibyte(s,n,&width);
        if(!size) { size=1; width=printable(*s); if(!width) { ++s; --n; continue; } }
        if(at>=total-limit) km_buf_add(&out,s,size);
        at+=width; s+=size; n-=size;
    }
    return km_buf_take(&out);
}
static char *pad(const char *s, unsigned width, bool before) {
    unsigned have=km_utf8_string_width(s); size_t n=strlen(s),spaces=have<width?width-have:0;
    char *out=km_alloc(n+spaces+1);
    memset(out+(before?0:n),' ',spaces);
    memcpy(out+(before?spaces:0),s,n);
    return out;
}
char *km_utf8_pad(const char *s, unsigned width) { return pad(s,width,false); }
char *km_utf8_rpad(const char *s, unsigned width) { return pad(s,width,true); }
