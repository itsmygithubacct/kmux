/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "cmd.h"
#include "utf8.h"
#include <pwd.h>
#include <stdlib.h>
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
const char *km_home(void) {
    static char *home;
    if(home) return home;
    const char *value=getenv("HOME");
    if(!value || !*value) { struct passwd *user=getpwuid(getuid()); value=user?user->pw_dir:"/"; }
    return home=km_strdup(value);
}
const char *km_working_folder(const KmClient *client, const KmSession *session) {
    /* The configuration is read for the client that started the server, which is the first. */
    if(!km_server.config_done && km_server.clients.count) {
        const KmClient *first=km_server.clients.items[0];
        if(first->cwd) return first->cwd;
    }
    if(client && !client->session && client->cwd) return client->cwd;
    if(session && session->cwd) return session->cwd;
    if(client && client->session && client->session->cwd) return client->session->cwd;
    return km_home();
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
static char *parse_expand(void *data, const char *text) {
    KmParseContext *context=data; KmScope scope={0};
    if(km_target_valid(&context->scope)) scope=context->scope;
    scope.client=context->client;
    KmFormat *format=context->item?km_item_format(context->item,&scope):km_format_new(&scope);
    km_format_no_jobs(format);
    char *out=km_format_expand(format,text);
    km_format_free(format);
    return out;
}
static char *parse_variable(void *data, const char *name) {
    (void)data;
    const char *value=km_environ_get(km_server.environ,name);
    if(!value && !strcmp(name,"HOME")) value=km_home();
    return value?km_strdup(value):NULL;
}
static void parse_assign(void *data, const char *name, const char *value, bool hidden) {
    (void)data;
    km_environ_set(km_server.environ,name,value,hidden);
}
static char *parse_alias(void *data, const char *name) {
    (void)data;
    KmOption *option=km_options_get_only(km_server.options,"command-alias"); size_t length=strlen(name);
    for(const char *key=NULL;option && (key=km_option_next(option,key))!=NULL;) {
        const char *item=km_option_item(option,key),*equals=item?strchr(item,'='):NULL;
        if(equals && (size_t)(equals-item)==length && !strncmp(item,name,length)) return km_strdup(equals+1);
    }
    return NULL;
}
static void parse_print(void *data, const char *text) {
    KmParseContext *context=data;
    if(context->item) km_item_print(context->item,"%s",text);
}
KmParseInput km_parse_input(KmParseContext *context) {
    return (KmParseInput){.data=context,.expand=parse_expand,.variable=parse_variable,.assign=parse_assign,.alias=parse_alias,.print=parse_print};
}
KmCommandList *km_text_commands(const char *text, KmParseContext *context, char **error) {
    KmParseInput input=km_parse_input(context); input.flags=KM_PARSE_ONE_GROUP;
    return km_parse_text(text,strlen(text),&input,error);
}

struct KmDeferred { KmCommandList *list; char *text,*file; unsigned line; KmParseContext context; };
KmDeferred *km_deferred_new(KmCommand *command, KmItem *item, unsigned index, const char *fallback, bool wait, bool expand) {
    KmDeferred *deferred=km_alloc(sizeof(*deferred));
    if(index<km_args_count(command->args)) {
        KmCommandList *list=km_args_commands(command->args,index);
        if(list) { deferred->list=km_commands_ref(list); return deferred; }
        fallback=km_args_string(command->args,index);
    }
    deferred->text=expand?km_expand_target(item,fallback):km_strdup(fallback);
    deferred->context=(KmParseContext){.item=wait?item:NULL,.client=item->target_client,.scope=item->target};
    if(item->target_client) km_client_ref(item->target_client);
    if(command->file) deferred->file=km_strdup(command->file);
    deferred->line=command->line;
    return deferred;
}
KmCommandList *km_deferred_commands(KmDeferred *deferred, char *const *with, unsigned count, char **error) {
    *error=NULL;
    if(deferred->list) return count?km_commands_copy(deferred->list,with,count):km_commands_ref(deferred->list);
    char *text=km_strdup(deferred->text);
    for(unsigned i=0;i<count;++i) { char *next=km_template_replace(text,with[i],i+1); km_free(text); text=next; }
    KmParseInput input=km_parse_input(&deferred->context);
    input.file=deferred->file; input.line=deferred->line; input.flags=KM_PARSE_ONE_GROUP;
    KmCommandList *list=km_parse_text(text,strlen(text),&input,error);
    km_free(text);
    return list;
}
void km_deferred_free(KmDeferred *deferred) {
    if(!deferred) return;
    km_commands_free(deferred->list);
    if(deferred->context.client) km_client_unref(deferred->context.client);
    km_free(deferred->text); km_free(deferred->file); km_free(deferred);
}
KmCommandList *km_argument_commands(KmCommand *command, KmItem *item, unsigned index, bool expand) {
    char *error; KmDeferred *deferred=km_deferred_new(command,item,index,"",false,expand);
    KmCommandList *list=km_deferred_commands(deferred,NULL,0,&error);
    if(!list) { km_item_error(item,"%s",error); km_free(error); }
    km_deferred_free(deferred);
    return list;
}

bool km_flag_number(KmItem *item, const KmArgs *args, char flag, const char *name, int64_t low, int64_t high, int64_t *out) {
    char *error;
    if(km_args_number(args,flag,low,high,out,&error)) return true;
    km_item_error(item,"%s %s",name,error); km_free(error);
    return false;
}
