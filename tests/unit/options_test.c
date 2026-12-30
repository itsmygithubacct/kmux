/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "cases.h"
#include "commands.h"
#include "options.h"

/* Just enough of set-option and show-options to print what tmux prints. */
static KmOptions *server,*session_all,*window_all,*session,*window,*pane;
static KmBuf printed,errors;
static void print(const char *format, ...) {
    va_list values; va_start(values,format); char *text=km_vprintf(format,values); va_end(values);
    km_buf_printf(&printed,"%s\n",text); km_free(text);
}
static void error(char *takes) { km_buf_printf(&errors,"%s\n",takes); km_free(takes); }

static KmOptions *pick(const KmArgs *args, bool wide, const char *name, unsigned *scope) {
    const KmOptionEntry *entry=name && *name!='@'?km_option_find(name):NULL;
    bool all=km_args_has(args,'g');
    if(entry?entry->scope==KM_SCOPE_SERVER:km_args_has(args,'s')) { *scope=KM_SCOPE_SERVER; return server; }
    if((!entry || entry->scope&KM_SCOPE_PANE) && km_args_has(args,'p')) { *scope=KM_SCOPE_PANE; return pane; }
    if(entry?entry->scope&KM_SCOPE_WINDOW:wide || km_args_has(args,'w')) { *scope=KM_SCOPE_WINDOW; return all?window_all:window; }
    *scope=KM_SCOPE_SESSION; return all?session_all:session;
}
static void show_one(const KmArgs *args, const KmOption *o, const char *key, bool parent) {
    const KmOptionEntry *entry=km_option_entry(o); bool array=entry && entry->flags&KM_OPTION_ARRAY,has=true; char *text;
    if(key) text=km_option_text(o,key,false);
    else if(array) {
        if(km_option_next(o,NULL)) {
            while((key=km_option_next(o,key))) show_one(args,o,key,parent);
            return;
        }
        if(km_args_has(args,'v')) return;
        has=false; text=km_strdup("");
    } else text=km_option_text(o,NULL,false);
    if((!entry || entry->type==KM_OPTION_STRING) && !km_args_has(args,'v') && has) {
        char *quoted=km_quote(text); km_free(text); text=quoted;
    }
    if(km_args_has(args,'v')) print("%s",text);
    else print("%s%s%s%s%s%s%s",km_option_name(o),key?"[":"",key?key:"",key?"]":"",parent?"*":"",has?" ":"",text);
    km_free(text);
}
static void show_user(void *args, KmOption *o) { if(!km_option_entry(o)) show_one(args,o,NULL,false); }
static void show(const KmArgs *args) {
    unsigned scope; bool ambiguous; char *key,*name; const char *text=km_args_string(args,0);
    if(!text) {
        KmOptions *options=pick(args,false,NULL,&scope);
        km_options_each(options,show_user,(void *)args);
        for(size_t i=0;i<km_option_count;++i) {
            const KmOptionEntry *entry=&km_option_table[i];
            if(!(entry->scope&scope) || (entry->flags&KM_OPTION_HOOK && !km_args_has(args,'H'))) continue;
            const KmOption *o=km_options_get_only(options,entry->name); bool parent=!o;
            if(!o && km_args_has(args,'A')) o=km_options_get(options,entry->name);
            if(o && km_option_listed(o)) show_one(args,o,NULL,parent);
        }
        return;
    }
    if(!(name=km_option_match(text,&key,&ambiguous))) {
        if(!km_args_has(args,'q')) error(km_printf("%s option: %s",ambiguous?"ambiguous":"invalid",text));
        return;
    }
    KmOptions *options=pick(args,false,name,&scope);
    const KmOption *o=km_options_get_only(options,name); bool parent=!o;
    if(!o && km_args_has(args,'A')) o=km_options_get(options,name);
    if(o) show_one(args,o,key,parent);
    else if(*name=='@' && !km_args_has(args,'q')) error(km_printf("invalid option: %s",text));
    km_free(name); km_free(key);
}
static void set(const KmArgs *args, bool wide) {
    unsigned scope; bool ambiguous; char *key,*why=NULL; const char *text=km_args_string(args,0);
    char *name=km_option_match(text,&key,&ambiguous);
    KmOptions *options=name?pick(args,wide,name,&scope):session;
    const KmOption *o=name?km_options_get_only(options,name):NULL;
    if(name && km_args_has(args,'o') && o && (!key || km_option_item(o,key))) {
        if(!km_args_has(args,'q')) error(km_printf("already set: %s",text));
    } else {
        if(km_args_has(args,'U') && scope==KM_SCOPE_WINDOW) CHECK(km_options_unset(pane,text,&why));
        if(km_args_has(args,'u') || km_args_has(args,'U')) km_options_unset(options,text,&why);
        else {
            char *value=km_args_commands(args,1)?km_commands_print(km_args_commands(args,1),false):NULL;
            km_options_set(options,text,value?value:km_args_string(args,1),km_args_has(args,'a'),&why);
            km_free(value);
        }
        if(why && !name && km_args_has(args,'q')) km_free(why); else if(why) error(why);
    }
    km_free(name); km_free(key);
}
static char *run(const char *input, size_t length) {
    server=km_options_new(NULL); km_options_defaults(server,KM_SCOPE_SERVER);
    session_all=km_options_new(NULL); km_options_defaults(session_all,KM_SCOPE_SESSION);
    window_all=km_options_new(NULL); km_options_defaults(window_all,KM_SCOPE_WINDOW);
    session=km_options_new(session_all); window=km_options_new(window_all); pane=km_options_new(window);
    /* new-session -n does this. */
    km_options_set_number(window,"automatic-rename",0);
    KmParseInput in={.line=1}; char *why; KmCommand *command;
    KmCommandList *list=km_parse_text(input,length,&in,&why);
    if(!list) error(why);
    for(size_t i=0;list && (command=km_commands_at(list,i));++i) {
        if(!strcmp(command->entry->name,"show-options")) show(command->args);
        else set(command->args,!strcmp(command->entry->name,"set-window-option"));
    }
    km_commands_free(list);
    km_options_free(pane); km_options_free(window); km_options_free(session);
    km_options_free(window_all); km_options_free(session_all); km_options_free(server);
    km_buf_add_string(&printed,km_buf_string(&errors)); km_buf_free(&errors);
    return km_buf_take(&printed);
}

static unsigned changes; static char last_change[64];
static void on_change(KmOptions *options, const char *name) {
    (void)options; ++changes; snprintf(last_change,sizeof last_change,"%s",name);
}
static unsigned released;
static void release(void *data) { (void)data; ++released; }
static void test_interface(void) {
    KmOptions *all=km_options_new(NULL),*one=km_options_new(all); char *why,*text;
    km_options_defaults(all,KM_SCOPE_SESSION|KM_SCOPE_WINDOW);
    km_options_on_change(on_change);
    CHECK_INT(km_options_number(one,"display-time"),750);
    CHECK_TEXT(km_options_string(one,"key-table"),"root");
    CHECK(km_options_set(one,"key-tab","copy",false,&why)); CHECK_INT(changes,1); CHECK_TEXT(last_change,"key-table");
    CHECK_TEXT(km_options_string(one,"key-table"),"copy"); CHECK_TEXT(km_options_string(all,"key-table"),"root");
    CHECK(!km_options_set(one,"display-time","x",false,&why)); CHECK_TEXT(why,"value is invalid: x"); km_free(why);
    CHECK_INT(changes,1);
    CHECK(!km_options_set(one,"buffer-limit","1",false,&why)); CHECK_TEXT(why,"invalid option: buffer-limit"); km_free(why);
    CHECK(km_options_unset(one,"key-table",NULL)); CHECK_INT(changes,2);
    CHECK_TEXT(km_options_string(one,"key-table"),"root");
    km_options_set_string(one,"@x","y"); CHECK_TEXT(km_options_string(one,"@x"),"y");
    text=km_options_text(one,"@x"); CHECK_TEXT(text,"y"); km_free(text);
    text=km_options_text(one,"mouse"); CHECK_TEXT(text,"1"); km_free(text);
    text=km_options_text(one,"update-environment[1]"); CHECK_TEXT(text,"KRB5CCNAME"); km_free(text);
    text=km_options_text(one,"update-environment[99]"); CHECK_TEXT(text,""); km_free(text);
    text=km_options_text(one,"mous"); CHECK_TEXT(text,NULL);
    text=km_options_text(one,"mouse["); CHECK_TEXT(text,NULL);
    KmOption *o=km_options_get(all,"mouse");
    km_option_set_data(o,&released,release); CHECK(km_option_data(o)==&released);
    km_option_fired(o); km_option_fired(o); CHECK_INT(km_option_fire_count(o),2); CHECK(km_option_fire_time(o)>0);
    CHECK(km_options_set(all,"after-new-window[2]","display a",false,&why));
    CHECK_INT(km_commands_count(km_option_item_command(km_options_get(all,"after-new-window"),"02")),1);
    CHECK(!km_option_item_command(km_options_get(all,"after-new-window"),"1"));
    CHECK(km_options_set(all,"pane-colours[2]","red",false,&why));
    CHECK_INT(km_option_item_number(km_options_get(all,"pane-colours"),"2",-1),1);
    CHECK_INT(km_option_item_number(km_options_get(all,"pane-colours"),"3",-1),-1);
    km_options_on_change(NULL);
    km_options_free(one); km_options_free(all); CHECK_INT(released,1);
    /* Each entry must be usable: a choice in its list, a number in its range. */
    for(size_t i=0;i<km_option_count;++i) {
        const KmOptionEntry *e=&km_option_table[i];
        if(e->default_array) continue;
        text=km_option_default_text(e); CHECK(text!=NULL); km_free(text);
        if(e->type==KM_OPTION_NUMBER) CHECK(e->default_number>=e->low && e->default_number<=e->high);
        CHECK(e->help && *e->help && e->scope);
    }
}
static void test_style(void) {
    KmOptions *all=km_options_new(NULL); KmStyle style;
    km_options_defaults(all,KM_SCOPE_SESSION);
    CHECK(km_options_style_format(all,"status-style",NULL,&style)); CHECK_TEXT(km_style_print(&style),"fg=themeblack,bg=themegreen");
    km_options_free(all);
}
/* What only kmux has: found by its whole name, and in lists after it was changed. */
static void count_own(void *data, KmOption *o) { const KmOptionEntry *e=km_option_entry(o); if(e && e->flags&KM_OPTION_OWN) ++*(unsigned *)data; }
static unsigned own_listed(const KmOptions *options) { unsigned n=0; km_options_each(options,count_own,&n); return n; }
static void test_own(void) {
    KmOptions *all=km_options_new(NULL),*one=km_options_new(all); char *why=NULL,*key; bool ambiguous; km_options_defaults(all,KM_SCOPE_SERVER|KM_SCOPE_WINDOW);
    CHECK_INT(own_listed(all),0); CHECK_INT(km_options_number(all,"graphics-limit"),320); CHECK(!km_option_match("graphics-lim",&key,&ambiguous)); CHECK(!ambiguous);
    CHECK(km_options_set(all,"graphics-limit","100",false,&why)); CHECK_INT(own_listed(all),1); CHECK(km_options_set(all,"graphics-limit","320",false,&why)); CHECK_INT(own_listed(all),0);
    CHECK(km_options_set(one,"allow-graphics","on",false,&why)); CHECK_INT(own_listed(one),1); /* it hides what the others have */
    CHECK(!km_options_set(all,"graphics-limit","0",false,&why)); km_free(why); km_options_free(one); km_options_free(all);
}
int main(void) {
    run_cases("data/options.txt",run); run_cases("data/styles.txt",run);
    test_interface(); test_style(); test_own();
    return test_result();
}
