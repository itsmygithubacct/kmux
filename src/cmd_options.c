/* SPDX-License-Identifier: MIT */
#include "cmd.h"
#include "events.h"
#include "monitor.h"
#include <string.h>

/* set-option, show-options and their relatives for windows and hooks. */

static const char show_template[]="#{?option_value_only,#{option_value},#{option_name}#{?option_has_array_key,[#{option_array_key}],}"
    "#{?option_is_parent,*,}#{?option_has_value, #{?option_is_string,#{q/a:option_value},#{option_value}},}}";

/* ---- Which options */
static unsigned missing(KmItem *item, const char *what, char **error) {
    const char *target=km_args_get(item->command->args,'t');
    *error=target?km_printf("no such %s: %s",what,target):km_printf("no current %s",what);
    return 0;
}
static unsigned pane_scope(KmItem *item, KmOptions **out, char **error) {
    if(!item->target.pane) return missing(item,"pane",error);
    *out=item->target.pane->options; return KM_SCOPE_PANE;
}
static unsigned window_scope(KmItem *item, KmOptions **out, char **error) {
    if(km_args_has(item->command->args,'g')) *out=km_server.window_options;
    else if(!item->target.winlink) return missing(item,"window",error);
    else *out=item->target.winlink->window->options;
    return KM_SCOPE_WINDOW;
}
static unsigned session_scope(KmItem *item, KmOptions **out, char **error) {
    if(km_args_has(item->command->args,'g')) *out=km_server.session_options;
    else if(!item->target.session) return missing(item,"session",error);
    else *out=item->target.session->options;
    return KM_SCOPE_SESSION;
}
static unsigned scope_from_flags(KmItem *item, bool window, KmOptions **out, char **error) {
    const KmArgs *args=item->command->args;
    if(km_args_has(args,'s')) { *out=km_server.options; return KM_SCOPE_SERVER; }
    if(km_args_has(args,'p')) return pane_scope(item,out,error);
    return window || km_args_has(args,'w')?window_scope(item,out,error):session_scope(item,out,error);
}
/* 0 and *error if there is none. The name of an option decides, so -w and -s are only for @options. */
static unsigned scope_from_name(KmItem *item, bool window, const char *name, KmOptions **out, char **error) {
    if(*name=='@') return scope_from_flags(item,window,out,error);
    const KmOptionEntry *entry=km_option_find(name);
    if(!entry) { *error=km_printf("unknown option: %s",name); return 0; }
    if(entry->scope&KM_SCOPE_SERVER) { *out=km_server.options; return KM_SCOPE_SERVER; }
    if(entry->scope&KM_SCOPE_SESSION) return session_scope(item,out,error);
    if(entry->scope&KM_SCOPE_PANE && km_args_has(item->command->args,'p')) return pane_scope(item,out,error);
    return window_scope(item,out,error);
}
static KmResult failed(KmItem *item, char *error) { km_item_error(item,"%s",error); km_free(error); return KM_FAILED; }

/* ---- Hooks that watch a format, set-hook -B */
typedef struct { KmOptions *options; KmScope scope; KmMonitorKind kind; uint32_t id; char *format; KmMonitor *monitor; } Watch;
static void watch_free(void *data) { Watch *watch=data; km_monitor_free(watch->monitor); km_free(watch->format); km_free(watch); }
static void watch_changed(void *data, const KmMonitorChange *change) {
    const Watch *watch=data; KmSession *session=change->session; KmWinlink *place=change->place; KmPane *pane=change->pane;
    if(!session && place) session=place->session;
    KmWindow *window=place?place->window:pane?pane->window:NULL; KmScope scope=watch->scope;
    if(session) {
        KmWinlink *at=place?place:session->current;
        scope=(KmScope){.session=session,.winlink=at,.pane=pane?pane:at?at->window->active:NULL};
    }
    if(!km_target_valid(&scope)) km_target_best(NULL,KM_FIND_QUIET,&scope);
    KmFormat *values=km_format_new(&scope);
    km_format_add(values,"hook","%s",change->name); km_format_add(values,"hook_event","%s",change->name);
    km_format_add(values,"hook_value","%s",change->value?change->value:""); km_format_add(values,"hook_last","%s",change->before?change->before:"");
    km_event_describe(values,session,window,place?place->index:-1,pane,change->client);
    km_event_tell(change->name,&scope,values);
    KmOption *option=km_options_get_only(watch->options,change->name);
    if(option) {
        km_option_fired(option);
        char *text=km_option_text(option,NULL,false),*expanded=km_format_expand(values,text);
        KmOrigin origin={.scope=scope,.no_hooks=true,.formats=values};
        km_hook_text(NULL,change->name,expanded,&origin);
        km_free(text); km_free(expanded);
    }
    km_format_free(values);
}
static KmResult set_watch(KmItem *item, const char *text, const char *name, KmMonitorKind kind, uint32_t id, const char *format) {
    const KmArgs *args=item->command->args; char *error=NULL; KmOptions *options;
    if(*name!='@') { km_item_error(item,"monitor hook name must start with @"); return KM_FAILED; }
    if(!scope_from_name(item,false,name,&options,&error)) return failed(item,error);
    KmOption *option=km_options_get_only(options,name); (void)text;
    if(km_args_has(args,'u')) { if(option) km_option_set_data(option,NULL,NULL); return KM_DONE; }
    if(km_args_count(args) && !(km_args_has(args,'o') && option)) {
        const char *command=km_args_string(args,0); char *expanded=km_args_has(args,'F')?km_expand_target(item,command):NULL;
        bool good=km_options_set(options,name,expanded?expanded:command,km_args_has(args,'a') && option,&error);
        km_free(expanded);
        if(!good) return failed(item,error);
    }
    if(!km_options_get_only(options,name)) km_options_set_string(options,name,"");
    option=km_options_get_only(options,name);
    bool global=options==km_server.options || options==km_server.session_options || options==km_server.window_options;
    Watch *watch=km_alloc(sizeof(*watch));
    *watch=(Watch){.options=options,.scope=item->target,.kind=kind,.id=id,.format=km_strdup(format)};
    watch->monitor=km_monitor_new(NULL,global?NULL:item->target.session,watch_changed,watch);
    km_option_set_data(option,watch,watch_free);
    km_monitor_add(watch->monitor,name,kind,id,format,km_args_has(args,'T')?KM_MONITOR_TRUE:0);
    return KM_DONE;
}
static char *watch_target(const Watch *watch) {
    if(watch->kind==KM_MONITOR_PANE) return km_printf("%%%u",watch->id);
    if(watch->kind==KM_MONITOR_WINDOW) return km_printf("@%u",watch->id);
    return km_strdup(watch->kind==KM_MONITOR_PANES?"%*":watch->kind==KM_MONITOR_WINDOWS?"@*":"");
}
char *km_hook_watch_text(const KmOption *option) {
    const Watch *watch=km_option_data(option); if(!watch) return NULL;
    char *target=watch_target(watch),*text=km_printf("%s:%s:%s",km_option_name(option),target,watch->format); km_free(target);
    return text;
}
unsigned km_hook_fired(const KmOption *option, int64_t *time) {
    const Watch *watch=km_option_data(option); unsigned count=0; *time=0;
    if(watch) { km_monitor_fired(watch->monitor,km_option_name(option),&count,time); return count; }
    *time=km_option_fire_time(option); return km_option_fire_count(option);
}
static KmResult watch_hook(KmItem *item) {
    const KmArgs *args=item->command->args; const char *text=km_args_get(args,'B'); char *name=NULL,*format=NULL; KmMonitorKind kind; uint32_t id;
    if(km_args_count(args)>1) { km_item_error(item,"too many arguments"); return KM_FAILED; }
    if(!km_monitor_parse(text,&name,&kind,&id,&format)) {
        if(!km_args_has(args,'u')) { km_item_error(item,"invalid subscription: %s",text); return KM_FAILED; }
        name=km_strdup(text); kind=KM_MONITOR_SESSION; id=0;
    }
    KmResult result=set_watch(item,text,name,kind,id,format);
    km_free(name); km_free(format);
    return result;
}

/* ---- Setting */
/* set-hook -E: makes an event of the user's own happen. */
static KmResult fire(KmItem *item) {
    const KmArgs *args=item->command->args; const KmScope *target=&item->target;
    if(km_args_count(args)!=1) { km_item_error(item,km_args_count(args)?"too many arguments":"missing argument"); return KM_FAILED; }
    char *name=km_expand_target(item,km_args_string(args,0));
    if(*name!='@') { km_item_error(item,"event name must start with @"); km_free(name); return KM_FAILED; }
    KmFormat *values=km_format_new(target); const KmWinlink *place=target->winlink;
    km_event_describe(values,target->session,place?place->window:NULL,place?place->index:-1,target->pane,item->client);
    km_event_fire(name,target,values);
    km_format_free(values); km_free(name);
    return KM_DONE;
}
/* What to do with one option, once its scope is known. */
static bool change(KmItem *item, const char *argument, const char *name, const char *key, unsigned scope, KmOptions *options, const char *value,
                   char **error) {
    const KmArgs *args=item->command->args; KmOption *own=km_options_get_only(options,name); const KmOptionEntry *entry=km_option_find(name);
    if(key && (!entry || !(entry->flags&KM_OPTION_ARRAY))) { *error=km_printf("not an array: %s",argument); return false; }
    if(km_args_has(args,'o') && !km_args_has(args,'u') && own && (!key || km_option_item(own,key))) {
        if(km_args_has(args,'q')) return true;
        *error=km_printf("already set: %s",argument); return false;
    }
    if(km_args_has(args,'U') && scope==KM_SCOPE_WINDOW && item->target.winlink) {
        const KmList *panes=&item->target.winlink->window->panes;
        for(size_t i=0;i<panes->count;++i) {
            KmOptions *pane=((KmPane *)panes->items[i])->options;
            if(km_options_get_only(pane,name) && !km_options_unset(pane,argument,error)) return false;
        }
    }
    if(km_args_has(args,'u') || km_args_has(args,'U')) return !own || km_options_unset(options,argument,error);
    return km_options_set(options,argument,value,km_args_has(args,'a'),error);
}
static KmResult set(KmItem *item, bool window, bool hook) {
    const KmArgs *args=item->command->args; char *key=NULL,*error=NULL,*expanded=NULL; bool ambiguous; KmOptions *options;
    if(hook && km_args_has(args,'E')) return fire(item);
    if(hook && km_args_has(args,'B')) return watch_hook(item);
    if(!km_args_count(args)) { km_item_error(item,"missing argument"); return KM_FAILED; }
    char *argument=km_expand_target(item,km_args_string(args,0));
    if(hook && km_args_has(args,'R')) { /* runs it now */
        KmFormat *values=km_format_new(&item->target);
        km_hook_run(item,argument,&item->target,values);
        km_format_free(values); km_free(argument);
        return KM_DONE;
    }
    char *name=km_option_match(argument,&key,&ambiguous); const char *value=km_args_string(args,1);
    if(!name) error=km_printf("%s option: %s",ambiguous?"ambiguous":"invalid",argument);
    else {
        if(value && km_args_has(args,'F')) value=expanded=km_expand_target(item,value);
        unsigned scope=scope_from_name(item,window,name,&options,&error);
        if(scope) {
            if(change(item,argument,name,key,scope,options,value,&error)) {
                if(hook && *name=='@' && !km_args_has(args,'u')) km_event_add_user(name);
            } else { km_item_error(item,"%s",error); km_free(error); error=NULL; km_free(name); name=NULL; }
        }
    }
    /* -q is only for options that do not exist or have no place. */
    bool failure=!name || error; if(error && km_args_has(args,'q')) failure=false;
    else if(error) km_item_error(item,"%s",error);
    km_free(error); km_free(argument); km_free(name); km_free(key); km_free(expanded);
    return failure?KM_FAILED:KM_DONE;
}
KmResult km_cmd_set_option(KmCommand *command, KmItem *item) { (void)command; return set(item,false,false); }
KmResult km_cmd_set_window_option(KmCommand *command, KmItem *item) { (void)command; return set(item,true,false); }
KmResult km_cmd_set_hook(KmCommand *command, KmItem *item) { (void)command; return set(item,false,true); }

/* ---- Showing */
static void add_flag(KmFormat *format, const char *name, bool value) { km_format_add(format,name,"%d",value); }
static KmFormat *describe(KmItem *item, const KmOption *option, const char *key, const char *value, bool parent, bool has_value) {
    const KmOptionEntry *entry=km_option_entry(option); KmScope scope=km_target_scope(item); KmFormat *format=km_item_format(item,&scope);
    km_format_add(format,"option_name","%s",km_option_name(option)); km_format_add(format,"option_value","%s",value);
    add_flag(format,"option_value_only",km_args_has(item->command->args,'v')); add_flag(format,"option_is_parent",parent);
    add_flag(format,"option_is_array",entry && entry->flags&KM_OPTION_ARRAY); add_flag(format,"option_is_string",!entry || entry->type==KM_OPTION_STRING);
    add_flag(format,"option_is_hook",entry && entry->flags&KM_OPTION_HOOK); add_flag(format,"option_is_user",!entry);
    add_flag(format,"option_has_value",has_value); km_format_add(format,"option_array_key","%s",key?key:""); add_flag(format,"option_has_array_key",key!=NULL);
    return format;
}
static void print_with(KmItem *item, KmFormat *format, const char *template) {
    const char *own=km_args_get(item->command->args,'F'); char *line=km_format_expand(format,own?own:template);
    km_item_print(item,"%s",line); km_free(line); km_format_free(format);
}
static void print_one(KmItem *item, const KmOption *option, const char *key, bool parent, bool hooks) {
    const KmArgs *args=item->command->args; const KmOptionEntry *entry=km_option_entry(option);
    bool array=!key && entry && entry->flags&KM_OPTION_ARRAY; const char *first=array?km_option_next(option,NULL):NULL;
    if(first) { for(;first;first=km_option_next(option,first)) print_one(item,option,first,parent,hooks); return; }
    if(array && !km_args_has(args,'F') && km_args_has(args,'v')) return;
    char *value=array?km_strdup(""):km_option_text(option,key,false);
    KmFormat *format=describe(item,option,key,value?value:"",parent,!array);
    if(hooks) {
        km_format_add(format,"hook_fire_count","%u",km_option_fire_count(option));
        if(km_option_fire_time(option)) km_format_add_time(format,"hook_fire_time",km_option_fire_time(option));
    }
    print_with(item,format,show_template); km_free(value);
}
/* show-hooks -B */
static void print_watch(KmItem *item, const KmOption *option) {
    const Watch *watch=km_option_data(option); int64_t time;
    if(!watch) return;
    char *target=watch_target(watch),*value=km_hook_watch_text(option); unsigned count=km_hook_fired(option,&time);
    KmFormat *format=describe(item,option,NULL,value,false,true);
    add_flag(format,"option_is_hook",true);
    km_format_add(format,"hook_monitor_target","%s",target); km_format_add(format,"hook_monitor_format","%s",watch->format);
    km_format_add(format,"hook_fire_count","%u",count);
    if(time) km_format_add_time(format,"hook_fire_time",time);
    print_with(item,format,"#{option_name}:#{hook_monitor_target}:#{hook_monitor_format}");
    km_free(target); km_free(value);
}
typedef struct { KmItem *item; bool hooks,watches; } Show;
static void show_user(void *data, KmOption *option) {
    const Show *show=data; const char *name=km_option_name(option);
    if(show->watches) { print_watch(show->item,option); return; }
    if(km_option_entry(option)) return;
    bool hook=km_event_is_user(name) || km_option_data(option);
    if(show->hooks?hook:!hook || km_args_has(show->item->command->args,'H')) print_one(show->item,option,NULL,false,show->hooks);
}
static void show_all(const Show *show, KmOptions *options, unsigned scope) {
    const KmArgs *args=show->item->command->args;
    km_options_each(options,show_user,(void *)(uintptr_t)show);
    for(size_t i=0;!show->watches && i<km_option_count;++i) {
        const KmOptionEntry *entry=&km_option_table[i]; bool hook=(entry->flags&KM_OPTION_HOOK)!=0;
        if(!(entry->scope&scope) || (show->hooks?!hook:hook && !km_args_has(args,'H'))) continue;
        const KmOption *option=km_options_get_only(options,entry->name); bool parent=!option;
        if(parent && km_args_has(args,'A')) option=km_options_get(options,entry->name);
        if(option && km_option_listed(option)) print_one(show->item,option,NULL,parent,show->hooks);
    }
}
static KmResult show(KmItem *item, bool window, bool hooks) {
    const KmArgs *args=item->command->args; Show how={.item=item,.hooks=hooks,.watches=hooks && km_args_has(args,'B')}; KmOptions *options; char *error=NULL;
    bool quiet=km_args_has(args,'q');
    if(!km_args_count(args)) {
        unsigned scope=scope_from_flags(item,window,&options,&error);
        if(scope) { show_all(&how,options,scope); return KM_DONE; }
        if(!quiet) return failed(item,error);
        km_free(error); return KM_DONE;
    }
    char *argument=km_expand_target(item,km_args_string(args,0)),*key=NULL; bool ambiguous;
    char *name=km_option_match(argument,&key,&ambiguous);
    if(!name) error=km_printf("%s option: %s",ambiguous?"ambiguous":"invalid",argument);
    else if(scope_from_name(item,window,name,&options,&error)) {
        const KmOption *option=km_options_get_only(options,name); bool parent=!option && km_args_has(args,'A');
        if(parent) option=km_options_get(options,name);
        if(!option) { if(*name=='@') error=km_printf("invalid option: %s",argument); }
        else if(how.watches) print_watch(item,option);
        else {
            const KmOptionEntry *entry=km_option_entry(option);
            if(!key && entry && entry->flags&KM_OPTION_ARRAY && !km_option_next(option,NULL)) parent=false;
            print_one(item,option,key,parent,hooks);
        }
    }
    bool failure=error && !quiet;
    if(failure) km_item_error(item,"%s",error);
    km_free(error); km_free(argument); km_free(name); km_free(key);
    return failure?KM_FAILED:KM_DONE;
}
KmResult km_cmd_show_options(KmCommand *command, KmItem *item) { (void)command; return show(item,false,false); }
KmResult km_cmd_show_window_options(KmCommand *command, KmItem *item) { (void)command; return show(item,true,false); }
KmResult km_cmd_show_hooks(KmCommand *command, KmItem *item) { (void)command; return show(item,false,true); }
