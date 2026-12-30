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
#include "buffers.h"
#include "queue.h"
#include "utf8.h"
#include <string.h>

enum { LONGEST=64*1024 }; /* characters; more is ignored. Each key moves what is after it, and a paste is many keys */
#define CTRL(c) ((KmKey)(c)|KM_KEY_CTRL)
#define META(c) ((KmKey)(c)|KM_KEY_META)

static const char *const type_names[KM_PROMPT_TYPES]={"command","search"};
KmPromptType km_prompt_type(const char *name) {
    for(int i=0;i<KM_PROMPT_TYPES;++i) if(!strcmp(name,type_names[i])) return (KmPromptType)i;
    return KM_PROMPT_INVALID;
}
const char *km_prompt_type_name(KmPromptType type) {
    return type<KM_PROMPT_TYPES?type_names[type]:type==KM_PROMPT_INVALID?"invalid":"unknown";
}

/* ---- One prompt */
static void read_look(KmPromptLook *look, KmOptions *options, const char *style, const char *shape, const char *colour) {
    const KmScope none={0}; KmStyle found;
    km_options_style(options,style,&none,&found); look->cell=found.cell;
    look->style=km_strdup(km_options_string(options,style)); look->shape=(int)km_options_number(options,shape);
    km_options_style(options,colour,&none,&found); look->colour=found.cell.fg==KM_COLOUR_DEFAULT?KM_COLOUR_NONE:found.cell.fg;
}
static char *starting_text(const KmPrompt *p, const char *input) {
    const KmScope none={0}; if(!input) input="";
    if(p->flags&KM_PROMPT_NO_FORMAT) return km_strdup(input);
    KmFormat *f=km_format_new(km_target_valid(&p->scope)?&p->scope:&none);
    char *text=km_format_expand_time(f,input); km_format_free(f); return text;
}
static void set_text(KmPrompt *p, const char *text) { km_prompt_text_set(&p->text,text); p->at=p->text.count; }
KmPrompt *km_prompt_new(const KmPromptStart *start) {
    KmPrompt *p=km_alloc(sizeof(*p)); KmOptions *o=start->options;
    p->label=km_strdup(start->label); p->type=start->type; p->flags=start->flags;
    p->entered=start->entered; p->freed=start->freed; p->data=start->data;
    if(start->scope) p->scope=*start->scope;
    p->scope.client=NULL; /* it may go before the prompt does, and tmux has no client_* here either */
    p->format=km_strdup(km_options_string(o,"message-format")); p->separators=km_strdup(km_options_string(o,"word-separators"));
    p->vi=!strcmp(km_options_choice(o,"status-keys"),"vi");
    read_look(&p->looks[0],o,"message-style","prompt-cursor-style","prompt-cursor-colour");
    read_look(&p->looks[1],o,"message-command-style","prompt-command-cursor-style","prompt-command-cursor-colour");
    char *text=starting_text(p,start->input);
    if(p->flags&KM_PROMPT_INCREMENTAL) p->last=text; else { set_text(p,text); km_free(text); }
    return p;
}
void km_prompt_free(KmPrompt *p) {
    if(!p) return;
    if(p->busy) { p->freeing=true; return; } /* km_prompt_key() and the callback still use it */
    if(p->freed) p->freed(p->data);
    km_free(p->label); km_free(p->format); km_free(p->separators); km_free(p->last);
    for(size_t i=0;i<KM_COUNT(p->looks);++i) km_free(p->looks[i].style);
    km_free(p->text.items); km_free(p->killed.items); km_strings_free(&p->matches); km_free(p);
}
void km_prompt_update(KmPrompt *p, const char *label, const char *input) {
    char *copy=km_strdup(label); km_free(p->label); p->label=copy;
    char *text=starting_text(p,input); set_text(p,text); km_free(text);
    p->history=0; p->closed=false; km_strings_free(&p->matches);
}
unsigned km_prompt_flags(const KmPrompt *p) { return p->flags; }
KmPromptType km_prompt_kind(const KmPrompt *p) { return p->type; }
char *km_prompt_text(const KmPrompt *p) { return km_prompt_text_string(&p->text,0,p->text.count); }

/* True if the prompt stays open. */
static bool tell(KmPrompt *p, KmClient *c, const char *text, KmPromptKey how) {
    ++p->busy; bool done=p->entered(p->data,c,text,how); --p->busy;
    if(done) p->closed=true;
    return !done;
}
static void tell_change(KmPrompt *p, KmClient *c, char prefix) {
    char *typed=km_prompt_text(p),*text=km_printf("%c%s",prefix,typed);
    tell(p,c,text,KM_PROMPT_USED); km_free(text); km_free(typed);
}
bool km_prompt_begin(KmPrompt *p, KmClient *c) {
    if(p->flags&KM_PROMPT_INCREMENTAL) tell_change(p,c,'=');
    if(!p->freeing) return true;
    km_prompt_free(p); return false;
}

/* ---- Keys. Each means one thing to do, and vi has two sets of them. */
typedef enum { NOTHING, INSERT, LEFT, RIGHT, HOME, END, PAGE_UP, PAGE_DOWN, UP, DOWN, COMPLETE, DELETE_BEFORE, DELETE_AT,
               DELETE_ALL, DELETE_END, DELETE_WORD, WORD_NEXT, WORD_BACK, VI_NEXT, VI_END, VI_NEXT_BIG, VI_BACK_BIG,
               VI_END_BIG, PASTE, SWAP, ACCEPT, CANCEL, SEARCH_BACK, SEARCH_ON, QUOTE, TO_COMMAND } Action;
/* vi: it is the same in the insert mode of vi, which takes the others as text. */
static const struct { KmKey key; Action action; bool vi; } emacs_keys[]={
    {KM_KEY_LEFT,LEFT,true},{CTRL('b'),LEFT,false},{KM_KEY_RIGHT,RIGHT,true},{CTRL('f'),RIGHT,false},
    {KM_KEY_HOME,HOME,true},{CTRL('a'),HOME,true},{KM_KEY_END,END,true},{CTRL('e'),END,true},
    {KM_KEY_UP,UP,true},{CTRL('p'),UP,true},{KM_KEY_DOWN,DOWN,true},{CTRL('n'),DOWN,true},
    {KM_KEY_PPAGE,PAGE_UP,false},{KM_KEY_NPAGE,PAGE_DOWN,false},{'\t',COMPLETE,true},
    {KM_KEY_BACKSPACE,DELETE_BEFORE,true},{CTRL('h'),DELETE_BEFORE,true},{KM_KEY_DC,DELETE_AT,true},{CTRL('d'),DELETE_AT,false},
    {CTRL('u'),DELETE_ALL,true},{CTRL('k'),DELETE_END,true},{CTRL('w'),DELETE_WORD,true},
    {KM_KEY_RIGHT|KM_KEY_CTRL,WORD_NEXT,true},{META('f'),WORD_NEXT,false},
    {KM_KEY_LEFT|KM_KEY_CTRL,WORD_BACK,true},{META('b'),WORD_BACK,false},
    {CTRL('y'),PASTE,true},{CTRL('t'),SWAP,true},{'\r',ACCEPT,true},{'\n',ACCEPT,true},
    {27,CANCEL,false},{CTRL('['),CANCEL,false},{CTRL('c'),CANCEL,true},{CTRL('g'),CANCEL,true},
    {CTRL('r'),SEARCH_BACK,false},{CTRL('s'),SEARCH_ON,false},{CTRL('v'),QUOTE,true}};
/* insert: leaves the command mode first. */
static const struct { KmKey key; Action action; bool insert; } vi_keys[]={
    {'i',NOTHING,true},{'a',RIGHT,true},{'A',END,true},{'I',HOME,true},{'C',DELETE_END,true},{'s',DELETE_AT,true},{'S',DELETE_ALL,true},
    {'$',END,false},{'0',HOME,false},{'^',HOME,false},{'D',DELETE_END,false},{'d',DELETE_ALL,false},{'X',DELETE_BEFORE,false},
    {'x',DELETE_AT,false},{KM_KEY_DC,DELETE_AT,false},{'b',WORD_BACK,false},{'B',VI_BACK_BIG,false},{'e',VI_END,false},
    {'E',VI_END_BIG,false},{'w',VI_NEXT,false},{'W',VI_NEXT_BIG,false},{'p',PASTE,false},{'q',CANCEL,false},{CTRL('c'),CANCEL,false},
    {'h',LEFT,false},{KM_KEY_LEFT,LEFT,false},{KM_KEY_BACKSPACE,LEFT,false},{'l',RIGHT,false},{KM_KEY_RIGHT,RIGHT,false},
    {'j',DOWN,false},{KM_KEY_DOWN,DOWN,false},{'k',UP,false},{KM_KEY_UP,UP,false},
    {CTRL('h'),DELETE_BEFORE,false},{'\r',ACCEPT,false},{'\n',ACCEPT,false}};
static Action action_of(KmPrompt *p, KmKey key, bool *redraw) {
    if(p->vi && p->command_mode) {
        for(size_t i=0;i<KM_COUNT(vi_keys);++i) if(vi_keys[i].key==key) {
            if(vi_keys[i].insert) { p->command_mode=false; *redraw=true; }
            return vi_keys[i].action;
        }
        return NOTHING;
    }
    if(p->vi && (key==27 || key==CTRL('['))) return TO_COMMAND;
    for(size_t i=0;i<KM_COUNT(emacs_keys);++i)
        if(emacs_keys[i].key==key) return p->vi && !emacs_keys[i].vi?INSERT:emacs_keys[i].action;
    return INSERT;
}
static KmKey without_keypad(KmKey key) {
    static const char digits[]="/*-789+456123\r0."; /* in the order of the codes */
    return key>=KM_KEY_KP_SLASH && key<=KM_KEY_KP_PERIOD?(KmKey)digits[key-KM_KEY_KP_SLASH]:key;
}

static void insert(KmPrompt *p, const KmPromptChar *add, size_t count) {
    if(count>LONGEST || p->text.count>LONGEST-count) return;
    km_prompt_text_splice(&p->text,p->at,0,add,count); p->at+=count;
}
/* False if the key is no character. */
static bool insert_key(KmPrompt *p, KmKey key) {
    KmPromptChar c={0};
    if(key<=0x7f) { c.bytes[0]=(char)key; c.size=1; c.width=key<0x20 || key==0x7f?2:1; }
    else {
        KmCell cell; if(!km_key_is_unicode(key)) return false;
        size_t n=km_utf8_encode((uint32_t)(key&KM_KEY_CODE),c.bytes);
        if(!n || km_utf8_next_codepoint(c.bytes,n,&cell)!=n) return false;
        c.size=(uint8_t)n; c.width=cell.width;
    }
    insert(p,&c,1); return true;
}
/* What C-w took, or else the newest buffer up to the first character that cannot be typed. */
static bool paste(KmPrompt *p) {
    if(p->has_killed) { insert(p,p->killed.items,p->killed.count); return true; }
    const KmBuffer *b=km_buffers_top(); if(!b) return false;
    const char *data=(const char *)b->data; size_t n=0; KmCell cell;
    while(n<b->size && n<LONGEST) {
        size_t used=km_utf8_next_codepoint(data+n,b->size-n,&cell);
        if(used==1 && ((uint8_t)data[n]<0x20 || (uint8_t)data[n]>=0x7f)) break;
        n+=used;
    }
    char *text=km_strndup(data,n); KmPromptText add={0}; km_prompt_text_set(&add,text); km_free(text);
    insert(p,add.items,add.count); km_free(add.items); return true;
}
static void delete_word(KmPrompt *p) {
    size_t from=km_prompt_word_back(&p->text,p->at,p->separators),n=p->at-from;
    p->killed.count=0; p->has_killed=true;
    if(n) km_prompt_text_splice(&p->killed,0,0,p->text.items+from,n);
    km_prompt_text_splice(&p->text,from,n,NULL,0); p->at=from;
}
/* False at the oldest line. Past the newest one the prompt is empty. */
static bool from_history(KmPrompt *p, bool older) {
    size_t count=km_prompt_history_count(p->type);
    if(older) { if(p->history>=count) return false; ++p->history; }
    else { if(p->history>count) p->history=count; if(p->history) --p->history; }
    set_text(p,p->history?km_prompt_history_line(p->type,count-p->history):"");
    return true;
}
/* Changes the text or the place in it. False if nothing happened that INCREMENTAL should hear about. */
static bool edit(KmPrompt *p, Action action, KmKey key) {
    KmPromptText *t=&p->text;
    switch(action) {
    case INSERT: return insert_key(p,key);
    case LEFT: if(p->at) --p->at; return false;
    case RIGHT: if(p->at<t->count) ++p->at; return false;
    case HOME: p->at=0; return false;
    case END: p->at=t->count; return false;
    case UP: case DOWN: return from_history(p,action==UP);
    case COMPLETE: return km_prompt_complete(p);
    case DELETE_BEFORE: if(!p->at) return false; km_prompt_text_splice(t,--p->at,1,NULL,0); return true;
    case DELETE_AT: if(p->at==t->count) return false; km_prompt_text_splice(t,p->at,1,NULL,0); return true;
    case DELETE_ALL: t->count=p->at=0; return true;
    case DELETE_END: if(p->at==t->count) return false; t->count=p->at; return true;
    case DELETE_WORD: delete_word(p); return true;
    case WORD_NEXT: p->at=km_prompt_word_next(t,p->at,false,p->separators); return true;
    case VI_NEXT: p->at=km_prompt_word_next(t,p->at,true,p->separators); return true;
    case VI_NEXT_BIG: p->at=km_prompt_word_next(t,p->at,true,""); return true;
    case VI_END: p->at=km_prompt_word_end(t,p->at,p->separators); return true;
    case VI_END_BIG: p->at=km_prompt_word_end(t,p->at,""); return true;
    case WORD_BACK: p->at=km_prompt_word_back(t,p->at,p->separators); return true;
    case VI_BACK_BIG: p->at=km_prompt_word_back(t,p->at,""); return true;
    case PASTE: return paste(p);
    case SWAP: {
        size_t at=p->at+(p->at<t->count); if(at<2) return false;
        KmPromptChar c=t->items[at-2]; t->items[at-2]=t->items[at-1]; t->items[at-1]=c; p->at=at; return true;
    }
    case QUOTE: p->quote_next=true; return false;
    default: return false;
    }
}
static KmPromptKey finish(KmPrompt *p, KmClient *c, const char *text, bool *redraw) {
    if(!tell(p,c,text,KM_PROMPT_CLOSED)) return KM_PROMPT_CLOSED;
    *redraw=true; return KM_PROMPT_USED;
}
static KmPromptKey answer(KmPrompt *p, KmClient *c, bool *redraw) {
    char *text=km_prompt_text(p); if(*text) km_prompt_history_add(p->type,text);
    KmPromptKey how=finish(p,c,text,redraw); km_free(text); return how;
}
/* The next character as it is, for -1 and after C-v. */
static KmPromptKey take_literally(KmPrompt *p, KmClient *c, KmKey key, bool *redraw) {
    KmKey code=key&KM_KEY_CODE;
    if(code==KM_KEY_BACKSPACE) code=0x7f;
    else if(code>0x7f) { if(!km_key_is_unicode(key)) return KM_PROMPT_USED; }
    else if(key&KM_KEY_CTRL) code&=0x1f;
    p->quote_next=false;
    if(!insert_key(p,code)) return KM_PROMPT_USED;
    *redraw=true; KmPromptKey how=KM_PROMPT_USED;
    if(p->flags&KM_PROMPT_SINGLE) {
        if(p->text.count==1) { char *text=km_prompt_text(p); how=finish(p,c,text,redraw); km_free(text); }
        else { p->closed=true; how=KM_PROMPT_CLOSED; }
    }
    if(p->flags&KM_PROMPT_INCREMENTAL && !p->freeing) tell_change(p,c,'=');
    return how;
}
static KmPromptKey handle(KmPrompt *p, KmClient *c, KmKey key, bool *redraw) {
    p->closed=false; km_strings_free(&p->matches);
    if(p->flags&KM_PROMPT_KEY) { tell(p,c,km_key_name(key,false),KM_PROMPT_CLOSED); p->closed=true; return KM_PROMPT_CLOSED; }
    key=without_keypad(key&~KM_KEY_FLAGS);
    if(p->flags&KM_PROMPT_NUMERIC) {
        bool digit=key>='0' && key<='9';
        if(digit && insert_key(p,key)) *redraw=true;
        if(digit) return KM_PROMPT_USED;
        char *text=km_prompt_text(p); tell(p,c,text,KM_PROMPT_CLOSED); p->closed=true; km_free(text); return KM_PROMPT_IGNORED;
    }
    if(p->flags&KM_PROMPT_SINGLE || p->quote_next) return take_literally(p,c,key,redraw);

    Action action=action_of(p,key,redraw); bool incremental=(p->flags&KM_PROMPT_INCREMENTAL)!=0; char prefix='=';
    if(action==NOTHING) return KM_PROMPT_USED;
    if(action==TO_COMMAND) { p->command_mode=true; if(p->at) --p->at; *redraw=true; return KM_PROMPT_USED; }
    /* C-b and C-p edit where the arrows move something else. The vi keys count as arrows. */
    bool arrow=!(key&KM_KEY_CTRL) && (action==UP || action==DOWN || action==PAGE_UP || action==PAGE_DOWN ||
        ((action==LEFT || action==RIGHT) && !(p->flags&KM_PROMPT_EDIT_ARROWS)));
    if(incremental && arrow) {
        char *text=km_prompt_text(p); bool open=tell(p,c,text,KM_PROMPT_MOVED); km_free(text);
        return open?KM_PROMPT_MOVED:KM_PROMPT_CLOSED;
    }
    if(action==ACCEPT) return answer(p,c,redraw);
    if(action==CANCEL || (action==DELETE_BEFORE && p->flags&KM_PROMPT_BACKSPACE_EXIT && !p->text.count)) return finish(p,c,NULL,redraw);
    if(action==PAGE_UP || action==PAGE_DOWN) return KM_PROMPT_USED;
    bool changed;
    if(action==SEARCH_BACK || action==SEARCH_ON) {
        if((changed=incremental)) { if(p->text.count) prefix=action==SEARCH_BACK?'-':'+'; else set_text(p,p->last); }
    } else { changed=edit(p,action,key); if(action==INSERT && !changed) return KM_PROMPT_USED; }
    *redraw=true;
    if(changed && incremental) tell_change(p,c,prefix);
    return KM_PROMPT_USED;
}
static KmPromptResult result(KmPrompt *p, KmPromptKey how, bool redraw) {
    if(p->freeing && !p->busy) { km_prompt_free(p); return (KmPromptResult){.key=how,.gone=true}; }
    return (KmPromptResult){.key=how,.redraw=redraw,.closed=p->closed};
}
KmPromptResult km_prompt_key(KmPrompt *p, KmClient *c, KmKey key) {
    bool redraw=false; KmPromptKey how=handle(p,c,key,&redraw); return result(p,how,redraw);
}

/* ---- Mouse */
/* A match that was clicked goes into the text. False if there is none here. */
static bool choose(KmPrompt *p, unsigned x, const KmPromptPlace *at, bool *redraw) {
    char *text=km_prompt_matches_text(p); if(!text) return false;
    unsigned width=km_utf8_string_width(text),room=at->x+at->width-at->cursor,start=at->cursor+1; km_free(text);
    if(x<at->cursor || x-at->cursor>=(width<room?width:room)) return false;
    for(size_t i=0;i<p->matches.count;++i) {
        unsigned end=start+km_utf8_string_width(p->matches.items[i]);
        if(x>=start && x<end) {
            char *word=km_printf("%s ",p->matches.items[i]);
            if(km_prompt_replace_word(p,word)) { km_strings_free(&p->matches); *redraw=true; }
            km_free(word); break;
        }
        start=end+1;
    }
    return true;
}
KmPromptResult km_prompt_mouse(KmPrompt *p, KmClient *c, unsigned x, unsigned area, unsigned width) {
    (void)c; bool redraw=false;
    if(x<area || x-area>=width) return (KmPromptResult){.key=KM_PROMPT_IGNORED,.closed=p->closed};
    KmPromptPlace at; km_prompt_place(p,area,width,&at,NULL,NULL);
    if(at.input_width && !choose(p,x,&at,&redraw)) {
        unsigned target=at.offset+(x>at.input?x-at.input:0),passed=0; size_t i=0;
        while(i<p->text.count && passed<target) passed+=p->text.items[i++].width;
        if(i!=p->at) { p->at=i; km_strings_free(&p->matches); redraw=true; }
    }
    return result(p,KM_PROMPT_USED,redraw);
}
