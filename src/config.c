/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "config.h"
#include "control.h"
#include "prompt.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static KmItem *waiting;

static char *expand(void *data, const char *format) {
    const KmConfigLoad *how=data;
    KmScope scope=how->current?*how->current:how->client?km_scope(how->client,NULL,NULL,NULL):(KmScope){0};
    if(how->client) scope.client=how->client;
    KmFormat *f=km_format_new(&scope); km_format_no_jobs(f);
    char *text=km_format_expand(f,format); km_format_free(f); return text;
}
static char *variable(void *data, const char *name) {
    (void)data; const char *value=km_environ_get(km_server.environ,name); return value?km_strdup(value):NULL;
}
static void assign(void *data, const char *name, const char *value, bool hidden) {
    (void)data; km_environ_set(km_server.environ,name,value,hidden);
}
static char *alias(void *data, const char *name) {
    (void)data; const KmOption *o=km_options_get(km_server.options,"command-alias"); size_t n=strlen(name);
    for(const char *i=o?km_option_next(o,NULL):NULL;i;i=km_option_next(o,i)) {
        const char *text=km_option_item(o,i);
        if(!strncmp(text,name,n) && text[n]=='=') return km_strdup(text+n+1);
    }
    return NULL;
}
static void print(void *data, const char *text) { const KmConfigLoad *how=data; if(how->after) km_item_print(how->after,"%s",text); }
KmParseInput km_config_parse_input(KmConfigLoad *how, const char *file) {
    KmParseInput in={.file=file,.line=1,.data=how,.expand=expand,.variable=variable,.assign=assign,.alias=alias,.print=print};
    if(how->parse_only) in.flags|=KM_PARSE_ONLY;
    if(how->verbose) in.flags|=KM_PARSE_VERBOSE;
    return in;
}
bool km_config_text(const char *text, size_t n, const char *name, const KmConfigLoad *how, char **error) {
    KmConfigLoad copy=*how; KmParseInput input=km_config_parse_input(&copy,name);
    KmCommandList *list=km_parse_text(text,n,&input,error); if(!list) return false;
    if(!how->parse_only) {
        KmOrigin origin={0}; if(how->after) origin=km_item_origin(how->after,how->current); else if(how->current) origin.scope=*how->current;
        origin.formats=km_format_new(NULL); km_format_add(origin.formats,"current_file","%s",name);
        if(how->after) km_queue_insert(how->after,list,&origin); else km_queue_append(NULL,list,&origin);
        km_format_free(origin.formats);
    }
    km_commands_free(list); return true;
}
bool km_config_file(const char *path, const KmConfigLoad *how, char **error) {
    int fd=open(path,O_RDONLY|O_CLOEXEC); struct stat st; KmBuf text={0}; ssize_t n=0;
    if(fd<0 || fstat(fd,&st)<0 || (S_ISDIR(st.st_mode) && (errno=EISDIR))) {
        int saved=errno; if(fd>=0) close(fd);
        if(saved==ENOENT && how->quiet) return true;
        *error=km_printf("%s: %s",path,strerror(saved)); return false;
    }
    while((n=read(fd,km_buf_reserve(&text,16384),16384))>0 || (n<0 && errno==EINTR)) if(n>0) text.end+=(size_t)n;
    int saved=errno; close(fd);
    if(n<0) { *error=km_printf("%s: %s",path,strerror(saved)); km_buf_free(&text); return false; }
    bool good=km_config_text(km_buf_string(&text),km_buf_length(&text),path,how,error);
    km_buf_free(&text); return good;
}

/* At the start. The first client's command waits, because the files may change what it does. */
static KmResult wait_for_config(KmItem *i, void *data) {
    (void)data; if(km_server.config_done) return KM_DONE;
    waiting=i; return KM_WAIT;
}
static KmResult finished(KmItem *i, void *data) {
    (void)i; (void)data; if(km_server.config_done) return KM_DONE;
    km_server.config_done=true; km_prompt_history_load(); km_config_show_errors(NULL);
    if(waiting) { km_item_continue(waiting); waiting=NULL; }
    return KM_DONE;
}
void km_config_start(KmClient *c) {
    km_queue_append_callback(c,"configuration",wait_for_config,NULL);
    KmConfigLoad how={.client=c,.quiet=!km_server.config_required};
    for(size_t i=0;i<km_server.config_files.count;++i) {
        char *error=NULL;
        if(!km_config_file(km_server.config_files.items[i],&how,&error)) { km_config_add_error("%s",error); km_free(error); }
    }
    km_queue_append_callback(NULL,"configuration done",finished,NULL);
}
void km_config_add_error(const char *format, ...) {
    va_list ap; va_start(ap,format); km_strings_take(&km_server.config_errors,km_vprintf(format,ap)); va_end(ap);
}
void km_config_show_errors(KmSession *s) {
    KmStrings *errors=&km_server.config_errors; if(!errors->count || !km_server.config_done) return;
    KmClient *c=km_server.clients.count?km_server.clients.items[0]:NULL;
    if(!c || !(c->flags&KM_CLIENT_CONTROL)) {
        if(!c || !c->session || (s && c->session!=s)) c=s?km_target_best_client(s):NULL;
        if(!c || !c->session) return; /* later, when somebody attaches */
    }
    for(size_t i=0;i<errors->count;++i) {
        if(c->flags&KM_CLIENT_CONTROL) km_control_notice(c,"%%config-error %s",errors->items[i]);
        else km_pane_view(c->session->current->window->active,errors->items[i],true);
    }
    km_strings_free(errors);
}
