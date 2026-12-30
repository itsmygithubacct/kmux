/* SPDX-License-Identifier: MIT */
/* Prints what the C library's wcwidth() says for every code point, as "FIRST LAST WIDTH"
 * lines. tmux 3.8a uses that function, so its output on the reference system is the input
 * for tools/utf8_table.py. Run it in a VM: cc -o width_dump tools/width_dump.c */
#define _GNU_SOURCE
#include <locale.h>
#include <stdio.h>
#include <wchar.h>
int main(void) {
    if(!setlocale(LC_CTYPE,"C.UTF-8")) return 2;
    unsigned first=0; int previous=-9;
    for(unsigned c=0;c<=0x110000;++c) {
        int width=c<0x110000?wcwidth((wchar_t)c):-9;
        if(width==previous) continue;
        if(c) printf("%06X %06X %d\n",first,c-1,previous);
        first=c; previous=width;
    }
    return 0;
}
