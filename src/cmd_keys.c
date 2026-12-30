/* SPDX-License-Identifier: ISC */
/*
 * Follows cmd-send-keys.c and cmd-list-keys.c in tmux 3.8a.
 *
 * Copyright (c) 2007 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "cmd.h"
#include "mode.h"
#include "utf8.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

KmResult km_cmd_bind_key(KmCommand *command, KmItem *item) {
    KmConfigLoad how={0}; KmParseInput input=km_config_parse_input(&how,NULL); char *error;
    input.flags=KM_PARSE_ONE_GROUP;
    if(km_bindings_bind(command->args,&input,&error)) return KM_DONE;
    km_item_error(item,"%s",error); km_free(error);
    return KM_FAILED;
}
KmResult km_cmd_unbind_key(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; const char *name=km_args_string(args,0),*table=km_args_get(args,'T');
    bool all=km_args_has(args,'a'),given=table!=NULL; char *error=NULL; KmKey key=0;
    if(!table) table=km_args_has(args,'n')?"root":"prefix";
    if(all && name) error=km_strdup("key given with -a");
    else if(!all && !name) error=km_strdup("missing key");
    else if(!all && ((key=km_key_parse(name))==KM_KEY_NONE || key==KM_KEY_UNKNOWN)) error=km_printf("unknown key: %s",name);
    else if((all || given) && !km_bindings_table(table)) error=km_printf("table %s doesn't exist",table);
    if(error) {
        if(!km_args_has(args,'q')) km_item_error(item,"%s",error);
        km_free(error); return KM_FAILED;
    }
    if(all) km_bindings_remove_table(table); else km_bindings_remove(table,key);
    return KM_DONE;
}

/* ---- list-keys */
static const char *const list_keys=
    "#{?notes_only,#{key_prefix} #{p|#{key_string_width}:key_string} #{?key_note,#{key_note},#{key_command}},"
    "bind-key #{?key_has_repeat,#{?key_repeat,-r,  },} -T #{p|#{key_table_width}:key_table} "
    "#{p|#{key_string_width}:#{q|a:key_string}} #{key_command}}";
static KmList root_and_prefix(const KmSort *sort) {
    KmList list=km_sorted_bindings("prefix",sort),root=km_sorted_bindings("root",sort);
    for(size_t i=0;i<root.count;++i) km_list_add(&list,root.items[i]);
    km_list_free(&root);
    return list;
}
static char *prefix_name(const KmArgs *args) {
    if(km_args_has(args,'P')) return km_strdup(km_args_get(args,'P'));
    KmKey key=(KmKey)km_options_number(km_server.session_options,"prefix");
    return km_strdup(key==KM_KEY_NONE?"":km_key_name(key,false));
}
static void describe(KmFormat *format, const KmBinding *binding, const char *prefix) {
    km_format_add(format,"key_repeat","%d",binding->repeat);
    km_format_add(format,"key_note","%s",binding->note?binding->note:"");
    km_format_add(format,"key_prefix","%s",prefix);
    km_format_add(format,"key_table","%s",binding->table);
    km_format_add(format,"key_string","%s",km_key_name(binding->key,false));
    char *text=km_commands_print(binding->commands,true);
    km_format_add(format,"key_command","%s",text); km_free(text);
}
KmResult km_cmd_list_keys(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmClient *client=item->target_client; KmSort sort;
    const char *name=km_args_string(args,0),*table=km_args_get(args,'T'),*text=km_args_get(args,'F');
    const KmKey significant=KM_KEY_CODE|KM_KEY_MODIFIERS; KmKey only=0;
    if(name && (only=km_key_parse(name))==KM_KEY_UNKNOWN) { km_item_error(item,"invalid key: %s",name); return KM_FAILED; }
    only&=significant;
    if(!km_sort_args(item,args,&sort)) return KM_FAILED;
    if(table && !km_bindings_table(table)) { km_item_error(item,"table %s doesn't exist",table); return KM_FAILED; }
    bool single=km_args_has(args,'1'),notes=km_args_has(args,'N'),noted=notes && !km_args_has(args,'a');
    KmList list=!table && notes?root_and_prefix(&sort):km_sorted_bindings(table,&sort);
    size_t count=0; unsigned key_width=0,table_width=0; bool repeat=false;
    for(size_t i=0;i<list.count;++i) {
        const KmBinding *binding=list.items[i];
        if((name && (binding->key&significant)!=only) || (noted && !binding->note)) continue;
        list.items[count++]=list.items[i];
    }
    if(name && !count) { km_item_error(item,"unknown key: %s",name); km_list_free(&list); return KM_FAILED; }
    if(single && count>1) count=1;
    for(size_t i=0;i<count;++i) {
        const KmBinding *binding=list.items[i]; unsigned width=km_utf8_string_width(km_key_name(binding->key,false));
        if(width>key_width) key_width=width;
        if((width=km_utf8_string_width(binding->table))>table_width) table_width=width;
        repeat=repeat || binding->repeat;
    }
    char *prefix=prefix_name(args); KmScope scope={.client=client};
    KmFormat *format=km_item_format(item,&scope);
    km_format_add(format,"notes_only","%d",notes); km_format_add(format,"key_has_repeat","%d",repeat);
    km_format_add(format,"key_string_width","%u",key_width); km_format_add(format,"key_table_width","%u",table_width);
    for(size_t i=0;i<count;++i) {
        describe(format,list.items[i],prefix);
        char *line=km_format_expand(format,text?text:list_keys);
        if(single && client && !(client->flags&KM_CLIENT_CONTROL)) km_client_message(client,-1,line);
        else if(*line) km_item_print(item,"%s",line);
        km_free(line);
    }
    km_format_free(format); km_free(prefix); km_list_free(&list);
    return KM_DONE;
}

/* ---- send-keys and send-prefix */
/* False if a program cannot be sent this key. */
/* In a mode with a key table a key does what is bound to it there, after this command. */
static void mode_key(KmItem *item, KmPane *pane, KmKey key) {
    const KmBinding *binding=km_bindings_find(pane->mode->key_table(pane),key&(KM_KEY_CODE|KM_KEY_MODIFIERS)); if(!binding) return;
    const KmClient *client=item->target_client;
    if(client && client->flags&KM_CLIENT_READONLY) for(size_t i=0;i<km_commands_count(binding->commands);++i)
        if(!(km_commands_at(binding->commands,i)->entry->flags&KM_CMD_READONLY)) return;
    KmOrigin origin={.scope=item->target,.key=KM_KEY_NONE,.repeat=binding->repeat}; km_queue_insert(item,binding->commands,&origin);
}
static bool send_key(KmItem *item, const KmArgs *args, KmKey key) {
    KmClient *client=item->target_client; KmPane *pane=item->target.pane;
    if(!km_target_valid(&item->target)) return true; /* the key before this one closed a mode, and the pane with it */
    if(!km_args_has(args,'K') && pane->mode && pane->mode->key_table) { mode_key(item,pane,key); return true; }
    if(!km_args_has(args,'K')) return km_pane_key(pane,client,key,NULL);
    if(client) km_client_key_after(client,item,key|KM_KEY_SENT);
    return true;
}
static void send_text(KmItem *item, const KmArgs *args, const char *text) {
    if(km_args_has(args,'H')) {
        char *end; long byte=strtol(text,&end,16);
        if(*text && !*end && byte>=0 && byte<=0xff) send_key(item,args,KM_KEY_LITERAL|(KmKey)byte);
        return;
    }
    if(!km_args_has(args,'l')) {
        KmKey key=km_key_parse(text);
        if(key!=KM_KEY_NONE && key!=KM_KEY_UNKNOWN && send_key(item,args,key)) return;
    }
    for(size_t left=strlen(text);left;) {
        uint32_t codepoint; int used=km_utf8_decode(text,left,&codepoint);
        if(used>0) send_key(item,args,codepoint); else used=1; /* not a character, so there is no key for it */
        text+=used; left-=(size_t)used;
    }
}
static KmResult send_mouse(KmItem *item) {
    KmScope at;
    if(!item->mouse.valid || !km_target_from_mouse(&item->mouse,true,&at)) { km_item_error(item,"no mouse target"); return KM_FAILED; }
    km_pane_key(at.pane,item->target_client,item->key,&item->mouse);
    return KM_DONE;
}
/* -N may hold a format. */
static bool repeat_count(KmItem *item, const KmArgs *args, int64_t *count) {
    const char *text=km_args_get(args,'N'),*error="missing"; char *number=text?km_expand_target(item,text):NULL;
    bool good=number && km_number(number,1,UINT_MAX,count,&error);
    if(!good) km_item_error(item,"repeat count %s",error);
    km_free(number);
    return good;
}
KmResult km_cmd_send_keys(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmClient *client=item->target_client; KmPane *pane=item->target.pane;
    unsigned count=km_args_count(args); int64_t times=1;
    if(client && client->flags&KM_CLIENT_READONLY && !km_args_has(args,'X')) {
        km_item_error(item,"client is read-only"); return KM_FAILED;
    }
    bool x=km_args_has(args,'X'),repeats=km_args_has(args,'N');
    if(repeats && !repeat_count(item,args,&times)) return KM_FAILED;
    if((x || (repeats && !count && pane->mode)) && (!pane->mode || !pane->mode->command)) { km_item_error(item,"not in a mode"); return KM_FAILED; }
    if(repeats && pane->mode && (x || !count) && pane->mode->repeat) pane->mode->repeat(pane,(unsigned)times);
    if(x) {
        KmScope scope=km_target_scope(item);
        pane->mode->command(pane,&scope,command->args,item->mouse.valid?&item->mouse:NULL);
        return KM_DONE;
    }
    if(km_args_has(args,'M')) return send_mouse(item);
    if(km_args_has(args,'R')) {
        km_palette_clear(&pane->palette); km_vt_reset(pane->vt,true);
        pane->style_changed=true; km_pane_redraw(pane);
    }
    if(!count && (km_args_has(args,'N') || km_args_has(args,'R'))) return KM_DONE;
    for(;times;--times) {
        if(!count) send_key(item,args,item->key);
        for(unsigned i=0;i<count;++i) send_text(item,args,km_args_string(args,i));
    }
    return KM_DONE;
}
KmResult km_cmd_send_prefix(KmCommand *command, KmItem *item) {
    if(item->target_client && item->target_client->flags&KM_CLIENT_READONLY) { km_item_error(item,"client is read-only"); return KM_FAILED; }
    send_key(item,command->args,(KmKey)km_options_number(item->target.session->options,km_args_has(command->args,'2')?"prefix2":"prefix"));
    return KM_DONE;
}
