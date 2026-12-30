/* SPDX-License-Identifier: MIT */
#include "cmd.h"
#include "tty.h"
#include "control.h"
#include "files.h"
#include "jobs.h"
#include "json.h"
#include "variables.h"
#include "utf8.h"
#include "vt.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* Commands that only show something: display-message, show-messages and list-commands. */

static void print_line(void *data, const char *line) { km_item_print(data,"%s",line); }
static void print_value(void *data, const char *name, const char *value) { km_item_print(data,"%s=%s",name,value); }

/* display-message -I: what the client reads goes to an empty pane. */
typedef struct { KmItem *item; uint32_t pane; } Input;
static bool input_part(void *data, KmBuf *contents) {
    const Input *input=data; KmPane *pane=km_pane_by_id(input->pane); if(!pane) return false;
    km_vt_feed(pane->vt,km_buf_data(contents),km_buf_length(contents)); km_pane_redraw(pane);
    return true;
}
static void input_done(void *data, int error, KmBuf *contents) {
    Input *input=data; (void)error; (void)contents;
    if(!km_pane_by_id(input->pane) && input->item->client) input->item->client->exit_status=1;
    km_item_continue(input->item); km_free(input);
}
KmResult km_input_start(KmItem *item, KmPane *pane) {
    KmClient *client=item->client;
    if(!pane->empty) { km_item_error(item,"pane is not empty"); return KM_FAILED; }
    if(!client || client->session || client->flags&(KM_CLIENT_DEAD|KM_CLIENT_EXITING)) return KM_DONE;
    Input *input=km_alloc(sizeof(*input)); *input=(Input){item,pane->id};
    km_file_read_parts(client,"-",input_part,input_done,input);
    return KM_WAIT;
}

/* Reads a text as JSON and writes it in one way. NULL after an error. */
static char *normal_json(KmItem *item, const char *text) {
    char *error=NULL; KmJson *json=km_json_parse(text,&error);
    if(!json) { km_item_error(item,"%s",error); km_free(error); return NULL; }
    char *out=km_json_print(json); km_json_free(json);
    return out;
}
static void show_message(KmItem *item, const char *text, int delay) {
    KmClient *client=item->target_client; const KmArgs *args=item->command->args;
    if(!item->client) km_item_error(item,"%s",text);
    else if(km_args_has(args,'p')) km_item_print(item,"%s",text);
    else if(client && client->flags&KM_CLIENT_CONTROL) km_control_line(client,"%%message %s",text);
    else if(client) {
        km_client_message(client,delay,text);
        if(delay<0 && client->session) delay=(int)km_options_number(client->session->options,"display-time");
        if(delay && km_args_has(args,'N')) client->message_ignore_keys=true;
        client->message_ignore_styles=false; client->message_no_freeze=km_args_has(args,'C');
    }
}
KmResult km_cmd_display_message(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmScope scope=item->target; int64_t delay=-1; bool json=km_args_has(args,'j');
    if(km_args_has(args,'I') && !json) return scope.pane?km_input_start(item,scope.pane):KM_DONE;
    if(km_args_has(args,'F') && km_args_count(args)) { km_item_error(item,"only one of -F or argument must be given"); return KM_FAILED; }
    if(km_args_has(args,'d') && !km_flag_number(item,args,'d',"delay",0,UINT_MAX,&delay)) return KM_FAILED;
    if(delay>INT_MAX) delay=INT_MAX;
    const char *text=km_args_count(args)?km_args_string(args,0):km_args_get(args,'F');
    if(!text) text=json?"":"[#{session_name}] #{window_index}:#{window_name}, current pane #{pane_index} - (%H:%M %d-%b-%y)";
    /* -c says where the message goes. For the format that client is only right if it shows the session. */
    KmClient *client=item->target_client;
    scope.client=client && client->session==scope.session?client:scope.session?km_target_best_client(scope.session):NULL;
    KmFormat *format=km_item_format(item,&scope);
    if(km_args_has(args,'v')) km_format_on_log(format,print_line,item);
    if(km_args_has(args,'a') && !json) {
        km_variables_each(&scope,print_value,item); km_format_each(format,print_value,item);
        km_format_free(format); return KM_DONE;
    }
    char *message=km_args_has(args,'l')?km_strdup(text):km_format_expand_time(format,text);
    if(json) { char *normal=normal_json(item,message); km_free(message); message=normal; }
    if(message) show_message(item,message,(int)delay);
    km_format_free(format);
    KmResult result=message?KM_DONE:KM_FAILED; km_free(message);
    return result;
}

static bool print_terminals(KmItem *item) {
    const KmClient *only=km_args_has(item->command->args,'t')?item->target_client:NULL; unsigned count=0;
    for(size_t i=0;i<km_server.clients.count;++i) {
        const KmClient *client=km_server.clients.items[i]; char *line;
        if(!client->tty || (only && client!=only)) continue;
        km_item_print(item,"Terminal %u: %s for %s, flags=0x%x:",count++,client->term,client->name,km_tty_flags(client->tty));
        for(unsigned n=0;(line=km_tty_describe(client->tty,n));++n) { km_item_print(item,"%s",line); km_free(line); }
    }
    return count>0;
}
KmResult km_cmd_show_messages(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; bool blank=km_args_has(args,'T') && print_terminals(item);
    if(km_args_has(args,'J')) km_jobs_print(item,blank);
    if(km_args_has(args,'T') || km_args_has(args,'J')) return KM_DONE;
    KmScope scope=km_target_scope(item);
    /* Printing can add messages, and the oldest go then. */
    KmStrings messages={0};
    for(size_t i=0;i<km_server.messages.count;++i) km_strings_add(&messages,km_server.messages.items[i]);
    for(size_t i=messages.count;i;--i) {
        char *text; long long time=strtoll(messages.items[i-1],&text,10); KmFormat *format=km_item_format(item,&scope);
        km_format_add(format,"message_text","%s",*text?text+1:text); km_format_add(format,"message_number","%zu",i-1);
        km_format_add_time(format,"message_time",time);
        char *line=km_format_expand(format,"#{t/p:message_time}: #{message_text}");
        km_item_print(item,"%s",line); km_free(line); km_format_free(format);
    }
    km_strings_free(&messages);
    return KM_DONE;
}

static void print_command(KmItem *item, const KmCommandEntry *entry) {
    const char *text=km_args_get(item->command->args,'F'); KmScope none={0}; KmFormat *format=km_item_format(item,&none);
    km_format_add(format,"command_list_name","%s",entry->name); km_format_add(format,"command_list_alias","%s",entry->alias?entry->alias:"");
    km_format_add(format,"command_list_usage","%s",entry->usage?entry->usage:"");
    char *line=km_format_expand(format,text?text:"#{command_list_name}#{?command_list_alias, (#{command_list_alias}),} #{command_list_usage}");
    if(*line) km_item_print(item,"%s",line);
    km_free(line); km_format_free(format);
}
KmResult km_cmd_list_commands(KmCommand *command, KmItem *item) {
    const char *name=km_args_string(command->args,0); char *error=NULL;
    for(size_t i=0;!name && i<km_command_count;++i) print_command(item,km_command_table[i]);
    if(!name) return KM_DONE;
    const KmCommandEntry *entry=km_command_find(name,&error);
    if(!entry) { km_item_error(item,"%s",error); km_free(error); return KM_FAILED; }
    print_command(item,entry);
    return KM_DONE;
}
