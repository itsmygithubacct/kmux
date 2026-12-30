/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "queue.h"
#include "config.h"
#include "control.h"
#include "events.h"
#include "utf8.h"
#include "variables.h"
#include <ctype.h>
#include <pwd.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

struct KmState { unsigned references; KmScope current; KmKey key; KmMouse mouse; bool from_control,no_hooks,repeat; KmFormat *formats; };
struct KmQueue { KmClient *client; KmItem *first,*running; bool active; };
static KmQueue server_queue; static KmList lost; /* clients that have gone while a command of theirs still waits, for a job or a pane */
static unsigned next_group; static uint64_t next_number;

KmQueue *km_queue_new(KmClient *c) { KmQueue *q=km_alloc(sizeof(*q)); q->client=c; return q; }
static KmQueue *queue_of(KmClient *c) { return c?c->queue:&server_queue; }
static KmState *state_new(const KmOrigin *o) {
    KmState *s=km_alloc(sizeof(*s)); s->references=1; s->key=KM_KEY_NONE;
    if(o) {
        s->current=o->scope; s->mouse=o->mouse; s->from_control=o->from_control; s->no_hooks=o->no_hooks; s->repeat=o->repeat;
        if(o->key) s->key=o->key;
        if(o->formats) { s->formats=km_format_new(NULL); km_format_merge(s->formats,o->formats); }
    }
    return s;
}
static void state_unref(KmState *s) { if(s && !--s->references) { km_format_free(s->formats); km_free(s); } }
static void item_free(KmItem *i) {
    if(i->list) km_commands_free(i->list);
    state_unref(i->state);
    KmClient *c=i->client; km_free(i);
    km_client_unref(c);
}
void km_queue_free(KmQueue *q) {
    if(!q) return;
    while(q->first) { KmItem *i=q->first; q->first=i->next; item_free(i); }
    km_free(q);
}
/* One item for each command. Returns the last, or NULL if there were none. */
static KmItem *add(KmQueue *q, KmItem **where, KmItem *made) {
    made->queue=q; made->next=*where; *where=made;
    if(q->client) made->client=km_client_ref(q->client);
    return made;
}
static KmItem **end_of(KmQueue *q) { KmItem **p=&q->first; while(*p) p=&(*p)->next; return p; }
/* Commands of one line share a group, numbered anew each time the list is run. */
static KmItem *add_list(KmQueue *q, KmItem **where, KmCommandList *list, KmState *state) {
    KmItem *last=NULL; unsigned line=0,group=0;
    for(size_t n=0;n<km_commands_count(list);++n) {
        KmCommand *command=km_commands_at(list,n);
        if(!n || command->group!=line) { line=command->group; group=++next_group; }
        KmItem *i=km_alloc(sizeof(*i));
        i->command=command; i->list=km_commands_ref(list); i->group=group; i->name=command->entry->name;
        i->state=state; ++state->references; i->key=state->key; i->mouse=state->mouse; i->from_control=state->from_control;
        last=add(q,where,i); where=&last->next;
    }
    return last;
}
void km_queue_append(KmClient *c, KmCommandList *list, const KmOrigin *origin) {
    KmQueue *q=queue_of(c); KmState *s=state_new(origin); add_list(q,end_of(q),list,s); state_unref(s);
}
static KmItem *callback_item(const char *name, KmResult (*run)(KmItem *, void *), void *data, KmState *s) {
    KmItem *i=km_alloc(sizeof(*i)); i->callback=run; i->data=data; i->name=name; i->state=s; ++s->references;
    i->key=s->key; i->mouse=s->mouse; i->from_control=s->from_control;
    return i;
}
void km_queue_append_callback(KmClient *c, const char *name, KmResult (*run)(KmItem *, void *), void *data) {
    KmQueue *q=queue_of(c); KmState *s=state_new(NULL); add(q,end_of(q),callback_item(name,run,data,s)); state_unref(s);
}
void km_queue_append_key(KmClient *c, KmResult (*run)(KmItem *, void *), bool (*offer)(KmItem *, void *), void *data) {
    KmQueue *q=queue_of(c); KmState *s=state_new(NULL); KmItem *i=callback_item("key",run,data,s);
    i->offer=offer; add(q,end_of(q),i); state_unref(s);
}
KmOrigin km_item_origin(const KmItem *i, const KmScope *current) {
    const KmState *s=i->state; KmOrigin o={.key=s->key,.mouse=s->mouse,.from_control=s->from_control,.no_hooks=s->no_hooks,.repeat=s->repeat};
    o.scope=current?*current:s->current;
    return o;
}
/* Several inserts after the same item must run in the order they were made. */
static KmItem **after(KmItem *item) { KmItem *at=item->inserted?item->inserted:item; return &at->next; }
void km_queue_insert(KmItem *item, KmCommandList *list, const KmOrigin *origin) {
    KmState *s=origin?state_new(origin):item->state;
    if(!origin) ++s->references;
    KmItem *last=add_list(item->queue,after(item),list,s); if(last) item->inserted=last;
    state_unref(s);
}
void km_queue_insert_callback(KmItem *item, const char *name, KmResult (*run)(KmItem *, void *), void *data) {
    item->inserted=add(item->queue,after(item),callback_item(name,run,data,item->state));
}
/* May come before the command has returned KM_WAIT. */
void km_item_continue(KmItem *i) { i->waiting=false; i->continued=true; }
KmItem *km_queue_running(KmClient *c) { return queue_of(c)->running; }

static void guard(KmItem *i, const char *word) {
    KmClient *c=i->client;
    if(c && c->flags&KM_CLIENT_CONTROL) km_control_guard(c,word,i->time,i->number,i->from_control);
}
static void remember(KmItem *i) {
    char *text=km_command_print(i->command); KmClient *c=i->client;
    if(!c) { km_server_add_message("command: %s",text); km_free(text); return; }
    char *user=NULL;
    if(c->user!=(uid_t)-1 && c->user!=getuid()) { struct passwd *pw=getpwuid(c->user); user=km_printf("[%s]",pw?pw->pw_name:"unknown"); }
    if(c->session && i->key!=KM_KEY_NONE) km_server_add_message("%s%s key %s: %s",c->name,user?user:"",km_key_name(i->key,false),text);
    else km_server_add_message("%s%s command: %s",c->name,user?user:"",text);
    km_free(user); km_free(text);
}
/* The target for hooks of this command. */
static bool hook_scope(KmItem *i, KmScope *out) {
    if(km_target_valid(&i->target)) { *out=i->target; return true; }
    if(km_target_valid(&i->state->current)) { *out=i->state->current; return true; }
    return km_target_best(i->client,KM_FIND_QUIET,out);
}
void km_item_hook(KmItem *i, const char *name, const KmScope *scope) {
    if(i->state->no_hooks) return;
    KmFormat *f=km_format_new(scope); const KmArgs *args=i->command->args; char key[32];
    char *text=km_args_print(args); km_format_add(f,"hook_arguments","%s",text); km_free(text);
    for(unsigned n=0;n<km_args_count(args);++n) {
        snprintf(key,sizeof(key),"hook_argument_%u",n); km_format_add(f,key,"%s",km_args_string(args,n));
    }
    for(int flag=1;flag<128;++flag) if(km_args_has(args,(char)flag)) {
        const char *value=km_args_get(args,(char)flag);
        snprintf(key,sizeof(key),"hook_flag_%c",flag); km_format_add(f,key,"%s",value?value:"1");
        for(unsigned n=0;n<km_args_values(args,(char)flag);++n) {
            snprintf(key,sizeof(key),"hook_flag_%c_%u",flag,n); km_format_add(f,key,"%s",km_args_value(args,(char)flag,n));
        }
    }
    km_hook_run(i,name,scope,f); km_format_free(f);
}
static bool find_scope(KmItem *i, const KmTargetSpec *spec, KmScope *out) {
    if(!spec->flag) { km_target_best(i->target_client,KM_FIND_QUIET,out); return true; }
    return km_target_find(i,km_args_get(i->command->args,spec->flag),spec->type,spec->flags,out);
}
static KmResult run_command(KmItem *i) {
    const KmCommandEntry *entry=i->command->entry; KmClient *asked=i->client;
    if(asked && asked->flags&KM_CLIENT_DEAD) return KM_FAILED;
    if(km_server.config_done) remember(i);
    guard(i,"begin");
    if(!i->client) i->client=km_target_client(i,NULL,true);
    bool quiet=(entry->flags&KM_CMD_CLIENT_CANFAIL)!=0; KmResult result=KM_FAILED; const char *name=NULL; bool strict=false;
    if(entry->flags&(KM_CMD_CLIENT_CFLAG|KM_CMD_CLIENT_TFLAG)) {
        name=km_args_get(i->command->args,entry->flags&KM_CMD_CLIENT_CFLAG?'c':'t'); strict=true;
    }
    i->target_client=km_target_client(i,name,!strict || quiet);
    if((i->target_client || !strict || quiet) && find_scope(i,&entry->source,&i->source) && find_scope(i,&entry->target,&i->target))
        result=entry->run(i->command,i);
    KmScope scope;
    if(result!=KM_FAILED && entry->flags&KM_CMD_AFTER_HOOK && hook_scope(i,&scope)) {
        char *hook=km_printf("after-%s",entry->name); km_item_hook(i,hook,&scope); km_free(hook);
    }
    i->client=asked;
    if(result==KM_FAILED) km_item_hook(i,"command-error",hook_scope(i,&scope)?&scope:&(KmScope){0});
    guard(i,result==KM_FAILED?"error":"end");
    return result;
}
static void remove_item(KmQueue *q, KmItem *i) {
    KmItem **p=&q->first; while(*p && *p!=i) p=&(*p)->next;
    if(*p) *p=i->next;
    item_free(i);
}
/* Gives the next key to the prompt that this item waits for. False if there is none. */
static bool offer_key(KmQueue *q, KmItem *waiting) {
    if(!waiting->takes_keys) return false;
    for(KmItem *i=waiting->next;i && !i->waiting;i=i->next) {
        bool (*offer)(KmItem *, void *)=i->offer; if(!offer) continue;
        i->offer=NULL; if(offer(i,i->data)) remove_item(q,i);
        return true;
    }
    return false;
}
static unsigned run_queue(KmQueue *q) {
    unsigned done=0; KmItem *i;
    if(q->active) return 0; /* called from inside a command */
    q->active=true;
    while((i=q->first)) {
        q->running=i;
        if(!i->fired) {
            i->fired=true; i->time=km_time(); i->number=++next_number;
            KmResult result=i->command?run_command(i):i->callback(i,i->data);
            /* After a mistake the rest of the line is left out. */
            if(result==KM_FAILED && i->command) for(KmItem **p=&i->next;*p;) {
                KmItem *other=*p;
                if(other->group==i->group) { *p=other->next; item_free(other); } else p=&other->next;
            }
            if(result==KM_WAIT) i->waiting=!i->continued;
            ++done;
        }
        if(i->waiting) { if(offer_key(q,i)) { ++done; continue; } break; }
        remove_item(q,i);
    }
    q->running=NULL; q->active=false;
    return done;
}
void km_queues_run(void) {
    unsigned done;
    do {
        done=run_queue(&server_queue);
        KmList clients={0};
        for(size_t n=0;n<km_server.clients.count;++n) km_list_add(&clients,km_client_ref(km_server.clients.items[n]));
        for(size_t n=0;n<clients.count;++n) { KmClient *c=clients.items[n]; done+=run_queue(c->queue); km_client_unref(c); }
        km_list_free(&clients);
        for(size_t n=0;n<lost.count;) {
            KmClient *c=lost.items[n]; done+=run_queue(c->queue);
            if(c->queue->first) ++n; else { km_list_remove(&lost,c); km_client_unref(c); }
        }
    } while(done);
}
void km_queue_client_lost(KmClient *c) {
    run_queue(c->queue);
    if(c->queue->first) km_list_add(&lost,km_client_ref(c));
}

void km_item_print(KmItem *i, const char *format, ...) {
    va_list ap; va_start(ap,format); char *text=km_vprintf(format,ap); va_end(ap);
    KmClient *c=i->client;
    if(!c) { km_log("no client for: %s",text); km_free(text); return; }
    if(c->session && !(c->flags&KM_CLIENT_CONTROL)) { km_client_view(c,text); km_free(text); return; }
    if(!(c->flags&KM_CLIENT_UTF8)) { char *plain=km_utf8_underscores(text); km_free(text); text=plain; }
    if(c->flags&KM_CLIENT_CONTROL) km_control_line(c,"%s",text);
    else { km_client_output(c,1,text,strlen(text)); km_client_output(c,1,"\n",1); }
    km_free(text);
}
void km_item_error(KmItem *i, const char *format, ...) {
    va_list ap; va_start(ap,format); char *text=km_vprintf(format,ap); va_end(ap);
    KmClient *c=i->client; const char *file=i->command?i->command->file:NULL;
    if(!c) {
        char *where=file?km_printf("%s:%u: ",file,i->command->line):km_strdup("");
        if(!km_server.config_done) km_config_add_error("%s%s",where,text);
        else km_server_add_message("message: %s%s",where,text);
        km_free(where);
    } else if(!c->session || c->flags&KM_CLIENT_CONTROL) {
        km_server_add_message("%s message: %s",c->name,text);
        if(!(c->flags&KM_CLIENT_UTF8)) { char *plain=km_utf8_underscores(text); km_free(text); text=plain; }
        if(c->flags&KM_CLIENT_CONTROL) km_control_line(c,"%s",text);
        else { km_client_output(c,2,text,strlen(text)); km_client_output(c,2,"\n",1); }
        c->exit_status=1;
    } else { *text=(char)toupper((unsigned char)*text); km_client_message(c,-1,text); }
    km_free(text);
}
KmFormat *km_item_format(KmItem *i, const KmScope *scope) {
    KmScope full=*scope; full.asker=i->client; KmFormat *f=km_format_new(&full);
    if(i->client) km_format_set_client(f,i->client);
    if(i->state->formats) km_format_merge(f,i->state->formats);
    if(i->mouse.valid) { /* merged, so that loops have them too */
        KmFormat *mouse=km_format_new(NULL); km_variables_add_mouse(mouse,&i->mouse,i->client);
        km_format_merge(f,mouse); km_format_free(mouse);
    }
    if(i->command) km_format_add(f,"command","%s",i->command->entry->name);
    return f;
}
KmScope km_item_current(KmItem *i) { return i->state->current; }
void km_item_set_current(KmItem *i, const KmScope *s) { i->state->current=*s; }
bool km_item_repeat(const KmItem *i) { return i->state->repeat; }
bool km_item_is_hook(const KmItem *i) { return i->state->no_hooks; }

/* Hooks. */
static KmOption *hook_option(const char *name, const KmScope *s) {
    KmOption *o=km_options_get(s->session?s->session->options:km_server.session_options,name);
    if(!o && s->pane) o=km_options_get(s->pane->options,name);
    if(!o && s->winlink) o=km_options_get(s->winlink->window->options,name);
    return o;
}
void km_hook_text(KmItem *after_item, const char *name, const char *text, const KmOrigin *origin) {
    KmConfigLoad how={0}; KmParseInput input=km_config_parse_input(&how,NULL); char *error=NULL; input.flags|=KM_PARSE_ONE_GROUP;
    KmCommandList *list=km_parse_text(text,strlen(text),&input,&error);
    if(!list) { km_log("can't parse hook %s: %s",name,error); km_free(error); return; }
    if(after_item) km_queue_insert(after_item,list,origin); else km_queue_append(NULL,list,origin);
    km_commands_free(list);
}
void km_hook_run(KmItem *after_item, const char *name, const KmScope *where, KmFormat *formats) {
    KmScope scope={0};
    if(km_target_valid(where)) scope=*where; else km_target_best(NULL,KM_FIND_QUIET,&scope);
    KmOption *o=hook_option(name,&scope); if(!o) return;
    km_option_fired(o);
    km_format_add(formats,"hook","%s",name);
    KmOrigin origin={.scope=scope,.no_hooks=true,.formats=formats};
    if(after_item) { origin.key=after_item->key; origin.mouse=after_item->mouse; }
    if(*name=='@') { /* a user's own: one text */
        char *text=km_option_text(o,NULL,false); km_hook_text(after_item,name,text,&origin); km_free(text); return;
    }
    for(const char *n=km_option_next(o,NULL);n;n=km_option_next(o,n)) {
        KmCommandList *list=km_option_item_command(o,n); if(!list) continue;
        if(after_item) km_queue_insert(after_item,list,&origin); else km_queue_append(NULL,list,&origin);
    }
}
void km_notify(const char *event, KmSession *s, KmWindow *w, KmPane *p, KmClient *c) { km_notify_with(event,s,w,p,c,NULL); }
void km_notify_with(const char *event, KmSession *s, KmWindow *w, KmPane *p, KmClient *c, KmFormat *details) {
    km_control_event(event,s,w,p,c);
    KmWinlink *l=s && w?km_window_place_in(w,s):s?s->current:w && w->places.count?w->places.items[0]:NULL;
    KmScope scope={0};
    if(p && !s) { if(!km_target_from_pane(p,&scope)) scope=(KmScope){0}; }
    else if(w && !s) { if(!km_target_from_window(w,&scope)) scope=(KmScope){0}; }
    else if(s) scope=(KmScope){.session=s,.winlink=l,.pane=p?p:l?l->window->active:NULL};
    else if(c && c->session) scope=(KmScope){.session=c->session,.winlink=c->session->current,.pane=c->session->current?c->session->current->window->active:NULL};
    scope.client=c;
    KmFormat *f=km_format_new(&scope);
    /* An event of a client is about everything it shows. */
    if(c && scope.session) { s=scope.session; l=scope.winlink; w=l?l->window:NULL; p=scope.pane; }
    km_event_describe(f,s,w,s && w && l?l->index:-1,p,c);
    if(details) { km_format_merge(f,details); km_format_free(details); }
    km_event_fire(event,&scope,f); km_format_free(f);
}
