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
#include "utf8.h"
#include <string.h>

/* The text of a prompt and its words. */

static size_t read_char(const char *s, size_t n, KmPromptChar *out) {
    KmCell cell; size_t used=km_utf8_next_codepoint(s,n,&cell);
    *out=(KmPromptChar){.size=cell.size,.width=cell.width};
    memcpy(out->bytes,cell.text,cell.size<sizeof(out->bytes)?cell.size:sizeof(out->bytes));
    if(km_prompt_is_control(out)) out->width=1; /* what tmux counts for text that was not typed */
    return used;
}
void km_prompt_text_splice(KmPromptText *t, size_t at, size_t removed, const KmPromptChar *add, size_t count) {
    size_t after=t->count-at-removed,total=at+count+after;
    if(total>t->capacity) { t->capacity=total+total/2+16; t->items=km_realloc(t->items,t->capacity,sizeof(*t->items)); }
    if(after) memmove(t->items+at+count,t->items+at+removed,after*sizeof(*t->items));
    if(count) memcpy(t->items+at,add,count*sizeof(*add));
    t->count=total;
}
void km_prompt_text_set(KmPromptText *t, const char *text) {
    size_t left=strlen(text); KmPromptText made={0};
    if(left) made.items=km_realloc(NULL,made.capacity=left,sizeof(*made.items));
    while(left) { size_t used=read_char(text,left,&made.items[made.count++]); text+=used; left-=used; }
    km_free(t->items); *t=made;
}
char *km_prompt_text_string(const KmPromptText *t, size_t from, size_t to) {
    KmBuf out={0};
    for(size_t i=from;i<to && i<t->count;++i) km_buf_add(&out,t->items[i].bytes,t->items[i].size);
    return km_buf_take(&out);
}
unsigned km_prompt_text_width(const KmPromptText *t, size_t to) {
    unsigned width=0;
    for(size_t i=0;i<to && i<t->count;++i) width+=t->items[i].width;
    return width;
}

/* Words are made of separators only or of none, and end at spaces. Past the end there is neither. */
static bool is_space(const KmPromptText *t, size_t i) {
    return i<t->count && t->items[i].size==1 && t->items[i].bytes[0]==' ';
}
static bool is_separator(const KmPromptText *t, size_t i, const char *separators) {
    return i<t->count && t->items[i].size==1 && t->items[i].width==1 && strchr(separators,t->items[i].bytes[0]);
}
size_t km_prompt_word_next(const KmPromptText *t, size_t at, bool vi, const char *separators) {
    if(!vi) while(is_space(t,at)) ++at;
    if(at>=t->count) return t->count;
    bool kind=is_separator(t,at,separators) && !is_space(t,at);
    do {
        if(is_space(t,++at)) {
            if(vi) while(is_space(t,at)) ++at; /* vi goes to the next word, emacs stops after this one */
            break;
        }
    } while(at<t->count && is_separator(t,at,separators)==kind);
    return at;
}
size_t km_prompt_word_end(const KmPromptText *t, size_t at, const char *separators) {
    if(at>=t->count) return at;
    do if(++at==t->count) return at; while(is_space(t,at));
    bool kind=is_separator(t,at,separators);
    do ++at; while(at<t->count && !is_space(t,at) && is_separator(t,at,separators)==kind);
    return at-1;
}
size_t km_prompt_word_back(const KmPromptText *t, size_t at, const char *separators) {
    while(at && is_space(t,--at));
    bool kind=is_separator(t,at,separators);
    while(at && !is_space(t,at-1) && is_separator(t,at-1,separators)==kind) --at;
    return at;
}
