/* SPDX-License-Identifier: MIT */
#include "cmd.h"
#include "control.h"
#include "files.h"
#include "jobs.h"
#include <ctype.h>
#include <errno.h>
#include <glob.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

/* Commands from elsewhere: source-file, if-shell and run-shell. */

/* ---- source-file */
enum { DEPTH_LIMIT=50 };
static unsigned server_depth; /* for files that run without a client */
typedef struct { KmItem *item; KmClient *client; KmStrings files,errors; size_t next; bool quiet,parse_only,verbose,failed; } Source;

static unsigned *depth_of(KmClient *client) { return client?&client->source_depth:&server_depth; }
static void source_free(Source *source) {
    km_client_unref(source->client); km_strings_free(&source->files); km_strings_free(&source->errors); km_free(source);
}
/* After all commands of the files. */
static KmResult source_done(KmItem *item, void *data) {
    Source *source=data;
    --*depth_of(source->client);
    for(size_t i=0;i<source->errors.count;++i) {
        KmClient *client=item->client; const char *text=source->errors.items[i];
        if(client && client->control) km_control_notice(client,"%%config-error %s",text); else km_item_print(item,"%s",text);
    }
    source_free(source);
    return KM_DONE;
}
static void source_finish(Source *source) {
    if(!km_server.config_done) {
        for(size_t i=0;i<source->errors.count;++i) km_config_add_error("%s",source->errors.items[i]);
        km_strings_free(&source->errors);
    }
    if(source->failed && source->client && !source->client->session) source->client->exit_status=1;
    km_queue_insert_callback(source->item,"source-file",source_done,source);
}
static void source_read(void *data, int error, KmBuf *contents) {
    Source *source=data; KmItem *item=source->item; const char *path=source->files.items[source->next++]; char *text=NULL;
    if(error) km_item_error(item,"%s: %s",strerror(error),path);
    else if(km_buf_length(contents)) {
        KmConfigLoad how={.after=item,.client=source->client,.current=&item->target,.quiet=source->quiet,
                          .parse_only=source->parse_only,.verbose=source->verbose};
        if(!km_config_text(km_buf_string(contents),km_buf_length(contents),path,&how,&text)) {
            km_strings_take(&source->errors,text); source->failed=true;
        }
    }
    if(source->next<source->files.count) { km_file_read(source->client,source->files.items[source->next],source_read,source); return; }
    source_finish(source); km_item_continue(item);
}
static char *quote_for_glob(const char *path) {
    KmBuf out={0};
    for(;*path;++path) {
        uint8_t byte=(uint8_t)*path;
        if(byte<128 && !isalnum(byte) && byte!='/') km_buf_add_byte(&out,'\\');
        km_buf_add_byte(&out,byte);
    }
    return km_buf_take(&out);
}
static void add_files(Source *source, const char *path) {
    if(!strcmp(path,"-")) { km_strings_add(&source->files,path); return; }
    char *folder=quote_for_glob(km_client_folder(source->client,NULL)),*pattern=*path=='/'?km_strdup(path):km_printf("%s/%s",folder,path);
    glob_t found; int result=glob(pattern,0,NULL,&found);
    if(!result) for(size_t i=0;i<found.gl_pathc;++i) km_strings_add(&source->files,found.gl_pathv[i]);
    else if(result!=GLOB_NOMATCH || !source->quiet) {
        km_item_error(source->item,"%s: %s",strerror(result==GLOB_NOMATCH?ENOENT:result==GLOB_NOSPACE?ENOMEM:EINVAL),path);
        source->failed=true;
    }
    globfree(&found); km_free(pattern); km_free(folder);
}
KmResult km_cmd_source_file(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmClient *client=item->client;
    if(*depth_of(client)>=DEPTH_LIMIT) { km_item_error(item,"too many nested files"); return KM_FAILED; }
    ++*depth_of(client);
    Source *source=km_alloc(sizeof(*source));
    *source=(Source){.item=item,.client=client?km_client_ref(client):NULL,.quiet=km_args_has(args,'q'),.parse_only=km_args_has(args,'n'),
                     .verbose=(!client || !(client->flags&KM_CLIENT_CONTROL)) && (km_args_has(args,'v') || command->verbose)};
    for(unsigned i=0;i<km_args_count(args);++i) {
        const char *path=km_args_string(args,i); char *expanded=km_args_has(args,'F')?km_expand_target(item,path):NULL;
        add_files(source,expanded?expanded:path); km_free(expanded);
    }
    if(source->files.count) { km_file_read(client,source->files.items[0],source_read,source); return KM_WAIT; }
    bool failed=source->failed; source_finish(source);
    return failed?KM_FAILED:KM_DONE;
}

/* ---- What if-shell and run-shell share */
/* Runs commands that came from an argument, after the item if it waits, else for the client. */
static void run_deferred(KmDeferred *deferred, KmItem *item, KmClient *client) {
    char *error; KmCommandList *list=km_deferred_commands(deferred,NULL,0,&error);
    if(list) {
        if(item) km_queue_insert(item,list,NULL); else km_queue_append(client,list,NULL);
        km_commands_free(list); return;
    }
    if(item) km_item_error(item,"%s",error);
    else { *error=(char)toupper((unsigned char)*error); km_client_message(client,-1,error); if(client) client->message_ignore_styles=true; }
    km_free(error);
}

/* ---- if-shell */
typedef struct { KmDeferred *yes,*no; KmItem *item; KmClient *client; } If;
static void if_free(If *condition) {
    km_deferred_free(condition->yes); km_deferred_free(condition->no); km_client_unref(condition->client); km_free(condition);
}
static void if_done(void *data, KmBuf *rest, int status) {
    If *condition=data; (void)rest;
    KmDeferred *chosen=WIFEXITED(status) && !WEXITSTATUS(status)?condition->yes:condition->no;
    if(chosen) run_deferred(chosen,condition->item,condition->client);
    if(condition->item) km_item_continue(condition->item);
    if_free(condition);
}
KmResult km_cmd_if_shell(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; char *shell=km_expand_target(item,km_args_string(args,0)); bool wait=!km_args_has(args,'b'),other=km_args_count(args)==3;
    if(km_args_has(args,'F')) {
        bool yes=*shell && *shell!='0'; km_free(shell);
        if(!yes && !other) return KM_DONE;
        KmCommandList *list=km_argument_commands(command,item,yes?1:2,false); if(!list) return KM_FAILED;
        km_queue_insert(item,list,NULL); km_commands_free(list);
        return KM_DONE;
    }
    If *condition=km_alloc(sizeof(*condition)); KmClient *client=wait?item->client:item->target_client; KmSession *session=item->target.session;
    *condition=(If){.yes=km_deferred_new(command,item,1,NULL,wait,false),.no=other?km_deferred_new(command,item,2,NULL,wait,false):NULL,
                    .item=wait?item:NULL,.client=client?km_client_ref(client):NULL};
    static const KmJobCallbacks callbacks={.done=if_done};
    if(!km_job_run(shell,NULL,session,km_client_folder(item->client,session),0,&callbacks,condition)) {
        km_item_error(item,"failed to run command: %s",shell); km_free(shell); if_free(condition);
        return KM_FAILED;
    }
    km_free(shell);
    return wait?KM_WAIT:KM_DONE;
}

/* ---- run-shell */
typedef struct {
    KmItem *item; KmClient *client; KmSession *session; KmTimer timer;
    char *shell,*folder; KmDeferred *commands; /* one of shell and commands, or neither for a delay */
    uint32_t pane; bool has_pane; unsigned flags;
} Run;
static void run_free(Run *run) {
    km_timer_stop(&run->timer); km_client_unref(run->client); km_session_unref(run->session);
    km_deferred_free(run->commands); km_free(run->shell); km_free(run->folder); km_free(run);
}
static void run_print(const Run *run, const char *line) {
    KmPane *pane=run->has_pane?km_pane_by_id(run->pane):NULL; KmScope best;
    if(!pane && run->item) { km_item_print(run->item,"%s",line); return; }
    if(!pane && run->client && run->client->session) pane=run->client->session->current->window->active;
    if(!pane && km_target_best(NULL,KM_FIND_QUIET,&best)) pane=best.pane;
    if(pane) km_pane_view(pane,line,false);
}
static void run_done(void *data, KmBuf *output, int status) {
    Run *run=data; char *text=km_buf_string(output),*end=text+km_buf_length(output); int code=0; char *message=NULL;
    while(text<end) {
        char *newline=memchr(text,'\n',(size_t)(end-text)); if(newline) *newline=0;
        run_print(run,text);
        text=newline?newline+1:end;
    }
    if(WIFEXITED(status)) { code=WEXITSTATUS(status); if(code) message=km_printf("'%s' returned %d",run->shell,code); }
    else if(WIFSIGNALED(status)) { code=128+WTERMSIG(status); message=km_printf("'%s' terminated by signal %d",run->shell,WTERMSIG(status)); }
    if(message) run_print(run,message);
    km_free(message);
    if(run->item) {
        KmClient *client=run->item->client;
        if(client && !client->session) client->exit_status=code;
        km_item_continue(run->item);
    }
    run_free(run);
}
static void run_start(void *data) {
    Run *run=data; static const KmJobCallbacks callbacks={.done=run_done};
    if(run->shell) {
        if(km_job_run(run->shell,NULL,run->session,run->folder,run->flags,&callbacks,run)) return;
        if(run->item) km_item_error(run->item,"failed to run command: %s",run->shell);
        else { char *text=km_printf("failed to run command: %s",run->shell); km_client_message(run->client,-1,text); km_free(text); }
    } else if(run->commands) run_deferred(run->commands,run->item,run->client);
    if(run->item) km_item_continue(run->item);
    run_free(run);
}
static char *shell_text(KmItem *item) {
    const KmArgs *args=item->command->args; const char *text=km_args_string(args,0);
    if(!text) return NULL;
    KmScope scope=km_target_scope(item); KmFormat *format=km_item_format(item,&scope);
    for(unsigned i=1;i<km_args_count(args);++i) { char *name=km_printf("%u",i); km_format_add(format,name,"%s",km_args_string(args,i)); km_free(name); }
    char *out=km_format_expand(format,text); km_format_free(format);
    return out;
}
KmResult km_cmd_run_shell(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; const char *delay=km_args_get(args,'d'),*folder=km_args_get(args,'c'); double seconds=0; bool wait=!km_args_has(args,'b');
    if(delay) {
        char *end; seconds=strtod(delay,&end);
        if(*end) { km_item_error(item,"invalid delay time: %s",delay); return KM_FAILED; }
    } else if(!km_args_count(args)) return KM_DONE;
    if(!(seconds>0)) seconds=0;
    if(seconds>1e9) seconds=1e9;
    Run *run=km_alloc(sizeof(*run)); KmClient *client=wait?item->client:item->target_client; KmSession *session=item->target.session;
    *run=(Run){.item=wait?item:NULL,.client=client?km_client_ref(client):NULL,.session=session?km_session_ref(session):NULL,
               .has_pane=km_args_has(args,'t') && item->target.pane,.flags=(wait?0:KM_JOB_NO_WAIT)|(km_args_has(args,'E')?KM_JOB_ERRORS:0)};
    if(run->has_pane) run->pane=item->target.pane->id;
    run->folder=folder?km_expand_target(item,folder):km_strdup(km_client_folder(item->client,session));
    if(!km_args_has(args,'C')) run->shell=shell_text(item);
    else if(km_args_count(args)) run->commands=km_deferred_new(command,item,0,NULL,wait,true);
    km_timer_start(&run->timer,(uint64_t)(seconds*1000),run_start,run);
    return wait?KM_WAIT:KM_DONE;
}
