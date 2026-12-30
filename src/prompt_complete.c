/* SPDX-License-Identifier: ISC
 *
 * Follows prompt.c of tmux 3.8a.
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
#include "prompt_internal.h"
#include "queue.h"
#include "utf8.h"
#include <stdlib.h>
#include <string.h>

/* What Tab does: the names of commands, aliases, options and layouts. */

static void add(KmStrings *list, const char *word, size_t n, const char *start) {
    size_t length=strlen(start);
    if(n<length || strncmp(word,start,length)) return;
    for(size_t i=0;i<list->count;++i) if(strlen(list->items[i])==n && !strncmp(list->items[i],word,n)) return;
    km_strings_take(list,km_strndup(word,n));
}
static int compare(const void *a, const void *b) { return strcmp(*(char *const *)a,*(char *const *)b); }
/* Only a command can be the first word. */
static KmStrings find(const char *start, bool first) {
    static const char *const layouts[]={"even-horizontal","even-vertical","main-horizontal","main-horizontal-mirrored",
                                        "main-vertical","main-vertical-mirrored","tiled"};
    KmStrings list={0};
    for(size_t i=0;i<km_command_count;++i) add(&list,km_command_table[i]->name,strlen(km_command_table[i]->name),start);
    const KmOption *aliases=km_options_get_only(km_server.options,"command-alias");
    for(const char *key=aliases?km_option_next(aliases,NULL):NULL;key;key=km_option_next(aliases,key)) {
        const char *alias=km_option_item(aliases,key),*end=alias?strchr(alias,'='):NULL;
        if(end) add(&list,alias,(size_t)(end-alias),start);
    }
    if(!first) {
        for(size_t i=0;i<km_option_count;++i) if(!(km_option_table[i].flags&KM_OPTION_OWN)) add(&list,km_option_table[i].name,strlen(km_option_table[i].name),start);
        for(size_t i=0;i<KM_COUNT(layouts);++i) add(&list,layouts[i],strlen(layouts[i]),start);
    }
    if(list.count) qsort(list.items,list.count,sizeof(*list.items),compare);
    return list;
}
static size_t common(const KmStrings *list) {
    size_t n=strlen(list->items[0]);
    for(size_t i=1;i<list->count;++i) { size_t same=0; while(same<n && list->items[0][same]==list->items[i][same]) ++same; n=same; }
    return n;
}
static bool space_at(const KmPromptText *t, size_t i) { return i<t->count && t->items[i].size==1 && t->items[i].bytes[0]==' '; }
/* The word the cursor is in or just after. */
static bool find_word(const KmPrompt *p, size_t *from, size_t *to) {
    const KmPromptText *t=&p->text; size_t at=p->at?p->at-1:0;
    *from=*to=at;
    while(*from && !space_at(t,*from)) --*from;
    while(space_at(t,*from)) ++*from;
    while(*to<t->count && !space_at(t,*to)) ++*to;
    while(*to && space_at(t,*to)) --*to;
    if(*to<t->count) ++*to;
    return *to>=*from;
}
bool km_prompt_replace_word(KmPrompt *p, const char *word) {
    size_t from,to; if(!find_word(p,&from,&to)) return false;
    KmPromptText with={0}; km_prompt_text_set(&with,word);
    km_prompt_text_splice(&p->text,from,to-from,with.items,with.count); p->at=from+with.count;
    km_free(with.items);
    return true;
}
bool km_prompt_complete(KmPrompt *p) {
    enum { LONGEST=64 }; /* tmux leaves longer words alone */
    size_t from,to; if(p->type!=KM_PROMPT_COMMAND || !find_word(p,&from,&to)) return false;
    char *word=km_prompt_text_string(&p->text,from,to); bool changed=false;
    if(*word && strlen(word)<LONGEST) {
        KmStrings list=find(word,!from);
        char *with=!list.count?NULL:list.count==1?km_printf("%s ",list.items[0]):km_strndup(list.items[0],common(&list));
        if(with && strcmp(with,word)) changed=km_prompt_replace_word(p,with);
        else if(list.count>1) { p->matches=list; list=(KmStrings){0}; }
        km_free(with); km_strings_free(&list);
    }
    km_free(word); return changed;
}
char *km_prompt_matches_text(const KmPrompt *p) {
    if(!p->matches.count || p->at!=p->text.count) return NULL;
    KmBuf out={0};
    for(size_t i=0;i<p->matches.count;++i) { km_buf_add_byte(&out,' '); km_buf_add_string(&out,p->matches.items[i]); }
    return km_buf_take(&out);
}
