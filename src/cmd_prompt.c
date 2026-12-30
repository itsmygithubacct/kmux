/* SPDX-License-Identifier: MIT */
/* command-prompt, confirm-before, show-prompt-history and clear-prompt-history. */
#include "cmd.h"
#include "prompt.h"
#include <string.h>

static KmResult report(KmItem *item, void *data) { km_item_error(item,"%s",(char *)data); km_free(data); return KM_DONE; }
/* The command that opened the prompt goes on. */
static void go_on(KmItem **item) {
    KmItem *i=*item; if(!i) return;
    *item=NULL; km_item_continue(i);
    /* Nobody runs the queue of a client that has gone. This frees what is in it. */
    KmClient *client=i->client; if(!client || !(client->flags&KM_CLIENT_DEAD)) return;
    km_client_ref(client); km_queue_client_lost(client); km_client_unref(client);
}

/* ---- command-prompt: one question after the other, then a command with the answers. */
typedef struct {
    KmItem *item;                /* waits for the end, NULL with -b or -i */
    KmDeferred *commands; unsigned flags; bool in_pane; uint32_t pane;
    KmStrings labels,inputs; size_t current; KmStrings answers;
} Asking;
static void asking_free(void *data) {
    Asking *a=data; go_on(&a->item);
    km_strings_free(&a->labels); km_strings_free(&a->inputs); km_strings_free(&a->answers); km_deferred_free(a->commands); km_free(a);
}
static void run(Asking *a, KmClient *client) {
    char *error; KmCommandList *list=km_deferred_commands(a->commands,a->answers.items,(unsigned)a->answers.count,&error);
    if(!list) km_queue_append_callback(client,"error",report,error);
    else { if(a->item) km_queue_insert(a->item,list,NULL); else km_queue_append(client,list,NULL); km_commands_free(list); }
}
static bool answered(void *data, KmClient *client, const char *text, KmPromptKey how) {
    Asking *a=data; bool incremental=(a->flags&KM_PROMPT_INCREMENTAL)!=0;
    if(!text || how==KM_PROMPT_MOVED || (how==KM_PROMPT_CLOSED && incremental)) { go_on(&a->item); return true; }
    km_strings_add(&a->answers,text);
    if(how==KM_PROMPT_CLOSED && ++a->current<a->labels.count) {
        const char *label=a->labels.items[a->current],*input=a->inputs.items[a->current]; KmPane *pane;
        if(!a->in_pane) { km_prompt_update(client->prompt,label,input); km_client_redraw_status(client); }
        else if((pane=km_pane_by_id(a->pane))) km_pane_update_prompt(pane,label,input);
        return false;
    }
    run(a,client);
    if(incremental) { km_strings_free(&a->answers); return false; } /* the next change is a new answer */
    go_on(&a->item); return true;
}
/* Parts between commas. */
static void split(KmStrings *out, const char *text, const char *after) {
    for(;;) {
        size_t n=strcspn(text,","); km_strings_take(out,km_printf("%.*s%s",(int)n,text,after));
        if(!text[n]) return;
        text+=n+1;
    }
}
static unsigned prompt_flags(const KmArgs *args) {
    static const struct { char flag; unsigned value; } kinds[]={{'1',KM_PROMPT_SINGLE},{'N',KM_PROMPT_NUMERIC},{'i',KM_PROMPT_INCREMENTAL},
                                                                {'k',KM_PROMPT_KEY},{'e',KM_PROMPT_BACKSPACE_EXIT}};
    unsigned flags=(km_args_has(args,'C')?KM_PROMPT_NO_FREEZE:0)|(km_args_has(args,'P')?KM_PROMPT_IN_PANE:0);
    for(size_t i=0;i<KM_COUNT(kinds);++i) if(km_args_has(args,kinds[i].flag)) return flags|kinds[i].value; /* the first one counts */
    return flags;
}
KmResult km_cmd_command_prompt(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmClient *client=item->target_client; KmPane *pane=item->target.pane;
    bool in_pane=km_args_has(args,'P'),wait=!km_args_has(args,'b') && !km_args_has(args,'i');
    if(in_pane?!pane || pane->prompt:client->prompt!=NULL) return KM_DONE;
    const char *type_name=km_args_get(args,'T'),*labels=km_args_get(args,'p'),*inputs=km_args_get(args,'I');
    KmPromptType type=type_name?km_prompt_type(type_name):KM_PROMPT_COMMAND;
    if(type==KM_PROMPT_INVALID) { km_item_error(item,"unknown type: %s",type_name); return KM_FAILED; }

    Asking *a=km_alloc(sizeof(*a));
    *a=(Asking){.item=wait?item:NULL,.flags=prompt_flags(args),.in_pane=in_pane,.pane=pane?pane->id:0,
                .commands=km_deferred_new(command,item,0,"%1",wait,km_args_has(args,'F'))};
    char *own=NULL; const char *space=" ";
    if(!labels && km_args_count(args)) { char *name=km_deferred_name(a->commands); labels=own=km_printf("(%s)",name); km_free(name); }
    else if(!labels) { labels=":"; space=""; }
    if(km_args_has(args,'l')) { km_strings_add(&a->labels,labels); km_strings_add(&a->inputs,inputs?inputs:""); }
    else { split(&a->labels,labels,space); split(&a->inputs,inputs?inputs:"",""); }
    while(a->inputs.count<a->labels.count) km_strings_add(&a->inputs,"");
    km_free(own);

    KmPromptStart start={.scope=&item->target,.label=a->labels.items[0],.input=a->inputs.items[0],.type=type,.flags=a->flags,
                         .entered=answered,.freed=asking_free,.data=a};
    if(in_pane) km_pane_prompt(pane,client,&start); else km_client_prompt(client,&start);
    if(!wait) return KM_DONE;
    item->takes_keys=true; return KM_WAIT;
}

/* ---- confirm-before */
typedef struct { KmItem *item; KmCommandList *commands; char key; bool enter; } Confirm;
static void confirm_end(Confirm *c, int status) {
    KmClient *asked=c->item?c->item->client:NULL;
    if(asked && !asked->session) asked->exit_status=status;
    go_on(&c->item);
}
static void confirm_free(void *data) {
    /* tmux lets the command wait for ever if the client goes away. */
    Confirm *c=data; confirm_end(c,1); km_commands_free(c->commands); km_free(c);
}
static bool confirmed(void *data, KmClient *client, const char *text, KmPromptKey how) {
    Confirm *c=data; (void)how;
    bool yes=text && (*text==c->key || (*text=='\r' && c->enter)) && !(client->flags&KM_CLIENT_DEAD);
    if(yes) { if(c->item) km_queue_insert(c->item,c->commands,NULL); else km_queue_append(client,c->commands,NULL); }
    confirm_end(c,!yes); return true;
}
KmResult km_cmd_confirm_before(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; const char *key=km_args_get(args,'c'),*text=km_args_get(args,'p'); bool wait=!km_args_has(args,'b');
    KmCommandList *commands=km_argument_commands(command,item,0,true); if(!commands) return KM_FAILED;
    if(key && (*key<=31 || *key>=127 || key[1])) { km_item_error(item,"invalid confirm key"); km_commands_free(commands); return KM_FAILED; }
    Confirm *c=km_alloc(sizeof(*c)); *c=(Confirm){.item=wait?item:NULL,.commands=commands,.key=key?*key:'y',.enter=km_args_has(args,'y')};
    char *label=text?km_printf("%s ",text):
        km_printf("Confirm '%s'? (%c/n) ",km_commands_count(commands)?km_commands_at(commands,0)->entry->name:"",c->key);
    KmPromptStart start={.scope=&item->target,.label=label,.type=KM_PROMPT_COMMAND,.flags=KM_PROMPT_SINGLE,
                         .entered=confirmed,.freed=confirm_free,.data=c};
    km_client_prompt(item->target_client,&start); km_free(label);
    if(!wait) return KM_DONE;
    item->takes_keys=true; return KM_WAIT;
}

/* ---- History */
static bool history_types(KmItem *item, int *first, int *last) {
    const char *name=km_args_get(item->command->args,'T'); *first=0; *last=KM_PROMPT_TYPES-1;
    if(!name) return true;
    KmPromptType type=km_prompt_type(name);
    if(type==KM_PROMPT_INVALID) { km_item_error(item,"invalid type: %s",name); return false; }
    *first=*last=(int)type; return true;
}
KmResult km_cmd_show_prompt_history(KmCommand *command, KmItem *item) {
    int first,last; (void)command; if(!history_types(item,&first,&last)) return KM_FAILED;
    for(int type=first;type<=last;++type) {
        size_t count=km_prompt_history_count((KmPromptType)type);
        km_item_print(item,"History for %s:\n",km_prompt_type_name((KmPromptType)type));
        for(size_t i=0;i<count;++i) km_item_print(item,"%zu: %s",i+1,km_prompt_history_line((KmPromptType)type,i));
        km_item_print(item,"%s","");
    }
    return KM_DONE;
}
KmResult km_cmd_clear_prompt_history(KmCommand *command, KmItem *item) {
    int first,last; (void)command; if(!history_types(item,&first,&last)) return KM_FAILED;
    for(int type=first;type<=last;++type) km_prompt_history_clear((KmPromptType)type);
    return KM_DONE;
}
