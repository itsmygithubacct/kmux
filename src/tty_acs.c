/* SPDX-License-Identifier: ISC */
/* Tables following tty-acs.c of tmux 3.8a.
 *
 * Copyright (c) 2010 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "tty_internal.h"
#include <string.h>

/* The alternate character set of the VT100, and the same characters in Unicode. */
static const struct { char letter; const char *text; } letters[]={
    {'+',"→"},{',',"←"},{'-',"↑"},{'.',"↓"},{'0',"▮"},{'`',"◆"},{'a',"▒"},{'b',"␉"},{'c',"␌"},{'d',"␍"},
    {'e',"␊"},{'f',"°"},{'g',"±"},{'h',"␤"},{'i',"␋"},{'j',"┘"},{'k',"┐"},{'l',"┌"},{'m',"└"},{'n',"┼"},
    {'o',"⎺"},{'p',"⎻"},{'q',"─"},{'r',"⎼"},{'s',"⎽"},{'t',"├"},{'u',"┤"},{'v',"┴"},{'w',"┬"},{'x',"│"},
    {'y',"≤"},{'z',"≥"},{'{',"π"},{'|',"≠"},{'}',"£"},{'~',"·"},
};
/* Which letter stands in for a character on a terminal without UTF-8. Like tmux, ┏ and ┓ are
 * the wrong way round and ┬ is missing. */
static const struct { const char *text; char letter; } replacements[]={
    {"·",'~'},{"─",'q'},{"━",'q'},{"│",'x'},{"┃",'x'},{"┌",'l'},{"┏",'k'},{"┐",'k'},{"┓",'l'},{"└",'m'},{"┗",'m'},
    {"┘",'j'},{"┛",'j'},{"├",'t'},{"┣",'t'},{"┤",'u'},{"┫",'u'},{"┳",'w'},{"┴",'v'},{"┻",'v'},{"┼",'n'},{"╋",'n'},
    {"═",'q'},{"║",'x'},{"╔",'l'},{"╗",'k'},{"╚",'m'},{"╝",'j'},{"╠",'t'},{"╣",'u'},{"╦",'w'},{"╩",'v'},{"╬",'n'},
};

const char *km_acs_utf8(uint8_t letter) {
    for(size_t i=0;i<KM_COUNT(letters);++i) if((uint8_t)letters[i].letter==letter) return letters[i].text;
    return NULL;
}
int km_acs_letter(const char *text, size_t n) {
    for(size_t i=0;i<KM_COUNT(replacements);++i)
        if(strlen(replacements[i].text)==n && !memcmp(replacements[i].text,text,n)) return replacements[i].letter;
    return -1;
}
/* U8#0 means that line drawing does not work in UTF-8, or that the user does not want it. */
bool km_tty_acs_needed(const KmTty *t) {
    if(km_tty_has(t,KM_TTYC_U8) && !km_tty_number(t,KM_TTYC_U8)) return true;
    return !t->utf8;
}
