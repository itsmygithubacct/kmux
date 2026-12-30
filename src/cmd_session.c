/* SPDX-License-Identifier: MIT */
#include "cmd.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

/* Commands that make, show and end sessions. */

static const char list_template[]="#{session_name}: #{session_windows} windows (created #{t:session_created})"
    "#{?session_grouped, (group ,}#{session_group}#{?session_grouped,),}#{?session_attached, (attached),}";

/* A client that runs in one of our own panes would show itself. */
static bool nested(KmItem *item, const KmClient *client) {
    const char *inside=km_environ_get(client->environ,"TMUX");
    if(!inside || !*inside || !client->ttyname) return false;
    for(size_t i=0;i<km_server.windows.count;++i) {
        const KmWindow *window=km_server.windows.items[i];
        for(size_t n=0;n<window->panes.count;++n) if(!strcmp(((KmPane *)window->panes.items[n])->tty,client->ttyname)) {
            km_item_error(item,"sessions should be nested with care, unset $TMUX to force"); return true;
        }
    }
    return false;
}
static void update_environ(const KmOptions *options, const KmClient *client, KmEnviron *to) {
    const KmOption *names=km_options_get(options,"update-environment"); KmStrings patterns={0};
    for(const char *key=names?km_option_next(names,NULL):NULL;key;key=km_option_next(names,key)) km_strings_add(&patterns,km_option_item(names,key));
    km_environ_update((const char *const *)patterns.items,patterns.count,client->environ,to);
    km_strings_free(&patterns);
}
static bool open_terminal(KmItem *item, KmClient *client) {
    char *error=NULL;
    if(km_client_open(client,&error)) return true;
    km_item_error(item,"open terminal failed: %s",error); km_free(error);
    return false;
}
/* Shows a session to a client, which may have one already. */
static bool show(KmItem *item, KmClient *client, KmSession *session) {
    char *error=NULL;
    if(client->session) {
        km_client_set_session(client,session);
        if(!km_item_repeat(item)) km_client_set_table(client,NULL);
        return true;
    }
    if(!km_client_attach(client,session,&error)) { km_item_error(item,"open terminal failed: %s",error); km_free(error); return false; }
    km_client_set_table(client,NULL);
    return true;
}

typedef struct { const char *target,*folder,*flags; bool detach,hangup,read_only,keep_environ; } Attach;
static KmResult attach(KmItem *item, const Attach *how) {
    KmClient *client=item->client; KmScope target;
    if(!km_server.sessions.count) { km_item_error(item,"no sessions"); return KM_FAILED; }
    if(!client) return KM_DONE;
    if(nested(item,client)) return KM_FAILED;
    bool pane=how->target && how->target[strcspn(how->target,":.")];
    if(!km_target_find(item,how->target,pane?KM_TARGET_PANE:KM_TARGET_SESSION,pane?0:KM_FIND_PREFER_UNATTACHED,&target)) return KM_FAILED;
    KmSession *session=target.session;
    if(target.winlink) {
        if(target.pane) km_window_select_pane(target.pane->window,target.pane);
        km_session_select(session,target.winlink);
        if(!target.pane) target.pane=target.winlink->window->active;
        km_item_set_current(item,&target);
    }
    if(how->folder) {
        KmScope scope=target; scope.client=client;
        char *folder=km_expand(item,how->folder,&scope); km_free(session->cwd); session->cwd=folder;
    }
    if(how->flags) km_client_set_flags(client,how->flags);
    if(how->read_only) {
        if(client->flags&KM_CLIENT_READONLY && client->user!=getuid()) { km_item_error(item,"client is read-only"); return KM_FAILED; }
        client->flags|=KM_CLIENT_READONLY|KM_CLIENT_IGNORE_SIZE;
    }
    if(!open_terminal(item,client)) return KM_FAILED;
    for(size_t i=0;(how->detach || how->hangup) && i<km_server.clients.count;++i) {
        KmClient *other=km_server.clients.items[i];
        if(other->session==session && other!=client) km_client_detach(other,how->hangup,NULL);
    }
    if(!how->keep_environ) update_environ(session->options,client,session->environ);
    client->last_session=client->session;
    if(!show(item,client,session)) return KM_FAILED;
    km_config_show_errors(session);
    return KM_DONE;
}
KmResult km_cmd_attach_session(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args;
    return attach(item,&(Attach){.target=km_args_get(args,'t'),.folder=km_args_get(args,'c'),.flags=km_args_get(args,'f'),
        .detach=km_args_has(args,'d'),.hangup=km_args_has(args,'x'),.read_only=km_args_has(args,'r'),.keep_environ=km_args_has(args,'E')});
}
/* Looking for the target was all. */
KmResult km_cmd_has_session(KmCommand *command, KmItem *item) { (void)command; (void)item; return KM_DONE; }

/* -x and -y. "-" is the size of the client. */
static bool size_argument(KmItem *item, char flag, const char *name, unsigned client, unsigned missing, unsigned *out) {
    const char *text=km_args_get(item->command->args,flag); int64_t number=missing;
    if(text && !strcmp(text,"-")) number=item->client?client:missing;
    else if(text && !km_flag_number(item,item->command->args,flag,name,1,USHRT_MAX,&number)) return false;
    *out=(unsigned)number;
    return true;
}
/* The size option of the new session, if -x or -y asks for one. False after an error. */
static bool default_size(KmItem *item, bool shown, char **out) {
    const KmArgs *args=item->command->args; const KmClient *client=item->client; unsigned cols,rows,all_cols,all_rows;
    if(!size_argument(item,'x',"width",client?client->cols:0,80,&cols) || !size_argument(item,'y',"height",client?client->rows:0,24,&rows)) return false;
    *out=NULL;
    if(!km_args_has(args,'x') && !km_args_has(args,'y')) return true;
    if(shown) {
        all_cols=client->cols; all_rows=client->rows;
        if(all_rows && km_options_number(km_server.session_options,"status")) --all_rows;
    } else if(sscanf(km_options_string(km_server.session_options,"default-size"),"%ux%u",&all_cols,&all_rows)!=2) { all_cols=cols; all_rows=rows; }
    if(!km_args_has(args,'x')) cols=all_cols?all_cols:1;
    if(!km_args_has(args,'y')) rows=all_rows?all_rows:1;
    *out=km_printf("%ux%u",cols,rows);
    return true;
}
typedef struct {
    char *name,*window,*group_name,*folder,*size; /* freed at the end */
    KmGroup *group; KmSession *with; bool detached,was_attached;
} New;
/* What session group -t means: the group of a session, a session without one, or a new name. */
static bool find_group(KmItem *item, New *new) {
    const char *text=km_args_get(item->command->args,'t');
    if(!text) return true;
    new->with=item->target.session;
    new->group=new->with?new->with->group:km_group_find(text);
    if(new->group || new->with) new->group_name=km_strdup(new->group?new->group->name:new->with->name);
    else if(!(new->group_name=km_clean_name(text,false))) { km_item_error(item,"invalid session group name: %s",text); return false; }
    return true;
}
static KmSession *create(KmItem *item, const New *new) {
    const KmArgs *args=item->command->args; KmClient *client=item->client; char *error=NULL;
    KmEnviron *environ=km_environ_new();
    if(client && !km_args_has(args,'E')) update_environ(km_server.session_options,client,environ);
    KmEnviron *extra=km_environ_argument(args); km_environ_copy(extra,environ); km_environ_free(extra);

    KmGroup *group=new->group;
    if(new->group_name && !group) { group=km_group_new(new->group_name); if(new->with) km_group_add(group,new->with); }
    KmSession *session=km_session_new(new->name,new->folder,environ,group);
    if(new->size) km_options_set_string(session->options,"default-size",new->size);
    if(!new->detached && !new->was_attached && client->termios) {
        session->termios=km_alloc(sizeof(*session->termios)); *session->termios=*client->termios;
    }
    /* It has a window of its own first, as in tmux, so that numbers of windows and panes agree. The group
     * must not get that window. */
    if(group) { km_list_remove(&group->sessions,session); session->group=NULL; }
    unsigned count=km_args_count(args); const char **words=km_alloc((count+1)*sizeof(*words)); char *folder=km_folder_argument(item);
    for(unsigned i=0;i<count;++i) words[i]=km_args_string(args,i);
    KmSpawn spawn={.session=session,.command=words,.command_count=count,.name=new->window,.cwd=folder,.index=-1,
                   .client=new->detached?NULL:client,.asked=client};
    bool good=km_spawn_window(&spawn,&error)!=NULL;
    km_free(words); km_free(folder);
    if(group) km_group_add(group,session);
    if(!good) {
        km_session_destroy(session,false);
        km_item_error(item,"create window failed: %s",error); km_free(error);
        return NULL;
    }
    if(group) { km_group_follow(session); km_session_select(session,session->places.items[0]); }
    km_notify("session-created",session,NULL,NULL,NULL);
    return session;
}
static KmResult new_session(KmItem *item, New *new) {
    const KmArgs *args=item->command->args; KmClient *client=item->client; KmScope asked={.client=client}; const char *text;
    if(km_args_has(args,'t') && (km_args_count(args) || km_args_has(args,'n'))) {
        km_item_error(item,"command or window name given with target"); return KM_FAILED;
    }
    if((text=km_args_get(args,'n')) && !(new->window=km_name_argument(item,text,&asked,"window"))) return KM_FAILED;
    if((text=km_args_get(args,'s')) && !(new->name=km_name_argument(item,text,&asked,"session"))) return KM_FAILED;
    if(km_args_has(args,'A')) {
        const KmSession *old=new->name?km_session_find(new->name):item->target.session;
        if(old) return attach(item,&(Attach){.target=old->name,.folder=km_args_get(args,'c'),.flags=km_args_get(args,'f'),
                                             .detach=km_args_has(args,'D'),.hangup=km_args_has(args,'X'),.keep_environ=km_args_has(args,'E')});
    }
    if(new->name && km_session_find(new->name)) { km_item_error(item,"duplicate session: %s",new->name); return KM_FAILED; }
    if(!find_group(item,new)) return KM_FAILED;
    new->detached=!client || km_args_has(args,'d'); new->was_attached=client && client->session;
    new->folder=(text=km_args_get(args,'c'))?km_expand(item,text,&asked):km_strdup(km_client_folder(client,NULL));
    if(!new->detached && !new->was_attached) {
        if(!(client->flags&KM_CLIENT_CONTROL) && nested(item,client)) return KM_FAILED;
        if(!open_terminal(item,client)) return KM_FAILED;
    }
    if(!default_size(item,!new->detached && !(client->flags&KM_CLIENT_CONTROL),&new->size)) return KM_FAILED;
    KmSession *session=create(item,new);
    if(!session) return KM_FAILED;
    if(!new->detached) {
        if((text=km_args_get(args,'f'))) km_client_set_flags(client,text);
        if(!show(item,client,session)) return KM_FAILED;
    }
    KmScope scope={.client=client,.session=session,.winlink=session->current,.pane=session->current->window->active};
    if(km_args_has(args,'P')) {
        text=km_args_get(args,'F'); char *line=km_expand(item,text?text:"#{session_name}:",&scope);
        km_item_print(item,"%s",line); km_free(line);
    }
    if(!km_args_has(args,'d')) km_item_set_current(item,&scope);
    km_item_hook(item,"after-new-session",&scope);
    km_config_show_errors(session);
    return KM_DONE;
}
KmResult km_cmd_new_session(KmCommand *command, KmItem *item) {
    New new={0}; KmResult result=new_session(item,&new); (void)command;
    km_free(new.name); km_free(new.window); km_free(new.group_name); km_free(new.folder); km_free(new.size);
    return result;
}

KmResult km_cmd_list_sessions(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmSort sort;
    if(!km_sort_args(item,args,&sort)) return KM_FAILED;
    KmListing listing={.item=item,.text=km_args_get(args,'F'),.filter=km_args_get(args,'f')};
    if(!listing.text) listing.text=list_template;
    KmList sessions=km_sorted_sessions(&sort);
    for(size_t i=0;i<sessions.count;++i) {
        KmScope scope={.client=item->client,.session=sessions.items[i]};
        km_listing_print(&listing,km_listing_format(&listing,&scope));
    }
    km_list_free(&sessions);
    return KM_DONE;
}

static void clear_alerts(KmSession *session) {
    for(size_t i=0;i<session->places.count;++i) {
        KmWinlink *place=session->places.items[i];
        place->window->alerting=0; place->alerts=0;
    }
    km_session_redraw(session);
}
KmResult km_cmd_kill_session(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; const char *filter=km_args_get(args,'f'); KmSession *session=item->target.session; KmList end={0};
    if(filter && (!km_args_has(args,'a') || km_args_has(args,'C'))) { km_item_error(item,"-f only valid with -a"); return KM_FAILED; }
    if(km_args_has(args,'C')) { clear_alerts(session); return KM_DONE; }
    if(km_args_has(args,'a')) for(size_t i=0;i<km_server.sessions.count;++i) {
        KmSession *other=km_server.sessions.items[i]; KmScope scope={.session=other};
        if(other==session) continue;
        KmFormat *format=km_item_format(item,&scope);
        if(km_filter(format,filter)) km_list_add(&end,km_session_ref(other));
        km_format_free(format);
    } else if(km_args_has(args,'g') && session->group) {
        for(size_t i=0;i<session->group->sessions.count;++i) km_list_add(&end,km_session_ref(session->group->sessions.items[i]));
    } else km_list_add(&end,km_session_ref(session));
    for(size_t i=0;i<end.count;++i) { km_session_end(end.items[i]); km_session_unref(end.items[i]); }
    km_list_free(&end);
    return KM_DONE;
}
KmResult km_cmd_rename_session(KmCommand *command, KmItem *item) {
    KmScope scope=km_target_scope(item); KmSession *session=scope.session; KmResult result=KM_DONE;
    char *name=km_name_argument(item,km_args_string(command->args,0),&scope,"session");
    if(!name) return KM_FAILED;
    if(strcmp(name,session->name)) {
        if(km_session_find(name)) { km_item_error(item,"duplicate session: %s",name); result=KM_FAILED; }
        else km_session_rename(session,name);
    }
    km_free(name);
    return result;
}

/* The target of switch-client is a pane if the text can name one. */
KmResult km_cmd_switch_client(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; const char *text=km_args_get(args,'t'); KmClient *client=item->target_client; KmScope target; KmSort sort;
    bool pane=text && (text[strcspn(text,":.%")] || !strcmp(text,"="));
    if(!km_target_find(item,text,pane?KM_TARGET_PANE:KM_TARGET_SESSION,pane?0:KM_FIND_PREFER_UNATTACHED,&target)) return KM_FAILED;
    KmSession *session=target.session;
    if(km_args_has(args,'r')) {
        if(client->flags&KM_CLIENT_READONLY && item->client && item->client->user!=getuid()) { km_item_error(item,"client is read-only"); return KM_FAILED; }
        if(client->flags&KM_CLIENT_READONLY) client->flags&=~(unsigned)(KM_CLIENT_READONLY|KM_CLIENT_IGNORE_SIZE);
        else client->flags|=KM_CLIENT_READONLY|KM_CLIENT_IGNORE_SIZE;
    }
    if((text=km_args_get(args,'T'))) {
        if(!km_bindings_table(text)) { km_item_error(item,"table %s doesn't exist",text); return KM_FAILED; }
        km_client_set_table(client,text); return KM_DONE;
    }
    if(!km_sort_args(item,args,&sort)) return KM_FAILED;
    if(km_args_has(args,'n') || km_args_has(args,'p')) {
        bool next=km_args_has(args,'n'); KmList all=km_sorted_sessions(&sort); size_t at=km_list_index(&all,client->session);
        session=at<all.count?all.items[(at+(next?1:all.count-1))%all.count]:NULL;
        km_list_free(&all);
        if(!session) { km_item_error(item,"can't find %s session",next?"next":"previous"); return KM_FAILED; }
    } else if(km_args_has(args,'l')) {
        session=km_session_alive(client->last_session)?client->last_session:NULL;
        if(!session) { km_item_error(item,"can't find last session"); return KM_FAILED; }
    } else {
        if(!item->client) return KM_DONE;
        KmWindow *window=target.winlink?target.winlink->window:NULL;
        if(window && target.pane && target.pane!=window->active) {
            if((window->modal && target.pane!=window->modal) || target.pane->visible) km_window_select_pane(window,target.pane);
            else { KmZoom zoom=km_zoom_push(window,false,km_args_has(args,'Z')); km_window_select_pane(window,target.pane); km_zoom_pop(&zoom); }
        }
        if(target.winlink) {
            km_session_select(session,target.winlink);
            KmScope now={.session=session,.winlink=session->current,.pane=session->current->window->active}; km_item_set_current(item,&now);
        }
    }
    if(!km_args_has(args,'E')) update_environ(session->options,client,session->environ);
    return show(item,client,session)?KM_DONE:KM_FAILED;
}
