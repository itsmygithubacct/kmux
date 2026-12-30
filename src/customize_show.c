/* SPDX-License-Identifier: ISC */
/* What is said about an item, in which order, follows window-customize.c in tmux 3.8a:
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
#include "events.h"
#include "format_text.h"
#include <stdarg.h>
#include <string.h>

/* The lower half of customize-mode: what the current item is, its value, and the values it hides. */

typedef struct { KmScreen *screen; unsigned x,top,cols,rows; } Box;
static unsigned left(const Box *b) { unsigned used=b->screen->cy-b->top; return used<b->rows?b->rows-used:0; }
/* These return false once the box is full. */
static bool put(const Box *b, bool more, const KmCell *style, const char *text) { return km_tree_text(b->screen,b->x,b->cols,left(b),more,style,text); }
static KM_PRINTF(2,3) bool say(const Box *b, const char *format, ...) {
    va_list ap; va_start(ap,format); char *text=km_vprintf(format,ap); va_end(ap);
    bool room=put(b,false,NULL,text); km_free(text); return room;
}
static bool value(const Box *b, const char *label, const char *text, const char *unit) {
    KmCell grey=KM_CELL_DEFAULT; grey.fg=km_colour_parse("themelightgrey");
    if(!put(b,true,NULL,label)) return false;
    char *all=km_printf("%s%s%s",text,unit?" ":"",unit?unit:""); bool room=put(b,false,&grey,all); km_free(all); return room;
}
static bool empty_line(const Box *b) {
    km_screen_move(b->screen,(int)b->x,(int)b->screen->cy+1); return b->screen->cy+1<b->top+b->rows;
}

static void draw_key(const CustomItem *item, const Box *b) {
    const KmBinding *binding=custom_binding(item),*old; if(!binding) return;
    const char *note=binding->note?binding->note:"There is no note for this key.";
    if(!say(b,"%s%s",note,*note && note[strlen(note)-1]!='.'?".":"") || !empty_line(b)) return;
    if(!say(b,"This key is in the %s table.",binding->table) || !value(b,"Repeat: ",binding->repeat?"on":"off",NULL) || !empty_line(b)) return;
    char *now=km_commands_print(binding->commands,false);
    if(value(b,"Command: ",now,NULL) && (old=km_bindings_default(binding->table,binding->key))) {
        char *before=km_commands_print(old->commands,false);
        if(strcmp(now,before)) value(b,"The default is: ",before,NULL);
        km_free(before);
    }
    km_free(now);
}

static void draw_variable(const CustomItem *item, const Box *b) {
    const char *text,*global; bool hidden,other;
    if(!custom_valid(item,NULL) || !km_environ_find(item->environ,item->name,&text,&hidden)) return;
    bool session=item->scope==CUSTOM_SESSION;
    if(!say(b,"This is a %s environment variable.",session?"session":"global") || (hidden && !say(b,"This variable is hidden.")) || !empty_line(b)) return;
    if(!(text?value(b,"Variable value: ",text,NULL):say(b,"Variable is removed."))) return;
    if(!session || !km_environ_find(km_server.environ,item->name,&global,&other)) return;
    if(global) value(b,"Global value: ",global,NULL); else say(b,"Global variable is removed.");
}

static bool draw_fired(const Box *b, const KmOption *o) {
    int64_t time; unsigned count=km_hook_fired(o,&time);
    if(!time) return say(b,"This hook has been fired %u times.",count);
    char *when=km_format_pretty_time(time,false); bool room=say(b,"This hook has been fired %u times, last %s.",count,when);
    km_free(when); return room;
}
static bool draw_example(const Box *b, const char *label, const KmCell *style) { return put(b,true,NULL,label) && put(b,false,style,"EXAMPLE"); }
/* What it looks like, what it may be. */
static bool draw_kind(const CustomItem *item, const Box *b, const KmOptionEntry *entry, KmFormat *f, const char *text) {
    if(!entry || entry->type==KM_OPTION_STRING) {
        char *expanded=km_format_expand(f,text); bool room=!strcmp(expanded,text) || value(b,"This expands to: ",expanded,NULL);
        km_free(expanded); if(!room) return false;
    }
    if(!entry) return true;
    if(entry->type==KM_OPTION_CHOICE) {
        KmBuf all={0}; for(const char *const *choice=entry->choices;*choice;++choice) km_buf_printf(&all,"%s%s",choice==entry->choices?"":", ",*choice);
        bool room=value(b,"Available values are: ",km_buf_string(&all),NULL); km_buf_free(&all); if(!room) return false;
    }
    if(entry->type==KM_OPTION_COLOUR) {
        KmCell style=KM_CELL_DEFAULT; style.fg=(int32_t)km_options_number(item->options,item->name);
        if(!draw_example(b,"This is a colour option: ",&style)) return false;
    }
    if(entry->flags&(KM_OPTION_COLOUR_TEXT|KM_OPTION_STYLE)) {
        KmCell style=km_tree_style(item->options,item->name,f);
        if(!draw_example(b,entry->flags&KM_OPTION_STYLE?"This is a style option: ":"This is a colour option: ",&style)) return false;
    }
    return true;
}
/* The values of the window and of all, if this one hides them. */
static void draw_hidden(const CustomItem *item, const Box *b, const char *unit, const KmScope *place) {
    const KmOptions *own=custom_owner(item->options,item->name),*all=km_options_parent(item->options),*window=NULL; const KmOption *o;
    if(item->scope!=CUSTOM_PANE && item->scope!=CUSTOM_WINDOW && item->scope!=CUSTOM_SESSION) return;
    if(item->scope==CUSTOM_PANE) { window=all; all=km_options_parent(window); }
    if(window && own!=window && (o=km_options_get_only(window,item->name))) {
        char *text=km_option_text(o,NULL,false),*label=km_printf("Window value (from window %d): ",place->winlink?place->winlink->index:0);
        bool room=value(b,label,text,unit); km_free(text); km_free(label); if(!room) return;
    }
    if(all && own!=all && (o=km_options_get_only(all,item->name))) {
        char *text=km_option_text(o,NULL,false); value(b,"Global value: ",text,unit); km_free(text);
    }
}
static bool draw_what(const CustomItem *item, const Box *b, const KmOption *o, const char *watch) {
    const KmOptionEntry *entry=km_option_entry(o); bool own=*item->name=='@' && km_event_is_user(item->name),hook=entry && entry->flags&KM_OPTION_HOOK;
    const char *about=entry && entry->help?entry->help:watch?"This hook runs when a monitor changes.":
                      own?"This hook doesn't have a description.":"This option doesn't have a description.";
    if(!say(b,"%s",about) || !empty_line(b)) return false;
    unsigned scope=entry?entry->scope:0;
    const char *where=!entry?"user":scope&KM_SCOPE_WINDOW?scope&KM_SCOPE_PANE?"window and pane":"window":scope&KM_SCOPE_SESSION?"session":"server";
    if(watch) return say(b,"This is a monitor hook.") && value(b,"Monitor: ",watch,NULL);
    return own?say(b,"This is a user hook."):say(b,"This is a %s %s.",where,hook?"hook":"option");
}
static void draw_option(const CustomItem *item, const Box *b) {
    KmScope place; if(!custom_valid(item,&place)) return;
    const KmOption *o=km_options_get(item->options,item->name); if(!o) return;
    const KmOptionEntry *entry=km_option_entry(o); const char *unit=entry?entry->unit:NULL;
    bool array=entry && entry->flags&KM_OPTION_ARRAY,hook=entry && entry->flags&KM_OPTION_HOOK;
    char *watch=km_hook_watch_text(o); bool room=draw_what(item,b,o,watch); km_free(watch);
    if(!room) return;
    if(array && hook && !item->key) { if(say(b,"This is an array hook.")) draw_fired(b,o); return; }
    if(array && !hook && !(item->key?say(b,"This is an array option, key %s.",item->key):say(b,"This is an array option."))) return;
    if((array && !item->key) || !empty_line(b)) return;

    char *text=km_option_text(o,item->key,false),*before=entry && !item->key?km_option_default_text(entry):NULL;
    KmFormat *f=km_format_new(&place); bool any_hook=custom_is_hook(o);
    room=value(b,any_hook?"Hook command: ":"Option value: ",text,unit) && (!any_hook || draw_fired(b,o)) && draw_kind(item,b,entry,f,text) &&
         (!before || !strcmp(before,text) || value(b,"The default is: ",before,unit));
    km_free(text); km_free(before); km_format_free(f);
    if(!room) return;
    empty_line(b);
    if(left(b) && !array) draw_hidden(item,b,unit,&place);
}

void custom_draw(void *mode, void *data, KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows) {
    const CustomItem *item=data; const Box box={s,x,y,cols,rows}; (void)mode;
    if(!item) return;
    km_screen_move(s,(int)x,(int)y);
    if(item->kind==CUSTOM_KEY) draw_key(item,&box); else if(item->kind==CUSTOM_ENVIRONMENT) draw_variable(item,&box); else draw_option(item,&box);
}
