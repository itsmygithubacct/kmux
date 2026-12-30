/* SPDX-License-Identifier: MIT */
#ifndef KMUX_TEST_FORMATS_H
#define KMUX_TEST_FORMATS_H
/* A small world for formats: what tests/data/format.setup makes in a real tmux. Session main has the windows
 * win (panes %0 and %3), two and "three 3"; session other has o. */
#include "commands.h"
#include "environ.h"
#include "format.h"
#include "model.h"
#include "options.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    KmOptions *server,*session_all,*window_all; KmEnviron *environ_all;
    struct { KmSession object; const char *name; KmOptions *options; KmEnviron *environ_; } sessions[2];
    struct { KmWinlink object; const char *name; unsigned index,session; KmOptions *options; } windows[4];
    struct { KmPane object; unsigned window,index; bool active; KmOptions *options; } panes[5];
    unsigned jobs; char job_log[4096]; const char *job_output;
} world;
static KmClient *const world_client=(KmClient *)&world; /* only to be not NULL */

static int world_session(const KmScope *s) {
    for(int i=0;i<2;++i) if(s->session==&world.sessions[i].object) return i;
    return -1;
}
static int world_window(const KmScope *s) {
    for(int i=0;i<4;++i) if(s->winlink==&world.windows[i].object) return i;
    return -1;
}
static int world_pane(const KmScope *s) {
    for(int i=0;i<5;++i) if(s->pane==&world.panes[i].object) return i;
    return -1;
}
static KmScope world_scope(int session, int window, int pane) {
    return (KmScope){.session=session<0?NULL:&world.sessions[session].object,
        .winlink=window<0?NULL:&world.windows[window].object,.pane=pane<0?NULL:&world.panes[pane].object};
}
static unsigned world_count(int window) { unsigned n=0; for(int i=0;i<5;++i) n+=(int)world.panes[i].window==window; return n; }
static char *world_variable(const KmScope *scope, const char *name, bool *is_time) {
    int s=world_session(scope),w=world_window(scope),p=world_pane(scope); bool active=w==0 || w==3;
    *is_time=false;
    if(!strcmp(name,"host") || !strcmp(name,"host_short") || !strcmp(name,"pane_title")) return km_strdup("(none)");
    if(!strcmp(name,"session_created")) { *is_time=true; return km_strdup("1000000000"); }
    if(!strcmp(name,"pane_in_mode")) return km_strdup("0");
    if(s>=0) {
        if(!strcmp(name,"session_id")) return km_printf("$%d",s);
        if(!strcmp(name,"session_name")) return km_strdup(world.sessions[s].name);
        if(!strcmp(name,"session_windows")) return km_strdup(s?"1":"3");
    }
    if(w>=0) {
        if(!strcmp(name,"window_id")) return km_printf("@%d",w);
        if(!strcmp(name,"window_name")) return km_strdup(world.windows[w].name);
        if(!strcmp(name,"window_index")) return km_printf("%u",world.windows[w].index);
        if(!strcmp(name,"window_flags")) return km_strdup(active?"*":"");
        if(!strcmp(name,"window_active")) return km_strdup(active?"1":"0");
        if(!strcmp(name,"window_panes")) return km_printf("%u",world_count(w));
    }
    if(p>=0) {
        if(!strcmp(name,"pane_id")) return km_printf("%%%d",p);
        if(!strcmp(name,"pane_index")) return km_printf("%u",world.panes[p].index);
        if(!strcmp(name,"pane_active")) return km_strdup(world.panes[p].active?"1":"0");
    }
    return NULL;
}
static bool world_known(const char *name) {
    static const char *const names[]={"client_name","session_name","window_name","window_index","pane_id","pane_index"};
    for(size_t i=0;i<KM_COUNT(names);++i) if(!strcmp(name,names[i])) return true;
    return false;
}
static KmOptions *world_options(const KmScope *scope, char kind) {
    int s=world_session(scope),w=world_window(scope),p=world_pane(scope);
    switch(kind) {
        case 'v': return world.server; case 'S': return world.session_all; case 'W': return world.window_all;
        case 's': return s<0?NULL:world.sessions[s].options;
        case 'w': return w<0?NULL:world.windows[w].options;
        case 'p': return p<0?NULL:world.panes[p].options;
    }
    return NULL;
}
static KmEnviron *world_environment(const KmScope *scope, char kind) {
    int s=world_session(scope);
    return kind=='g'?world.environ_all:kind=='s' && s>=0?world.sessions[s].environ_:NULL;
}
static void world_loop(const KmScope *scope, char kind, const char *flags,
                       void (*each)(void *, const KmScope *, bool), void *data) {
    int s=world_session(scope),w=world_window(scope);
    (void)flags;
    if(kind=='S') for(int i=0;i<2;++i) { KmScope one=world_scope(i,i?3:0,i?4:0); each(data,&one,false); }
    if(kind=='W') for(int i=0;i<4;++i) if((int)world.windows[i].session==s) {
        KmScope one=world_scope(s,i,i==3?4:i); each(data,&one,i==0 || i==3);
    }
    if(kind=='P') for(int i=0;i<5;++i) if((int)world.panes[i].window==w) {
        KmScope one=world_scope(s,w,i); each(data,&one,world.panes[i].active);
    }
}
static char *world_job(const KmScope *scope, const KmFormatJob *job) {
    size_t n=strlen(world.job_log);
    (void)scope; ++world.jobs;
    snprintf(world.job_log+n,sizeof world.job_log-n,"%s|%s|%c|%d%d%d;",job->command,job->expanded,job->kind?job->kind:'-',
             job->client!=NULL,job->now,job->status);
    return world.job_output?km_strdup(world.job_output):NULL;
}
static bool world_name_exists(const KmScope *scope, char kind, const char *name) {
    int s=world_session(scope);
    if(kind=='s') return !strcmp(name,"main") || !strcmp(name,"other");
    for(int i=0;i<4;++i) if((int)world.windows[i].session==s && !strcmp(world.windows[i].name,name)) return true;
    return false;
}
static const KmFormatHost world_host={.variable=world_variable,.known=world_known,.options=world_options,
    .environment=world_environment,.loop=world_loop,.job=world_job,.name_exists=world_name_exists};

/* The commands of the .setup file that these tests need. */
static void world_command(const KmCommand *c) {
    const KmArgs *args=c->args; const char *name=c->entry->name,*target=km_args_get(args,'t'),*first=km_args_string(args,0);
    if(!strcmp(name,"set-environment")) {
        KmEnviron *e=target?world.sessions[0].environ_:world.environ_all;
        if(km_args_has(args,'r')) km_environ_clear(e,first);
        else km_environ_set(e,first,km_args_string(args,1),km_args_has(args,'h'));
        return;
    }
    if(strcmp(name,"set-option")) return;
    KmOptions *o; bool all=km_args_has(args,'g'); char *key,*why=NULL,*match; bool ambiguous;
    if(km_args_has(args,'s')) o=world.server;
    else if(km_args_has(args,'p')) o=world.panes[0].options;
    else if(km_args_has(args,'w')) o=all?world.window_all:world.windows[strchr(target,':')[1]-'0'].options;
    else o=all?world.session_all:world.sessions[0].options;
    match=km_option_match(first,&key,&ambiguous); CHECK(match!=NULL);
    if(match) CHECK(km_options_set(o,first,km_args_string(args,1),false,&why));
    km_free(match); km_free(key); km_free(why);
}
static void world_make(const char *setup) {
    static const char *const names[]={"win","two","three 3","o"}; static const unsigned windows[]={0,1,2,0,3};
    setenv("TZ","UTC",1);
    world.server=km_options_new(NULL); world.session_all=km_options_new(NULL); world.window_all=km_options_new(NULL);
    km_options_defaults(world.server,KM_SCOPE_SERVER); km_options_defaults(world.session_all,KM_SCOPE_SESSION);
    km_options_defaults(world.window_all,KM_SCOPE_WINDOW);
    world.environ_all=km_environ_new();
    km_environ_set(world.environ_all,"FOO","bar",false); km_environ_set(world.environ_all,"EMPTY","",false);
    for(unsigned i=0;i<2;++i) {
        world.sessions[i].name=i?"other":"main"; world.sessions[i].environ_=km_environ_new();
        world.sessions[i].options=km_options_new(world.session_all);
    }
    for(unsigned i=0;i<4;++i) {
        world.windows[i].name=names[i]; world.windows[i].index=i==3?0:i; world.windows[i].session=i==3;
        world.windows[i].options=km_options_new(world.window_all);
        km_options_set_number(world.windows[i].options,"automatic-rename",0); /* they were given names */
    }
    for(unsigned i=0;i<5;++i) {
        world.panes[i].window=windows[i]; world.panes[i].index=i==3; world.panes[i].active=i!=3;
        world.panes[i].options=km_options_new(world.windows[windows[i]].options);
    }
    FILE *file=fopen(setup,"r"); KmBuf text={0}; char part[4096]; size_t n;
    CHECK(file!=NULL);
    if(!file) return;
    while((n=fread(part,1,sizeof part,file))) km_buf_add(&text,part,n);
    fclose(file);
    char *error=NULL; KmCommand *command;
    KmCommandList *list=km_parse_text(km_buf_string(&text),km_buf_length(&text),&(KmParseInput){.line=1},&error);
    CHECK(list!=NULL);
    if(!list) { fprintf(stderr,"%s\n",error); km_free(error); }
    for(size_t i=0;list && (command=km_commands_at(list,i));++i) world_command(command);
    km_commands_free(list); km_buf_free(&text); km_format_host(&world_host);
}
static void world_free(void) {
    for(unsigned i=0;i<5;++i) km_options_free(world.panes[i].options);
    for(unsigned i=0;i<4;++i) km_options_free(world.windows[i].options);
    for(unsigned i=0;i<2;++i) { km_options_free(world.sessions[i].options); km_environ_free(world.sessions[i].environ_); }
    km_options_free(world.window_all); km_options_free(world.session_all); km_options_free(world.server);
    km_environ_free(world.environ_all); km_format_host(NULL);
}
#endif
