/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "cmd.h"
#include "buffers.h"
#include "control.h"
#include "events.h"
#include "utf8.h"
#include "variables.h"
#include <string.h>
#include <unistd.h>

/* ---- Formats */
char *km_expand(KmItem *item, const char *text, const KmScope *scope) {
    KmFormat *format=km_item_format(item,scope); char *out=km_format_expand(format,text);
    km_format_free(format);
    return out;
}
KmScope km_target_scope(const KmItem *item) {
    KmScope scope=item->target; scope.client=item->target_client;
    return scope;
}
char *km_expand_target(KmItem *item, const char *text) {
    KmScope scope=km_target_scope(item);
    return km_expand(item,text,&scope);
}
bool km_filter(KmFormat *format, const char *filter) {
    if(!filter) return true;
    char *text=km_format_expand(format,filter); bool good=km_format_true(text);
    km_free(text);
    return good;
}
bool km_sort_args(KmItem *item, const KmArgs *args, KmSort *sort) {
    *sort=(KmSort){.order=km_sort_order(km_args_get(args,'O')),.reversed=km_args_has(args,'r')};
    if(sort->order!=KM_SORT_NONE || !km_args_has(args,'O')) return true;
    km_item_error(item,"invalid sort order");
    return false;
}
KmFormat *km_listing_format(KmListing *listing, const KmScope *scope) {
    KmFormat *format=km_item_format(listing->item,scope);
    km_format_add(format,"line","%zu",listing->line++);
    return format;
}
void km_listing_print(KmListing *listing, KmFormat *format) {
    if(km_filter(format,listing->filter)) {
        char *line=km_format_expand(format,listing->text);
        km_item_print(listing->item,"%s",line);
        km_free(line);
    }
    km_format_free(format);
}

/* ---- Names, folders, programs */
char *km_clean_name(const char *name, bool untrusted) {
    if(!km_utf8_valid(name)) return NULL;
    char *copy=km_strdup(name);
    /* The name can end up in a format, where #( would run a program. */
    for(char *p=copy;untrusted && (p=strstr(p,"#("))!=NULL;) *p='_';
    char *clean=km_utf8_sanitise(copy);
    km_free(copy);
    return clean;
}
char *km_name_argument(KmItem *item, const char *text, const KmScope *scope, const char *what) {
    char *name=km_expand(item,text,scope),*clean=km_clean_name(name,false);
    if(!clean) km_item_error(item,"invalid %s name: %s",what,name);
    km_free(name);
    return clean;
}
char *km_folder_argument(KmItem *item) {
    const char *folder=km_args_get(item->command->args,'c');
    KmScope scope={.client=item->client,.session=item->target.session};
    return folder?km_expand(item,folder,&scope):NULL;
}
KmEnviron *km_environ_argument(const KmArgs *args) {
    KmEnviron *environ=km_environ_new();
    for(unsigned i=0;i<km_args_values(args,'e');++i) km_environ_put(environ,km_args_value(args,'e',i),false);
    return environ;
}
const char *km_shell_for(const KmSession *session) {
    const char *shell=km_options_string(session?session->options:km_server.session_options,"default-shell");
    const char *name=strrchr(shell,'/');
    /* kmux as its own shell would start itself without end. */
    bool good=*shell=='/' && strcmp(name+1,"kmux") && strcmp(name+1,"tmux") && !access(shell,X_OK);
    return good?shell:"/bin/sh";
}
char *km_words_text(const KmStrings *words) {
    KmBuf out={0};
    for(size_t i=0;i<words->count;++i) {
        char *word=km_quote(words->items[i]);
        km_buf_printf(&out,"%s%s",i?" ":"",word); km_free(word);
    }
    return km_buf_take(&out);
}

bool km_client_attached(const KmClient *client) {
    return client->session && !(client->flags&(KM_CLIENT_DEAD|KM_CLIENT_SUSPENDED|KM_CLIENT_EXITING));
}
static const struct { const char *name; unsigned flag; bool control; } client_flags[]={
    {"read-only",KM_CLIENT_READONLY,false},{"ignore-size",KM_CLIENT_IGNORE_SIZE,false},
    {"no-detach-on-destroy",KM_CLIENT_NO_DETACH,false},{"no-output",KM_CLIENT_NO_OUTPUT,true},
    {"new-layouts",KM_CLIENT_NEW_LAYOUTS,true},{"pause-after",KM_CLIENT_PAUSE_AFTER,true},{"wait-exit",KM_CLIENT_WAIT_EXIT,true}};
void km_client_set_flags(KmClient *client, const char *text) {
    while(*text) {
        size_t length=strcspn(text,","); bool clear=*text=='!';
        char *name=km_strndup(text+clear,length-clear); unsigned flag=0;
        for(size_t i=0;i<KM_COUNT(client_flags);++i)
            if(!strcmp(name,client_flags[i].name) && (!client_flags[i].control || client->flags&KM_CLIENT_CONTROL)) flag=client_flags[i].flag;
        int64_t age; const char *error;
        if(flag==KM_CLIENT_PAUSE_AFTER) client->pause_after=0;
        else if(client->flags&KM_CLIENT_CONTROL && !strncmp(name,"pause-after=",12) && km_number(name+12,0,UINT32_MAX,&age,&error)) {
            flag=KM_CLIENT_PAUSE_AFTER; client->pause_after=(unsigned)age;
        }
        if(!clear) client->flags|=flag;
        /* Nobody can make a read-only client writable again, itself least of all. */
        else if(flag!=KM_CLIENT_READONLY || !(client->flags&KM_CLIENT_READONLY)) client->flags&=~flag;
        km_free(name);
        text+=length; if(*text) ++text;
    }
}
char *km_client_flags_text(const KmClient *client) {
    static const struct { const char *name; unsigned flag; } names[]={
        {"focused",KM_CLIENT_FOCUSED},{"control-mode",KM_CLIENT_CONTROL},{"ignore-size",KM_CLIENT_IGNORE_SIZE},
        {"no-detach-on-destroy",KM_CLIENT_NO_DETACH},{"no-output",KM_CLIENT_NO_OUTPUT},{"wait-exit",KM_CLIENT_WAIT_EXIT},
        {"new-layouts",KM_CLIENT_NEW_LAYOUTS},{"pause-after",KM_CLIENT_PAUSE_AFTER},{"read-only",KM_CLIENT_READONLY},
        {"suspended",KM_CLIENT_SUSPENDED},{"UTF-8",KM_CLIENT_UTF8}};
    KmBuf out={0};
    if(client->session) km_buf_add_string(&out,"attached,");
    for(size_t i=0;i<KM_COUNT(names);++i) {
        if(!(client->flags&names[i].flag)) continue;
        km_buf_add_string(&out,names[i].name);
        if(names[i].flag==KM_CLIENT_PAUSE_AFTER) km_buf_printf(&out,"=%u",client->pause_after);
        km_buf_add_byte(&out,',');
    }
    if(km_buf_length(&out)) --out.end;
    return km_buf_take(&out);
}

/* ---- Commands made from text or arguments */
static KmCommandList *parse(const char *text, KmConfigLoad *how, const char *file, unsigned line, char **error) {
    KmParseInput input=km_config_parse_input(how,file);
    input.flags|=KM_PARSE_ONE_GROUP; input.line=line;
    return km_parse_text(text,strlen(text),&input,error);
}
KmCommandList *km_text_commands(const char *text, KmConfigLoad *how, char **error) { return parse(text,how,NULL,0,error); }

struct KmDeferred { KmCommandList *list; char *text,*file; unsigned line; KmItem *item; KmClient *client; KmScope scope; };
KmDeferred *km_deferred_new(KmCommand *command, KmItem *item, unsigned index, const char *fallback, bool wait, bool expand) {
    KmDeferred *deferred=km_alloc(sizeof(*deferred));
    if(index<km_args_count(command->args)) {
        KmCommandList *list=km_args_commands(command->args,index);
        if(list) { deferred->list=km_commands_ref(list); return deferred; }
        fallback=km_args_string(command->args,index);
    }
    *deferred=(KmDeferred){.text=expand?km_expand_target(item,fallback):km_strdup(fallback),.line=command->line,
                           .file=command->file?km_strdup(command->file):NULL,.item=wait?item:NULL,.client=item->target_client,.scope=item->target};
    if(deferred->client) km_client_ref(deferred->client);
    return deferred;
}
KmCommandList *km_deferred_commands(KmDeferred *deferred, char *const *with, unsigned count, char **error) {
    *error=NULL;
    if(deferred->list) return count?km_commands_copy(deferred->list,with,count):km_commands_ref(deferred->list);
    char *text=km_strdup(deferred->text);
    for(unsigned i=0;i<count;++i) { char *next=km_template_replace(text,with[i],i+1); km_free(text); text=next; }
    /* The target may be gone by now. */
    KmConfigLoad how={.after=deferred->item,.client=deferred->client,.current=km_target_valid(&deferred->scope)?&deferred->scope:NULL};
    KmCommandList *list=parse(text,&how,deferred->file,deferred->line,error);
    km_free(text);
    return list;
}
void km_deferred_free(KmDeferred *deferred) {
    if(!deferred) return;
    if(deferred->list) km_commands_free(deferred->list);
    km_client_unref(deferred->client);
    km_free(deferred->text); km_free(deferred->file); km_free(deferred);
}
char *km_deferred_name(const KmDeferred *deferred) {
    if(!deferred->list) return km_strndup(deferred->text,strcspn(deferred->text," ,"));
    return km_strdup(km_commands_count(deferred->list)?km_commands_at(deferred->list,0)->entry->name:"");
}
KmCommandList *km_argument_commands(KmCommand *command, KmItem *item, unsigned index, bool expand) {
    char *error; KmDeferred *deferred=km_deferred_new(command,item,index,"",false,expand);
    KmCommandList *list=km_deferred_commands(deferred,NULL,0,&error);
    if(!list) { km_item_error(item,"%s",error); km_free(error); }
    km_deferred_free(deferred);
    return list;
}

KmZoom km_zoom_push(KmWindow *window, bool always, bool keep) {
    KmPane *pane=km_window_zoomed_pane(window);
    KmZoom zoom={.window=window,.pane=pane?pane->id:KM_PANE_NONE,.again=keep && (always || pane)};
    km_window_unzoom(window);
    return zoom;
}
void km_zoom_pop(const KmZoom *zoom) {
    KmWindow *window=zoom->window; KmPane *pane=window->active;
    if(!zoom->again || !pane) return;
    /* What floats over a zoomed pane is not what is zoomed. */
    if(pane->over_zoom && pane->floating) for(size_t i=0;i<window->panes.count;++i) {
        KmPane *before=window->panes.items[i]; if(before->id==zoom->pane) pane=before;
    }
    km_window_zoom(window,pane);
}

bool km_flag_number(KmItem *item, const KmArgs *args, char flag, const char *name, int64_t low, int64_t high, int64_t *out) {
    char *error;
    if(km_args_number(args,flag,low,high,out,&error)) return true;
    km_item_error(item,"%s %s",name,error); km_free(error);
    return false;
}

bool km_flag_size(KmItem *item, char flag, int64_t low, int64_t high, int64_t full, int64_t *out, char **error) {
    char *text=km_expand_target(item,km_args_get(item->command->args,flag)); bool good=km_size_parse(text,low,high,full,out,error);
    km_free(text);
    return good;
}

/* ---- Programs and places */
void km_spawn_arguments(KmItem *item, KmSpawn *how) {
    const KmArgs *args=item->command->args; unsigned count=km_args_count(args);
    const char **words=km_alloc((count+1)*sizeof(*words));
    for(unsigned i=0;i<count;++i) words[i]=km_args_string(args,i);
    how->command=words; how->command_count=count; how->environ=km_environ_argument(args); how->cwd=km_folder_argument(item);
    how->asked=item->client; how->client=item->target_client;
}
void km_spawn_arguments_free(KmSpawn *how) {
    km_free((void *)(uintptr_t)how->command); km_free((void *)(uintptr_t)how->cwd); km_environ_free((KmEnviron *)(uintptr_t)how->environ);
}
bool km_empty_argument(KmItem *item, bool *empty) {
    const KmArgs *args=item->command->args; unsigned count=km_args_count(args); bool blank=count==1 && !*km_args_string(args,0);
    *empty=*empty || blank;
    if(!*empty || !count || blank) return true;
    km_item_error(item,"command cannot be given for empty pane");
    return false;
}
void km_print_place(KmItem *item, const char *fallback, const KmScope *scope) {
    const KmArgs *args=item->command->args; const char *format=km_args_get(args,'F');
    if(!km_args_has(args,'P')) return;
    char *text=km_expand(item,format?format:fallback,scope); km_item_print(item,"%s",text); km_free(text);
}
int km_make_room(KmWinlink *beside, bool before) {
    if(!beside || beside->index==INT_MAX) return -1;
    KmSession *session=beside->session; int index=beside->index+(before?0:1),last=index;
    while(last<INT_MAX && km_session_place(session,last)) ++last;
    if(last==INT_MAX) return -1;
    for(;last>index;--last) ++km_session_place(session,last-1)->index;
    return index;
}
KmWinlink *km_link_window(KmItem *item, KmWinlink *from, KmSession *to, int index, bool kill, bool select) {
    if(from->session!=to && from->session->group && from->session->group==to->group) { km_item_error(item,"sessions are grouped"); return NULL; }
    KmWinlink *old=index<0?NULL:km_session_place(to,index); char *error=NULL;
    if(old && old->window==from->window) { km_item_error(item,"same index: %d",index); return NULL; }
    /* The session must not become empty for a moment, so the old window goes after the new one is there. */
    if(old && kill) old->index=-1;
    KmWinlink *place=km_session_link(to,from->window,index,&error);
    if(!place) { km_item_error(item,"%s",error); km_free(error); return NULL; }
    if(old) {
        if(to->current==old) { to->current=NULL; select=true; }
        km_list_remove(&to->last,old); km_session_unlink(to,old);
    }
    km_notify("window-linked",to,place->window,NULL,NULL); km_group_synchronise(to);
    if(km_server.marked_place==from) km_server.marked_place=place;
    if(select) km_session_select(to,place);
    km_session_redraw(to);
    return place;
}
void km_unlink_window(KmSession *session, KmWinlink *place) {
    KmGroup *group=session->group;
    if(!group || session->places.count>1) { km_session_unlink(session,place); return; }
    KmList sessions={0};
    for(size_t i=0;i<group->sessions.count;++i) km_list_add(&sessions,km_session_ref(group->sessions.items[i]));
    for(size_t i=0;i<sessions.count;++i) { km_session_end(sessions.items[i]); km_session_unref(sessions.items[i]); }
    km_list_free(&sessions);
}
bool km_borderless(const KmOptions *options) { return !strcmp(km_options_choice(options,"pane-border-lines"),"none"); }
bool km_split_size(KmItem *item, const KmPane *beside, KmSplit split, bool full, int *size, char **error) {
    const KmArgs *args=item->command->args; const KmWindow *w=beside->window; int64_t out=-1; char *reason=NULL; bool good=true; *size=-1;
    if(beside->floating) { *error=km_strdup("can't split a floating pane"); return false; }
    unsigned now=split==KM_SPLIT_TOPBOTTOM?(full?w->rows:beside->rows):(full?w->cols:beside->cols);
    if(km_args_has(args,'l')) good=km_flag_size(item,'l',0,INT_MAX,now,&out,&reason);
    else if(km_args_has(args,'p')) {
        char *text=km_expand_target(item,km_args_get(args,'p')); const char *why=NULL;
        good=km_number(text,0,100,&out,&why); km_free(text);
        if(good) out=now*out/100; else reason=km_strdup(why);
    }
    if(!good) { *error=km_printf("invalid tiled geometry %s",reason); km_free(reason); return false; }
    *size=(int)out;
    return true;
}
void km_mouse_in_window(const KmMouse *mouse, bool last, int *x, int *y) {
    *x=(int)(last?mouse->last_x:mouse->x)+(int)mouse->offset_x; *y=(int)(last?mouse->last_y:mouse->y)+(int)mouse->offset_y;
    if(mouse->status_at==0 && *y>=(int)mouse->status_lines) *y-=(int)mouse->status_lines;
    else if(mouse->status_at>0 && *y>=mouse->status_at) *y=mouse->status_at-1;
}

/* ---- Start */
static void buffer_changed(const char *event, const char *name) {
    KmScope scope={0}; KmFormat *values=km_format_new(&scope);
    km_control_buffer(event,name);
    km_format_add(values,"hook_paste_buffer","%s",name);
    km_event_fire(event,&scope,values); km_format_free(values);
}
static void table_removed(const char *name) {
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *client=km_server.clients.items[i];
        if(client->key_table && !strcmp(client->key_table,name)) km_client_set_table(client,NULL);
    }
}
void km_commands_init(void) {
    km_variables_init();
    km_buffers_on_change(buffer_changed);
    km_buffers_set_limit((unsigned)km_options_number(km_server.options,"buffer-limit"));
    km_bindings_on_remove(table_removed);
}
