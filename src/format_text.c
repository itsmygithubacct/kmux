/* SPDX-License-Identifier: ISC */
/* The rules are those of format.c and regsub.c in tmux 3.8a:
 *
 * Copyright (c) 2011 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#define _GNU_SOURCE /* FNM_CASEFOLD */
#include "format_text.h"
#include "fuzzy.h"
#include "style.h"
#include <fnmatch.h>
#include <math.h>
#include <regex.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

char *km_format_quote_shell(const char *text) {
    KmBuf out={0};
    for(;*text;++text) {
        if(strchr("|&;<>(){}$`\\\"'*?[# =%\n\t",*text)) km_buf_add_byte(&out,'\\');
        km_buf_add_byte(&out,(uint8_t)*text);
    }
    return km_buf_take(&out);
}
char *km_format_quote_single(const char *text) {
    KmBuf out={0};
    km_buf_add_byte(&out,'\'');
    for(;*text;++text) {
        if(*text=='\'') km_buf_add_string(&out,"'\\''"); else km_buf_add_byte(&out,(uint8_t)*text);
    }
    km_buf_add_byte(&out,'\'');
    return km_buf_take(&out);
}
char *km_format_quote_style(const char *text) {
    KmBuf out={0};
    for(;*text;++text) { if(*text=='#') km_buf_add_byte(&out,'#'); km_buf_add_byte(&out,(uint8_t)*text); }
    return km_buf_take(&out);
}

char *km_format_pretty_time(int64_t when, bool seconds) {
    enum { DAY=24*3600 };
    time_t now=(time_t)km_time(),then=(time_t)when; struct tm today,day; char text[9]; const char *format;
    if(now<then) now=then;
    if(!localtime_r(&now,&today) || !localtime_r(&then,&day)) return km_strdup("");
    if(now-then<DAY) format=seconds?"%H:%M:%S":"%H:%M";
    else if((day.tm_year==today.tm_year && day.tm_mon==today.tm_mon) || now-then<28*DAY) format="%a%d";
    else if((day.tm_year==today.tm_year && day.tm_mon<today.tm_mon) ||
            (day.tm_year==today.tm_year-1 && day.tm_mon>today.tm_mon)) format="%d%b";
    else format="%h%y";
    return km_strdup(strftime(text,sizeof text,format,&day)?text:"");
}
char *km_format_relative_time(int64_t when) {
    int64_t age=km_time()-when,parts[]={age/86400,age%86400/3600,age%3600/60,age%60};
    if(age<0) return NULL;
    for(int i=0;i<3;++i) {
        if(!parts[i]) continue;
        if(parts[i+1]) return km_printf("%lld%c%lld%c",(long long)parts[i],"dhms"[i],(long long)parts[i+1],"dhms"[i+1]);
        return km_printf("%lld%c",(long long)parts[i],"dhms"[i]);
    }
    return km_printf("%llds",(long long)parts[3]);
}

static char *match_fuzzy(const char *pattern, const char *text, bool positions) {
    unsigned width=km_styled_width(text); KmBuf out={0};
    if(!width) width=1;
    bool *columns=km_fuzzy_match(pattern,text,width,NULL);
    if(!positions) km_buf_add_byte(&out,columns?'1':'0');
    else if(columns) for(unsigned i=0;i<width;++i)
        if(columns[i]) km_buf_printf(&out,"%s%u",km_buf_length(&out)?",":"",i);
    km_free(columns);
    return km_buf_take(&out);
}
char *km_format_match(const char *flags, const char *pattern, const char *text) {
    bool any_case=strchr(flags,'i')!=NULL,found;
    if(strchr(flags,'p')) return match_fuzzy(pattern,text,true);
    if(strchr(flags,'z')) return match_fuzzy(pattern,text,false);
    if(strchr(flags,'r')) {
        regex_t regex;
        if(regcomp(&regex,pattern,REG_EXTENDED|REG_NOSUB|(any_case?REG_ICASE:0))) return km_strdup("0");
        found=!regexec(&regex,text,0,NULL,0); regfree(&regex);
    } else found=!fnmatch(pattern,text,any_case?FNM_CASEFOLD:0);
    return km_strdup(found?"1":"0");
}

static void add_replacement(KmBuf *out, const char *with, const char *text, const regmatch_t *parts) {
    for(;*with;++with) {
        if(*with=='\\' && with[1]) {
            ++with;
            if(*with>='0' && *with<='9') {
                /* A part that matched nothing leaves the digit, as in tmux. */
                const regmatch_t *part=&parts[*with-'0'];
                if(part->rm_so!=part->rm_eo) {
                    km_buf_add(out,text+part->rm_so,(size_t)(part->rm_eo-part->rm_so)); continue;
                }
            }
        }
        km_buf_add_byte(out,(uint8_t)*with);
    }
}
char *km_format_substitute(const char *text, const char *pattern, const char *with, bool ignore_case) {
    regex_t regex; regmatch_t parts[10]; KmBuf out={0}; size_t start=0,last=0,end=strlen(text); bool empty=false;
    if(!*text || !*pattern || regcomp(&regex,pattern,REG_EXTENDED|(ignore_case?REG_ICASE:0))) return km_strdup(text);
    while(start<=end) {
        if(regexec(&regex,text+start,KM_COUNT(parts),parts,0)) { km_buf_add(&out,text+start,end-start); break; }
        size_t from=start+(size_t)parts[0].rm_so,to=start+(size_t)parts[0].rm_eo;
        km_buf_add(&out,text+last,from-last);
        if(*pattern=='^') { /* only once */
            add_replacement(&out,with,text+start,parts); km_buf_add(&out,text+to,end-to);
            break;
        }
        /* Nothing, right after the last match, is not one more match: go on one byte later. */
        if(empty || from!=last || from!=to) {
            add_replacement(&out,with,text+start,parts); start=to; empty=false;
        } else { start=to+1; empty=true; }
        last=to;
    }
    regfree(&regex);
    return km_buf_take(&out);
}

/* To a whole number. What does not fit becomes the lowest, as on the machines tmux usually runs on. */
static double whole(double d) { return d>=-0x1p63 && d<0x1p63?(double)(long long)d:-0x1p63; }
char *km_format_calculate(const char *operator, const char *left, const char *right, bool real, int digits, char **why) {
    static const char *const operators[]={"+","-","*","/","%","m","==","!=",">","<",">=","<="};
    size_t kind=0; char *end; double a,b,result;
    *why=NULL;
    while(kind<KM_COUNT(operators) && strcmp(operators[kind],operator)) ++kind;
    a=strtod(left,&end);
    if(*end) { *why=km_printf("expression left side is invalid: %s",left); return NULL; }
    b=strtod(right,&end);
    if(*end) { *why=km_printf("expression right side is invalid: %s",right); return NULL; }
    if(!real) { a=whole(a); b=whole(b); }
    switch(kind) {
        case 0: result=a+b; break;
        case 1: result=a-b; break;
        case 2: result=a*b; break;
        case 3: result=a/b; break;
        case 4: case 5: result=fmod(a,b); break;
        case 6: result=fabs(a-b)<1e-9; break;
        case 7: result=fabs(a-b)>1e-9; break;
        case 8: result=a>b; break;
        case 9: result=a<b; break;
        case 10: result=a>=b; break;
        case 11: result=a<=b; break;
        default: *why=km_printf("expression has no valid operator: '%s'",operator); return NULL;
    }
    return km_printf("%.*f",digits,real?result:whole(result));
}
