/* SPDX-License-Identifier: MIT */
#ifndef KMUX_FALLBACK_H
#define KMUX_FALLBACK_H
/* Plain versions of a few functions from the text modules, so that the key and terminal
 * tests can be linked in a checkout that does not have those modules yet. Each one
 * disappears as soon as the real file exists. */
#include "colour.h"
#include "utf8.h"
#if !__has_include("../../src/utf8.c")
int km_utf8_decode(const char *s, size_t n, uint32_t *out) {
    const unsigned char *p=(const unsigned char *)s; int size; uint32_t c;
    static const uint32_t least[]={0,0,0x80,0x800,0x10000};
    if(!n) return 0;
    if(p[0]<0x80) { *out=p[0]; return 1; }
    if(p[0]>=0xc2 && p[0]<=0xdf) { size=2; c=p[0]&0x1fu; }
    else if(p[0]>=0xe0 && p[0]<=0xef) { size=3; c=p[0]&0xfu; }
    else if(p[0]>=0xf0 && p[0]<=0xf4) { size=4; c=p[0]&7u; }
    else return -1;
    for(int i=1;i<size;++i) {
        if((size_t)i>=n) return 0;
        if((p[i]&0xc0)!=0x80) return -1;
        c=c<<6|(p[i]&0x3fu);
    }
    if(c<least[size] || c>0x10ffff || (c>=0xd800 && c<=0xdfff)) return -1;
    *out=c; return size;
}
size_t km_utf8_encode(uint32_t c, char out[4]) {
    if(c<0x80) { out[0]=(char)c; return 1; }
    if(c<0x800) { out[0]=(char)(0xc0|c>>6); out[1]=(char)(0x80|(c&0x3f)); return 2; }
    if(c<0x10000) { out[0]=(char)(0xe0|c>>12); out[1]=(char)(0x80|(c>>6&0x3f)); out[2]=(char)(0x80|(c&0x3f)); return 3; }
    out[0]=(char)(0xf0|c>>18); out[1]=(char)(0x80|(c>>12&0x3f));
    out[2]=(char)(0x80|(c>>6&0x3f)); out[3]=(char)(0x80|(c&0x3f)); return 4;
}
#endif
#endif
