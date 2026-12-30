/* SPDX-License-Identifier: ISC */
/* What is listed, in which order, and the texts follow window-customize.c in tmux 3.8a:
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
#include "editor.h"
#include "events.h"
#include <string.h>

/* customize-mode: every option, hook, environment variable and key binding. */

KmScope custom_place(const Customize *d) { return km_target_valid(&d->from)?d->from:km_scope(NULL,NULL,NULL,d->pane); }
KmOptions *custom_options(CustomScope scope, const KmScope *place) {
    switch(scope) {
    case CUSTOM_SERVER: return km_server.options;
    case CUSTOM_ALL_SESSIONS: return km_server.session_options;
    case CUSTOM_SESSION: return place->session?place->session->options:NULL;
    case CUSTOM_ALL_WINDOWS: return km_server.window_options;
    case CUSTOM_WINDOW: return place->winlink?place->winlink->window->options:NULL;
    case CUSTOM_PANE: return place->pane?place->pane->options:NULL;
    case CUSTOM_NOWHERE: break;
    }
    return NULL;
}
KmEnviron *custom_environ(CustomScope scope, const KmScope *place) {
    return scope==CUSTOM_ALL_SESSIONS?km_server.environ:scope==CUSTOM_SESSION && place->session?place->session->environ:NULL;
}
bool custom_valid(const CustomItem *item, KmScope *place) {
    KmScope now=custom_place(item->mode); if(place) *place=now;
    if(item->kind==CUSTOM_ENVIRONMENT) return item->environ && item->environ==custom_environ(item->scope,&now);
    return item->options && item->options==custom_options(item->scope,&now);
}
KmBinding *custom_binding(const CustomItem *item) { return km_bindings_table(item->table)?km_bindings_find(item->table,item->bound):NULL; }
KmOptions *custom_owner(KmOptions *options, const char *name) {
    while(options && !km_options_get_only(options,name)) options=km_options_parent(options);
    return options;
}
char *custom_scope_text(CustomScope scope, const KmScope *place) {
    if(scope==CUSTOM_PANE && place->pane) return km_printf("pane %d",km_window_pane_index(place->pane->window,place->pane));
    if(scope==CUSTOM_SESSION && place->session) return km_printf("session %s",place->session->name);
    if(scope==CUSTOM_WINDOW && place->winlink) return km_printf("window %d",place->winlink->index);
    return km_strdup("");
}
static bool user_hook(const char *name) { return *name=='@' && km_event_is_user(name); }
bool custom_is_hook(const KmOption *o) {
    const KmOptionEntry *entry=km_option_entry(o);
    return (entry && entry->flags&KM_OPTION_HOOK) || km_option_data(o) || user_hook(km_option_name(o));
}
static char *copy(const char *text) { return text?km_strdup(text):NULL; }
CustomItem *custom_copy(const CustomItem *from) {
    CustomItem *item=km_alloc(sizeof(*item)); *item=*from;
    item->name=copy(from->name); item->key=copy(from->key); item->table=copy(from->table); return item;
}
void custom_free(void *value) { CustomItem *item=value; if(!item) return; km_free(item->name); km_free(item->key); km_free(item->table); km_free(item); }

/* ---- The list */
typedef struct {
    Customize *mode; KmFormat *format; const char *filter; KmScope place;
    KmOptions *defaults;             /* only to see what has changed */
    KmTreeItem *top; unsigned count; bool hooks,global; /* what kind of section it is */
} Build;
/* The same thing has the same tag each time. The highest bit keeps them away from those of the sections. */
static uint64_t tag_of(const void *set, const char *name, const char *key, unsigned part) {
    uint64_t hash=14695981039346656037u; const char *texts[]={name,key?key:"",key?"[":""};
    for(unsigned i=0;i<64;i+=8) hash=(hash^((uint64_t)(uintptr_t)set>>i&255))*1099511628211u;
    for(size_t i=0;i<KM_COUNT(texts);++i) for(const char *p=texts[i];;++p) { hash=(hash^(uint8_t)*p)*1099511628211u; if(!*p) break; }
    return ((hash^part)*1099511628211u)|1ull<<63;
}
static bool wanted(const Build *b) {
    if(!b->filter) return true;
    char *value=km_format_expand(b->format,b->filter); bool yes=km_format_true(value); km_free(value); return yes;
}
static KmTreeItem *section(const Build *b, uint64_t tag, const char *title) {
    KmTreeItem *top=km_tree_add(b->mode->tree,NULL,NULL,tag,title,NULL,false); km_tree_item_no_tag(top); return top;
}

static bool option_changed(const Build *b, const KmOption *o, const char *key) {
    const char *name=km_option_name(o); const KmOption *old=km_option_entry(o)?km_options_get_only(b->defaults,name):NULL;
    if(!old || km_option_data(o)) return true;
    if(key && !km_option_has(old,key)) return true;
    char *now=km_option_text(o,key,false),*before=km_option_text(old,key,false); bool changed=strcmp(now,before)!=0;
    km_free(now); km_free(before); return changed;
}
static void add_option(Build *b, CustomScope scope, KmOptions *owner, const KmOption *o) {
    const KmOptionEntry *entry=km_option_entry(o); const char *name=km_option_name(o); KmFormat *f=b->format; Customize *d=b->mode;
    bool array=entry && entry->flags&KM_OPTION_ARRAY,global=scope==CUSTOM_SERVER || scope==CUSTOM_ALL_SESSIONS || scope==CUSTOM_ALL_WINDOWS;
    if(custom_is_hook(o)!=b->hooks || (d->hide_global && global) || (d->hide_default && !option_changed(b,o,NULL))) return;
    char *scope_text=custom_scope_text(scope,&b->place),*watch=km_hook_watch_text(o);
    km_format_add(f,"option_name","%s",name); km_format_add(f,"option_is_global","%d",global); km_format_add(f,"option_is_array","%d",array);
    km_format_add(f,"option_is_hook","%d",entry && entry->flags&KM_OPTION_HOOK); km_format_add(f,"option_is_monitor","%d",watch!=NULL);
    km_format_add(f,"option_scope","%s",scope_text); km_format_add(f,"option_unit","%s",entry && entry->unit?entry->unit:"");
    km_format_add(f,"option_monitor","%s",watch?watch:"");
    km_free(scope_text); km_free(watch);
    /* For an array, option_value stays what it was before, as in tmux. */
    if(!array) { char *value=km_option_text(o,NULL,false); km_format_add(f,"option_value","%s",value); km_free(value); }
    if(!wanted(b)) return;
    CustomItem item={.mode=d,.kind=CUSTOM_OPTION,.scope=scope,.hook=b->hooks,.options=owner,.name=(char *)(uintptr_t)name};
    const void *set=entry?NULL:(const void *)owner; char *text=array?NULL:km_format_expand(f,d->format);
    KmTreeItem *line=km_tree_add(d->tree,b->top,custom_copy(&item),tag_of(set,name,NULL,0),name,text,false);
    km_free(text); ++b->count;
    for(const char *key=array?km_option_next(o,NULL):NULL;key;key=km_option_next(o,key)) {
        if(d->hide_default && !option_changed(b,o,key)) continue;
        char *full=km_printf("%s[%s]",name,key),*value=km_option_text(o,key,false);
        km_format_add(f,"option_name","%s",full); km_format_add(f,"option_value","%s",value);
        item.key=(char *)(uintptr_t)key; text=km_format_expand(f,d->format);
        km_tree_add(d->tree,line,custom_copy(&item),tag_of(owner,name,key,0),full,text,true); ++b->count;
        km_free(text); km_free(full); km_free(value);
    }
}
typedef struct { KmStrings names; bool user; } Names;
static void collect(void *data, KmOption *o) {
    Names *n=data; const char *name=km_option_name(o);
    if((*name=='@')!=n->user) return;
    for(size_t i=0;n->user && i<n->names.count;++i) if(!strcmp(n->names.items[i],name)) return;
    km_strings_add(&n->names,name);
}
/* Names come from the first set, and @names from all; the value from the last set that has one. */
static void add_options(Build *b, uint64_t tag, const char *title, const CustomScope *scopes, size_t n, bool hooks) {
    KmOptions *sets[3]; Names users={.user=true},all={.user=false};
    b->top=section(b,tag,title); b->count=0; b->hooks=hooks;
    for(size_t i=0;i<n;++i) if((sets[i]=custom_options(scopes[i],&b->place))) km_options_each(sets[i],collect,&users);
    km_options_each(sets[0],collect,&all);
    for(int own=0;own<2;++own) {
        const KmStrings *names=own?&all.names:&users.names;
        for(size_t i=0;i<names->count;++i) for(size_t k=n;k-->0;) {
            const KmOption *o=sets[k]?km_options_get_only(sets[k],names->items[i]):NULL;
            if(o) { add_option(b,scopes[k],sets[k],o); break; }
        }
    }
    km_strings_free(&users.names); km_strings_free(&all.names);
    if(b->mode->hide_default && !b->count) km_tree_remove(b->mode->tree,b->top);
}

static void add_variable(void *data, const char *name, const char *value, bool hidden) {
    Build *b=data; KmFormat *f=b->format; Customize *d=b->mode;
    km_format_add(f,"environment_name","%s",name); km_format_add(f,"environment_hidden","%d",hidden);
    km_format_add(f,"environment_removed","%d",!value); km_format_add(f,"environment_value","%s",value?value:"");
    if(!wanted(b)) return;
    CustomScope scope=b->global?CUSTOM_ALL_SESSIONS:CUSTOM_SESSION; KmEnviron *environ=custom_environ(scope,&b->place);
    CustomItem item={.mode=d,.kind=CUSTOM_ENVIRONMENT,.scope=scope,.environ=environ,.hidden=hidden,.name=(char *)(uintptr_t)name};
    char *shown=km_printf("%s%s",value?"":"-",name),*text=value?km_format_expand(f,d->format):NULL;
    km_tree_add(d->tree,b->top,custom_copy(&item),tag_of(environ,name,NULL,0),shown,text,false);
    km_free(shown); km_free(text);
}
static void add_environment(Build *b, uint64_t tag, const char *title, bool global) {
    CustomScope scope=global?CUSTOM_ALL_SESSIONS:CUSTOM_SESSION; const KmEnviron *environ=custom_environ(scope,&b->place);
    if(b->mode->hide_default || !environ) return;
    char *text=custom_scope_text(scope,&b->place); KmFormat *f=b->format;
    b->top=section(b,tag,title); b->global=global;
    km_format_add(f,"is_option","0"); km_format_add(f,"is_key","0"); km_format_add(f,"is_environment","1");
    km_format_add(f,"environment_is_global","%d",global); km_format_add(f,"environment_scope","%s",text); km_free(text);
    km_environ_each(environ,add_variable,b);
}

static bool same_text(const char *a, const char *b) { return a && b?!strcmp(a,b):a==b; }
static bool binding_changed(const KmBinding *binding) {
    const KmBinding *old=km_bindings_default(binding->table,binding->key);
    if(!old || binding->repeat!=old->repeat || !same_text(binding->note,old->note)) return true;
    char *now=km_commands_print(binding->commands,false),*before=km_commands_print(old->commands,false); bool changed=strcmp(now,before)!=0;
    km_free(now); km_free(before); return changed;
}
static void add_part(const Build *b, KmTreeItem *line, CustomItem *item, CustomPart part, const char *title, const char *value) {
    char *text=value?km_printf("#[fg=themelightgrey]#[ignore]%s",value):km_strdup(""); item->part=part;
    KmTreeItem *made=km_tree_add(b->mode->tree,line,custom_copy(item),tag_of(NULL,item->table,item->name,part),title,text,true);
    km_tree_item_draw_parent(made); km_tree_item_no_tag(made); km_free(text);
}
static void add_keys(Build *b, const char *table) {
    char *title=km_printf("Key Table - %s",table); Customize *d=b->mode; KmFormat *f=b->format=km_format_new(&b->place); b->count=0;
    b->top=section(b,tag_of(NULL,table,NULL,9),title); km_free(title);
    km_format_add(f,"is_option","0"); km_format_add(f,"is_key","1"); km_format_add(f,"is_environment","0");
    for(size_t i=0;i<km_bindings_count(table);++i) {
        const KmBinding *binding=km_bindings_at(table,i); if(d->hide_default && !binding_changed(binding)) continue;
        km_format_add(f,"key","%s",km_key_name(binding->key,false));
        if(binding->note) km_format_add(f,"key_note","%s",binding->note);
        if(!wanted(b)) continue;
        char *name=km_strdup(km_key_name(binding->key,false)),*text=km_format_expand(f,d->format),*command=km_commands_print(binding->commands,false);
        CustomItem item={.mode=d,.kind=CUSTOM_KEY,.name=name,.table=(char *)(uintptr_t)table,.bound=binding->key};
        KmTreeItem *line=km_tree_add(d->tree,b->top,custom_copy(&item),tag_of(NULL,table,name,CUSTOM_WHOLE),text,NULL,false);
        add_part(b,line,&item,CUSTOM_COMMAND,"Command",command); add_part(b,line,&item,CUSTOM_NOTE,"Note",binding->note);
        add_part(b,line,&item,CUSTOM_REPEAT,"Repeat",binding->repeat?"on":"off");
        km_free(name); km_free(text); km_free(command); ++b->count;
    }
    km_format_free(f); b->format=NULL;
    if(d->hide_default && !b->count) km_tree_remove(d->tree,b->top);
}

static void build(void *data, const KmSort *sort, uint64_t *current, const char *filter) {
    static const CustomScope server[]={CUSTOM_SERVER},session[]={CUSTOM_ALL_SESSIONS,CUSTOM_SESSION},window[]={CUSTOM_ALL_WINDOWS,CUSTOM_WINDOW,CUSTOM_PANE};
    Customize *d=data; Build b={.mode=d,.filter=filter,.place=custom_place(d)}; (void)sort; (void)current;
    if(d->hide_default) {
        b.defaults=km_options_new(NULL);
        km_options_defaults(b.defaults,KM_SCOPE_SERVER); km_options_defaults(b.defaults,KM_SCOPE_SESSION); km_options_defaults(b.defaults,KM_SCOPE_WINDOW);
    }
    b.format=km_format_new(&b.place);
    km_format_add(b.format,"is_option","1"); km_format_add(b.format,"is_key","0"); km_format_add(b.format,"is_environment","0");
    add_options(&b,1,"Server Options",server,1,false); add_options(&b,2,"Session Options",session,2,false);
    add_options(&b,3,"Window & Pane Options",window,3,false); add_options(&b,4,"Session Hooks",session,2,true);
    add_options(&b,5,"Window & Pane Hooks",window,3,true);
    add_environment(&b,6,"Global Environment",true); add_environment(&b,7,"Session Environment",false);
    km_format_free(b.format); km_options_free(b.defaults);
    for(size_t i=0;i<km_bindings_tables();++i) { const char *table=km_bindings_table_name(i); if(km_bindings_count(table)) add_keys(&b,table); }
}

/* ---- The mode */
static unsigned preview_rows(void *data, unsigned rows) { (void)data; (void)rows; return 12; }
static void draw_over(void *data, KmScreen *s) { const Customize *d=data; if(d->editor) km_tree_waiting(s,km_editor_pid(d->editor)); }
static bool takes_key(void *data, KmKey key, bool *finished) {
    const Customize *d=data; if(!d->editor) return false;
    *finished=key=='q' || key==27 || key==3; return true;
}
static void free_data(void *data) { Customize *d=data; custom_edit_cancel(d); km_free(d->format); km_free(d); }
static const char *const help[]={
    KM_CHOOSE_HELP("   Enter, s","Set %1 value"),KM_CHOOSE_HELP("          S","Set global %1 value"),KM_CHOOSE_HELP("          w","Set window %1 value"),
    KM_CHOOSE_HELP("          d","Set to default value"),KM_CHOOSE_HELP("          D","Set tagged %1s to default value"),
    KM_CHOOSE_HELP("          u","Unset an %1"),KM_CHOOSE_HELP("          U","Unset tagged %1s"),KM_CHOOSE_HELP("          a","Change array key"),
    KM_CHOOSE_HELP("          e","Open %1 value in editor"),KM_CHOOSE_HELP("          f","Enter a filter"),
    KM_CHOOSE_HELP("          C","Toggle only changed items"),KM_CHOOSE_HELP("          v","Toggle information"),NULL};
static const KmTreeMenu menu[]={{"Select",'\r'},{"Edit",'e'},{"Expand",KM_KEY_RIGHT},{"",0},{"Tag",'t'},{"Tag All",20},{"Tag None",'T'},{"",0},
    {"Changed Only",'C'},{"",0},{"Cancel",'q'},{NULL,0}};
static const KmTreeKind kind={.build=build,.free_item=custom_free,.free_data=free_data,.draw=custom_draw,.draw_over=draw_over,
    .preview_rows=preview_rows,.act=custom_key,.takes_key=takes_key,.help=help,.help_width=52,.item_word="item",.menu=menu};
static bool open(KmPane *p, KmItem *item, const KmScope *target, KmArgs *args) {
    Customize *d=km_alloc(sizeof(*d)); (void)item;
    *d=(Customize){.pane=p,.from=*target,.format=km_choose_text(args,'F',km_customize_mode.default_format),
                   .accept=args && km_args_has(args,'y')?KM_PROMPT_ACCEPT:0};
    d->tree=km_tree_new(p,&kind,d,args); km_tree_start(d->tree,args); return true;
}
/* No update(): like tmux it does not follow changes from outside until a key is pressed. */
const KmMode km_customize_mode={.name="options-mode",.open=open,.close=km_tree_close,.resize=km_tree_resize,.key=km_tree_key,
    .default_format="#{?is_option,#{?option_is_global,,#[reverse](#{option_scope})#[default] }#[fg=themelightgrey]#[ignore]#{option_value}"
        "#{?option_unit, #{option_unit},},#{?is_environment,#[fg=themelightgrey]#[ignore]#{environment_value},#{key}}}"};
