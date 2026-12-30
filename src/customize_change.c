/* SPDX-License-Identifier: ISC */
/* What each key does and the questions follow window-customize.c in tmux 3.8a:
 *
 * Copyright (c) 2020 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "customize.h"
#include "config.h"
#include "editor.h"
#include "events.h"
#include <ctype.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* The keys of customize-mode that change something. Between a question and its answer, or while an editor is
 * open, the thing can go away or be replaced; every change looks it up again. */

static KM_PRINTF(2,3) void tell(KmClient *c, const char *format, ...) {
    if(!c) return;
    va_list ap; va_start(ap,format); char *text=km_vprintf(format,ap); va_end(ap);
    km_client_message(c,-1,text); c->message_ignore_styles=true; km_free(text);
}
static void complain(KmClient *c, char *error) { if(error) { *error=(char)toupper((unsigned char)*error); tell(c,"%s",error); km_free(error); } }
static bool again(const Customize *d) { km_tree_build(d->tree); km_tree_draw(d->tree); return true; }
/* A question about a copy of this item, which goes with it. */
static void ask(CustomItem *copy, KmClient *c, char *label, const char *input, KmPromptInput *entered) {
    km_tree_prompt(copy->mode->tree,c,label,input,KM_PROMPT_COMMAND,KM_PROMPT_NO_FORMAT,entered,custom_free,copy); km_free(label);
}

/* ---- New values. False and *error, which can stay NULL, if it did not work. */
static bool set_option(const CustomItem *item, const char *text, char **error) {
    KmOptions *owner=custom_valid(item,NULL)?custom_owner(item->options,item->name):NULL; if(!owner) return false;
    const KmOption *o=km_options_get_only(owner,item->name); const KmOptionEntry *entry=km_option_entry(o); char *name;
    if(entry && entry->flags&KM_OPTION_ARRAY) {
        char number[16]; const char *key=item->key;
        for(int i=0;!key && i<INT_MAX;++i) { snprintf(number,sizeof(number),"%d",i); if(!km_option_has(o,number)) key=number; }
        name=km_printf("%s[%s]",item->name,key);
    } else { name=km_strdup(item->name); owner=item->options; }
    bool good=km_options_set(owner,name,text,false,error); km_free(name);
    if(good && item->hook && *item->name=='@') km_event_add_user(item->name);
    return good;
}
static bool set_command(const CustomItem *item, const char *text, char **error) {
    KmBinding *binding=custom_binding(item); if(!binding) return false;
    KmConfigLoad how={0}; KmCommandList *commands=km_text_commands(text,&how,error); if(!commands) return false;
    km_commands_free(binding->commands); binding->commands=commands; return true;
}
static bool set_note(const CustomItem *item, const char *text) {
    KmBinding *binding=custom_binding(item); if(!binding) return false;
    km_free(binding->note); binding->note=*text?km_strdup(text):NULL; return true;
}
static bool set_variable(const CustomItem *item, const char *text) {
    const char *old; bool hidden=item->hidden; if(!custom_valid(item,NULL)) return false;
    km_environ_find(item->environ,item->name,&old,&hidden); km_environ_set(item->environ,item->name,text,hidden); return true;
}

/* ---- Answers */
static bool answered(void *data, KmClient *c, const char *text, KmPromptKey how) {
    const CustomItem *item=data; char *error=NULL; bool good=false; (void)how;
    if(!text || (!*text && item->kind!=CUSTOM_ENVIRONMENT)) return true;
    switch(item->kind) {
    case CUSTOM_OPTION: good=set_option(item,text,&error); break;
    case CUSTOM_ENVIRONMENT: good=set_variable(item,text); break;
    case CUSTOM_KEY: good=item->part==CUSTOM_NOTE?set_note(item,text):set_command(item,text,&error); break;
    }
    if(!good) { complain(c,error); return true; }
    return again(item->mode);
}
static bool array_key_entered(void *data, KmClient *c, const char *text, KmPromptKey how) {
    const CustomItem *item=data; char *error=NULL; (void)how;
    if(!text || !*text || !custom_valid(item,NULL)) return true;
    KmOptions *owner=custom_owner(item->options,item->name); const KmOption *o=owner?km_options_get_only(owner,item->name):NULL;
    if(!o || km_option_has(o,text)) return true;
    char *value=km_option_text(o,item->key,false),*name=km_printf("%s[%s]",item->name,text),*old=km_printf("%s[%s]",item->name,item->key);
    bool good=km_options_set(owner,name,value,false,&error);
    if(good && !km_options_unset(owner,old,&error)) { km_free(error); error=NULL; }
    km_free(value); km_free(name); km_free(old);
    if(!good) { complain(c,error); return true; }
    return again(item->mode);
}
/* Splits "FIRST REST". Returns FIRST, which the caller frees, or NULL if one is missing. */
static char *first_word(const char *text, const char **rest) {
    size_t n=strcspn(text," \t"); *rest=text+n+strspn(text+n," \t"); return n && **rest?km_strndup(text,n):NULL;
}
static bool new_option_entered(void *data, KmClient *c, const char *text, KmPromptKey how) {
    const CustomItem *item=data; const char *value; char *key=NULL; bool ambiguous; (void)how;
    if(!text || !*text || !custom_valid(item,NULL)) return true;
    char *word=first_word(text,&value); if(!word) { tell(c,"User option must be @name value"); return true; }
    char *name=km_option_match(word,&key,&ambiguous); km_free(word);
    if(!name || *name!='@' || key) tell(c,"User %s name must start with @",item->hook?"hook":"option");
    else {
        km_options_set_string(item->options,name,value); if(item->hook) km_event_add_user(name);
        again(item->mode);
    }
    km_free(name); km_free(key); return true;
}
static bool new_variable_entered(void *data, KmClient *c, const char *text, KmPromptKey how) {
    const CustomItem *item=data; const char *equals; (void)how;
    if(!text || !*text || !custom_valid(item,NULL)) return true;
    equals=strchr(text,'=');
    if(*text=='-') {
        if(!text[1] || equals) { tell(c,"Bad environment variable: %s",text); return true; }
        km_environ_clear(item->environ,text+1);
    } else {
        if(!equals || equals==text) { tell(c,"Environment variable must be NAME=value"); return true; }
        km_environ_put(item->environ,text,false);
    }
    return again(item->mode);
}
static bool new_key_entered(void *data, KmClient *c, const char *text, KmPromptKey how) {
    const CustomItem *item=data; const char *command; char *error=NULL; (void)how;
    if(!text || !*text) return true;
    char *word=first_word(text,&command); if(!word) { tell(c,"Key binding must be key command"); return true; }
    KmKey key=km_key_parse(word);
    if(key==KM_KEY_NONE || key==KM_KEY_UNKNOWN) { tell(c,"Unknown key: %s",word); km_free(word); return true; }
    km_free(word);
    KmConfigLoad load={0}; KmCommandList *commands=km_text_commands(command,&load,&error);
    if(!commands) { complain(c,error); return true; }
    km_bindings_add(item->table,key,NULL,false,commands); return again(item->mode);
}

/* ---- Questions */
static void ask_new(Customize *d, KmClient *c) {
    static const struct { const char *title; CustomKind kind; CustomScope scope; bool hook; } sections[]={
        {"Server Options",CUSTOM_OPTION,CUSTOM_SERVER,false},{"Session Options",CUSTOM_OPTION,CUSTOM_SESSION,false},
        {"Window & Pane Options",CUSTOM_OPTION,CUSTOM_PANE,false},{"Session Hooks",CUSTOM_OPTION,CUSTOM_SESSION,true},
        {"Window & Pane Hooks",CUSTOM_OPTION,CUSTOM_PANE,true},{"Global Environment",CUSTOM_ENVIRONMENT,CUSTOM_ALL_SESSIONS,false},
        {"Session Environment",CUSTOM_ENVIRONMENT,CUSTOM_SESSION,false}};
    const char *name=km_tree_current_name(d->tree); KmScope place=custom_place(d); if(!name) return;
    CustomItem item={.mode=d};
    if(!strncmp(name,"Key Table - ",12)) {
        item.kind=CUSTOM_KEY; item.table=(char *)(uintptr_t)(name+12); CustomItem *copy=custom_copy(&item);
        ask(copy,c,km_printf("New key in %s: ",copy->table),"",new_key_entered); return;
    }
    for(size_t i=0;i<KM_COUNT(sections);++i) {
        if(strcmp(name,sections[i].title)) continue;
        item.kind=sections[i].kind; item.scope=sections[i].scope; item.hook=sections[i].hook;
        if(item.kind==CUSTOM_OPTION) {
            item.options=custom_options(item.scope,&place);
            ask(custom_copy(&item),c,km_printf("New user %s: ",item.hook?"hook":"option"),"@",new_option_entered);
        } else {
            item.environ=custom_environ(item.scope,&place); ask(custom_copy(&item),c,km_strdup("New environment: "),"",new_variable_entered);
        }
        return;
    }
}
static void ask_key(const CustomItem *item, KmClient *c) {
    KmBinding *binding=custom_binding(item); if(!binding || item->part==CUSTOM_WHOLE) return;
    if(item->part==CUSTOM_REPEAT) { binding->repeat=!binding->repeat; return; }
    char *value=item->part==CUSTOM_NOTE?km_strdup(binding->note?binding->note:""):km_commands_print(binding->commands,false);
    ask(custom_copy(item),c,km_printf("(%s) ",km_key_name(item->bound,false)),value,answered); km_free(value);
}
static void ask_variable(const CustomItem *item, KmClient *c, bool global) {
    KmScope place; const char *value; bool hidden;
    if(!custom_valid(item,&place) || !km_environ_find(item->environ,item->name,&value,&hidden)) return;
    CustomItem *copy=custom_copy(item); copy->hidden=hidden; char *old=km_strdup(value?value:"");
    if(global) { copy->scope=CUSTOM_ALL_SESSIONS; copy->environ=km_server.environ; }
    char *where=custom_scope_text(copy->scope==CUSTOM_ALL_SESSIONS?CUSTOM_NOWHERE:copy->scope,&place);
    ask(copy,c,km_printf("(%s%s%s) ",item->name,*where?", for ":", global",where),old,answered); km_free(where); km_free(old);
}
/* Where s, w and S put a value that comes from somewhere else. */
static CustomScope scope_for(CustomScope now, bool global, bool pane) {
    switch(now) {
    case CUSTOM_ALL_SESSIONS: case CUSTOM_SESSION: return global?CUSTOM_ALL_SESSIONS:CUSTOM_SESSION;
    case CUSTOM_ALL_WINDOWS: case CUSTOM_WINDOW: case CUSTOM_PANE: return global?CUSTOM_ALL_WINDOWS:pane?CUSTOM_PANE:CUSTOM_WINDOW;
    case CUSTOM_NOWHERE: case CUSTOM_SERVER: break;
    }
    return now;
}
static void ask_option(const CustomItem *item, KmClient *c, bool global, bool pane) {
    KmScope place; if(!custom_valid(item,&place)) return;
    const KmOption *o=km_options_get(item->options,item->name); if(!o) return;
    const KmOptionEntry *entry=km_option_entry(o); bool array=entry && entry->flags&KM_OPTION_ARRAY;
    if(entry && !(entry->scope&KM_SCOPE_PANE)) pane=false;
    CustomScope scope=array?item->scope:scope_for(item->scope,global,pane); KmOptions *options=custom_options(scope,&place);
    if(!options) return;
    if(entry && (entry->type==KM_OPTION_FLAG || entry->type==KM_OPTION_CHOICE)) {
        int64_t now=km_options_number(options,item->name);
        km_options_set_number(options,item->name,entry->type==KM_OPTION_FLAG?!now:entry->choices[now+1]?now+1:0); return;
    }
    char *where=custom_scope_text(scope,&place),*value=km_option_text(o,item->key,false),*label;
    const char *space=*where?", for ":scope==CUSTOM_SERVER?"":", global";
    if(array) label=km_printf("(%s[%s]%s%s) ",item->name,item->key?item->key:"+",space,where); else label=km_printf("(%s%s%s) ",item->name,space,where);
    CustomItem *copy=custom_copy(item); copy->scope=scope; copy->options=options;
    ask(copy,c,label,value,answered); km_free(where); km_free(value);
}
static void ask_array_key(const CustomItem *item, KmClient *c) {
    if(item->key && custom_valid(item,NULL)) ask(custom_copy(item),c,km_printf("(%s[%s]) ",item->name,item->key),item->key,array_key_entered);
}

/* ---- Unsetting and defaults */
static bool is_current(const CustomItem *item) {
    const CustomItem *now=km_tree_current(item->mode->tree);
    return now && (now==item || (item->kind==CUSTOM_KEY && now->kind==CUSTOM_KEY && now->bound==item->bound && !strcmp(now->table,item->table)));
}
static void unset(KmOptions *options, const char *name, const char *key) {
    char *text=key?km_printf("%s[%s]",name,key):km_strdup(name),*error=NULL;
    if(!km_options_unset(options,text,&error)) km_free(error);
    km_free(text);
}
static void unset_item(const CustomItem *item) {
    KmOptions *owner; const char *value; bool hidden;
    switch(item->kind) {
    case CUSTOM_KEY:
        if(!custom_binding(item)) return;
        if(is_current(item)) km_tree_up(item->mode->tree);
        km_bindings_remove(item->table,item->bound); break;
    case CUSTOM_ENVIRONMENT:
        if(!custom_valid(item,NULL) || !km_environ_find(item->environ,item->name,&value,&hidden)) return;
        if(is_current(item)) km_tree_up(item->mode->tree);
        km_environ_remove(item->environ,item->name); break;
    case CUSTOM_OPTION:
        if(!custom_valid(item,NULL) || !(owner=custom_owner(item->options,item->name))) return;
        if(item->key && is_current(item)) km_tree_up(item->mode->tree);
        unset(owner,item->name,item->key); break;
    }
}
static void reset_item(const CustomItem *item) {
    if(item->kind==CUSTOM_KEY) {
        const KmBinding *binding=custom_binding(item),*old=km_bindings_default(item->table,item->bound);
        if(!binding || (old && old->commands==binding->commands)) return;
        if(!old && is_current(item)) km_tree_up(item->mode->tree);
        km_bindings_reset(item->table,item->bound);
    } else if(item->kind==CUSTOM_OPTION && !item->key && custom_valid(item,NULL)) {
        /* A change can give the windows another size, which makes the list again and frees the item. */
        char *name=km_strdup(item->name);
        for(KmOptions *options=item->options,*next;options;options=next) {
            next=km_options_parent(options); if(km_options_get_only(options,name)) unset(options,name,NULL);
        }
        km_free(name);
    }
}
static void change(void *data, void *value, KmClient *c, KmKey key) { const Customize *d=data; (void)c; (void)key; if(d->resets) reset_item(value); else unset_item(value); }
static bool yes(const char *text) { return text && tolower((unsigned char)*text)=='y' && !text[1]; }
static bool change_current(void *data, KmClient *c, const char *text, KmPromptKey how) {
    Customize *d=data; void *item=km_tree_current(d->tree); (void)how;
    if(yes(text) && item) { change(d,item,c,KM_KEY_NONE); again(d); }
    return true;
}
static bool change_tagged(void *data, KmClient *c, const char *text, KmPromptKey how) {
    const Customize *d=data; (void)how;
    if(yes(text)) { km_tree_each_tagged(d->tree,change,c,KM_KEY_NONE,false); again(d); }
    return true;
}
static void ask_change(Customize *d, KmClient *c, bool resets, char *label, KmPromptInput *entered) {
    d->resets=resets; km_tree_prompt(d->tree,c,label,"",KM_PROMPT_COMMAND,KM_PROMPT_SINGLE|KM_PROMPT_NO_FORMAT|d->accept,entered,NULL,NULL); km_free(label);
}

/* ---- The editor */
typedef struct CustomEdit { uint32_t tree; CustomItem *item; } Edit;
static void free_edit(Edit *edit) { custom_free(edit->item); km_free(edit); }
void custom_edit_cancel(Customize *d) {
    if(!d->editor) return;
    km_editor_cancel(d->editor); free_edit(d->edit); d->editor=0; d->edit=NULL;
}
/* A flag or a choice has nothing to edit. */
static bool editable(const CustomItem *item) {
    const KmOption *o=custom_valid(item,NULL)?km_options_get(item->options,item->name):NULL; const KmOptionEntry *entry=o?km_option_entry(o):NULL;
    return o && !(entry && (entry->type==KM_OPTION_FLAG || entry->type==KM_OPTION_CHOICE));
}
static void edited(void *data, const char *text, size_t size) {
    Edit *edit=data; KmTree *tree=km_tree_find(edit->tree); Customize *d=tree?km_tree_data(tree):NULL; const CustomItem *item=edit->item;
    if(d) { d->editor=0; d->edit=NULL; }
    if(d && text && size) {
        if(text[size-1]=='\n') --size;
        char *value=km_strndup(text,size),*error=NULL; bool good=false;
        switch(item->kind) {
        case CUSTOM_OPTION: good=!editable(item) || set_option(item,value,&error); break;
        case CUSTOM_ENVIRONMENT: good=set_variable(item,value); break;
        case CUSTOM_KEY: good=item->part==CUSTOM_NOTE?set_note(item,value):set_command(item,value,&error); break;
        }
        km_free(error); km_free(value); if(good) km_tree_build(d->tree);
    }
    if(d) km_tree_draw(d->tree); /* without "WAITING" */
    free_edit(edit);
}
static void start_edit(Customize *d, const CustomItem *item, KmClient *c) {
    char *text=NULL; const char *value; bool hidden; const KmBinding *binding;
    if(d->editor || !item) return;
    switch(item->kind) {
    case CUSTOM_OPTION: if(editable(item)) text=km_option_text(km_options_get(item->options,item->name),item->key,false); break;
    case CUSTOM_ENVIRONMENT:
        if(custom_valid(item,NULL) && km_environ_find(item->environ,item->name,&value,&hidden) && value) text=km_strdup(value);
        break;
    case CUSTOM_KEY:
        if(!(binding=custom_binding(item))) break;
        if(item->part==CUSTOM_COMMAND) text=km_commands_print(binding->commands,false);
        else if(item->part==CUSTOM_NOTE) text=km_strdup(binding->note?binding->note:"");
        break;
    }
    if(!text) return;
    Edit *edit=km_alloc(sizeof(*edit)); *edit=(Edit){km_tree_id(d->tree),custom_copy(item)};
    d->editor=km_editor_open(c,*text?text:"\n",*text?strlen(text):1,edited,edit); km_free(text);
    if(d->editor) d->edit=edit; else free_edit(edit);
}

bool custom_key(void *data, KmClient *c, KmKey key, const KmMouse *m, unsigned x, bool finished) {
    /* A copy: a new value can give the windows another size, which makes the list again and frees its items. */
    Customize *d=data; const CustomItem *now=km_tree_current(d->tree); CustomItem *item=now?custom_copy(now):NULL; unsigned tagged=km_tree_tagged(d->tree); (void)m; (void)x;
    bool option=item && item->kind==CUSTOM_OPTION,variable=item && item->kind==CUSTOM_ENVIRONMENT;
    switch(key) {
    case 'e': start_edit(d,item,c); break;
    case 'a': if(option) ask_array_key(item,c); break;
    case '\r': case 's':
        if(!item) ask_new(d,c); else if(option) ask_option(item,c,false,true); else if(variable) ask_variable(item,c,false); else ask_key(item,c);
        km_tree_build(d->tree); break;
    case 'w': if(option) { ask_option(item,c,false,false); km_tree_build(d->tree); } break;
    case 'S': case 'W':
        if(option) ask_option(item,c,true,false); else if(variable) ask_variable(item,c,true);
        if(option || variable) km_tree_build(d->tree);
        break;
    case 'd': if(item && !variable && !item->key) ask_change(d,c,true,km_printf("Reset %s to default? ",item->name),change_current); break;
    case 'D': if(tagged) ask_change(d,c,true,km_printf("Reset %u tagged to default? ",tagged),change_tagged); break;
    case 'u':
        if(item) ask_change(d,c,false,item->key?km_printf("Unset %s[%s]? ",item->name,item->key):km_printf("Unset %s? ",item->name),change_current);
        break;
    case 'U': if(tagged) ask_change(d,c,false,km_printf("Unset %u tagged? ",tagged),change_tagged); break;
    case 'H': d->hide_global=!d->hide_global; km_tree_build(d->tree); break;
    case 'C': d->hide_default=!d->hide_default; km_tree_build(d->tree); break;
    }
    custom_free(item);
    return finished;
}
