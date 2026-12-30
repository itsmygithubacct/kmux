/* SPDX-License-Identifier: MIT */
#include "environ.h"
#include "keys.h"
#include "model.h"
#include "options.h"
#include "queue.h"
#include "test.h"
#include "variables.h"

/* The order in which commands run, with a few commands that only say that they ran. */
static KmBuf said; static KmItem *waiting; static unsigned fails;
static void say(const char *word) { km_buf_printf(&said,"%s%s",km_buf_length(&said)?" ":"",word); }
static KmCommandList *parse(const char *text) {
    char *error=NULL; KmParseInput input={0}; KmCommandList *list=km_parse_text(text,strlen(text),&input,&error);
    if(!list) { fprintf(stderr,"%s: %s\n",text,error); exit(1); }
    return list;
}
static KmResult run_say(KmCommand *c, KmItem *i) { (void)i; say(km_args_string(c->args,0)); return KM_DONE; }
static KmResult run_fail(KmCommand *c, KmItem *i) { (void)c; (void)i; say("fail"); return KM_FAILED; }
static KmResult run_once(KmCommand *c, KmItem *i) { (void)c; (void)i; say("once"); return fails++?KM_DONE:KM_FAILED; }
static KmResult run_wait(KmCommand *c, KmItem *i) { (void)c; say("wait"); waiting=i; return KM_WAIT; }
static KmResult run_early(KmCommand *c, KmItem *i) { (void)c; say("early"); km_item_continue(i); return KM_WAIT; }
/* Each argument is a list of its own that goes in after this command. */
static KmResult run_insert(KmCommand *c, KmItem *i) {
    say("insert");
    for(unsigned n=0;n<km_args_count(c->args);++n) { KmCommandList *list=parse(km_args_string(c->args,n)); km_queue_insert(i,list,NULL); km_commands_free(list); }
    return KM_DONE;
}
static KmResult run_append(KmCommand *c, KmItem *i) {
    KmCommandList *list=parse(km_args_string(c->args,0)); (void)i; km_queue_append(NULL,list,NULL); km_commands_free(list);
    km_queues_run(); say("append"); return KM_DONE; /* nothing runs inside of a command */
}
/* What a command knows about where it comes from. */
static KmResult run_origin(KmCommand *c, KmItem *i) {
    (void)c; KmFormat *f=km_item_format(i,&(KmScope){0}); char *text=km_format_expand(f,"#{who}");
    km_buf_printf(&said,"%s[%s %s%s]",km_buf_length(&said)?" ":"",i->key==KM_KEY_NONE?"none":km_key_name(i->key,false),text,km_item_repeat(i)?" repeat":"");
    km_free(text); km_format_free(f); return KM_DONE;
}
/* The same event for other commands, as source-file does it: without the formats. */
static KmResult run_pass_on(KmCommand *c, KmItem *i) {
    KmOrigin origin=km_item_origin(i,NULL); KmCommandList *list=parse("origin"); (void)c; km_queue_insert(i,list,&origin); km_commands_free(list); return KM_DONE;
}
#define COMMAND(n,least,most) &(const KmCommandEntry){.name=#n,.args={"",least,most,NULL},.usage="",.run=run_##n}
const KmCommandEntry *const km_command_table[]={COMMAND(append,1,1),COMMAND(early,0,0),COMMAND(fail,0,0),COMMAND(insert,0,-1),COMMAND(once,0,0),
    COMMAND(origin,0,0),&(const KmCommandEntry){.name="pass-on",.args={"",0,0,NULL},.usage="",.run=run_pass_on},COMMAND(say,1,1),COMMAND(wait,0,0)};
const size_t km_command_count=KM_COUNT(km_command_table);

static KmResult callback(KmItem *i, void *data) { (void)i; say(data); return KM_DONE; }
static KmResult bad_callback(KmItem *i, void *data) { (void)i; say(data); return KM_FAILED; }
static KmResult insert_callback(KmItem *i, void *data) {
    say(data); KmCommandList *list=parse("say x ; say y"); km_queue_insert(i,list,NULL); km_commands_free(list);
    km_queue_insert_callback(i,"after",callback,"z"); return KM_DONE;
}
static void append(const char *text, const KmOrigin *origin) { KmCommandList *list=parse(text); km_queue_append(NULL,list,origin); km_commands_free(list); }
static void check_said(const char *expected) { char *text=km_buf_take(&said); CHECK_TEXT(text?text:"",expected); km_free(text); said=(KmBuf){0}; }
static void check(const char *text, const char *expected) { append(text,NULL); km_queues_run(); check_said(expected); CHECK(!km_queue_running(NULL)); }
static void go_on(const char *expected) { KmItem *i=waiting; waiting=NULL; CHECK(i!=NULL); if(i) km_item_continue(i); km_queues_run(); check_said(expected); }

int main(void) {
    km_server.options=km_options_new(NULL); km_options_defaults(km_server.options,KM_SCOPE_SERVER);
    km_server.session_options=km_options_new(NULL); km_options_defaults(km_server.session_options,KM_SCOPE_SESSION);
    km_server.window_options=km_options_new(NULL); km_options_defaults(km_server.window_options,KM_SCOPE_WINDOW);
    km_server.environ=km_environ_new(); km_variables_init();

    check("say a ; say b\nsay c","a b c"); check("","");
    /* A mistake ends its line, and only that. */
    check("say a ; fail ; say b\nsay c","a fail c"); check("fail\nfail ; say a\nsay b","fail fail b");

    /* What waits stops all that is behind it. */
    append("say a ; wait ; say b\nsay c",NULL); append("say d",NULL); km_queues_run(); check_said("a wait"); km_queues_run(); check_said("");
    CHECK(!km_queue_running(NULL)); go_on("b c d"); /* only inside of a command is one running */
    append("wait ; wait",NULL); km_queues_run(); check_said("wait"); go_on("wait"); go_on("");
    check("early ; say a","early a"); /* it was ready before it said that it waits */

    /* Inserted lists come before the rest, in the order they were made, and each is a line of its own. */
    check("insert 'say a ; say b' 'say c' ; say d","insert a b c d");
    check("insert 'insert \"say a\" ; say b' 'say c' ; say d","insert insert a b c d");
    check("insert 'say a ; fail ; say b' 'say c' ; say d","insert a fail c d");
    append("insert 'wait ; say a' 'say b' ; say c",NULL); km_queues_run(); check_said("insert wait"); go_on("a b c");
    append("wait ; say b",NULL); km_queues_run(); check_said("wait");
    KmCommandList *list=parse("say a"); km_queue_insert(waiting,list,NULL); km_commands_free(list); go_on("a b"); /* while it waits */
    check("append 'say b' ; say a","append a b");

    /* The same list twice at once: the mistake of the first run is not one of the second. */
    list=parse("once ; say a"); km_queue_append(NULL,list,NULL); km_queue_append(NULL,list,NULL); km_commands_free(list); km_queues_run(); check_said("once once a");

    km_queue_append_callback(NULL,"one",bad_callback,"one"); km_queue_append_callback(NULL,"two",insert_callback,"two"); append("say a",NULL);
    km_queues_run(); check_said("one two x y z a");

    /* Where commands come from. */
    KmFormat *formats=km_format_new(NULL); km_format_add(formats,"who","%s","me");
    KmOrigin origin={.key=km_key_parse("F5"),.formats=formats,.repeat=true}; append("origin ; insert origin ; pass-on",&origin); km_format_free(formats);
    km_queues_run(); check_said("[F5 me repeat] insert [F5 me repeat] [F5  repeat]"); check("origin","[none ]");

    km_environ_free(km_server.environ); km_options_free(km_server.options); km_options_free(km_server.session_options); km_options_free(km_server.window_options);
    return test_result();
}
