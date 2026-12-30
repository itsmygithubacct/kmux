/* SPDX-License-Identifier: ISC */
/* The window commands, following cmd-new-window.c, cmd-kill-window.c, cmd-select-window.c, cmd-move-window.c and others of tmux 3.8a.
 *
 * Copyright (c) 2007 Nicholas Marriott <nicholas.marriott@gmail.com>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF MIND, USE, DATA OR PROFITS, WHETHER
 * IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING
 * OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */
#include "cmd.h"
#include <limits.h>
#include <string.h>

#define PLACE "#{session_name}:#{window_index}.#{pane_index}"

/* ---- new-window */
/* -S: the window that is there already. False after an error. */
static bool find_existing(KmItem *item, KmSession *session, int index, const char *name, KmWinlink **out) {
    if(index>=0) { *out=km_session_place(session,index); return true; }
    if(!name) return true;
    KmScope scope={.client=item->client,.session=session}; char *wanted=km_expand(item,name,&scope); bool good=true;
    for(size_t i=0;good && i<session->places.count;++i) {
        KmWinlink *place=session->places.items[i];
        if(strcmp(place->window->name,wanted)) continue;
        if(*out) { km_item_error(item,"multiple windows named %s",name); good=false; }
        *out=place;
    }
    km_free(wanted);
    return good;
}
static KmResult make_window(KmItem *item, const KmScope *target, int index, const char *name) {
    const KmArgs *args=item->command->args; KmSession *session=target->session; KmWinlink *existing=NULL; char *error=NULL;
    if(km_args_has(args,'S') && !find_existing(item,session,index,name,&existing)) return KM_FAILED;
    if(existing) {
        if(km_args_has(args,'d')) return KM_DONE;
        km_session_select(session,existing);
        if(item->client && item->client->session) session->current->window->latest=item->client;
        km_windows_fit();
        return KM_DONE;
    }
    if(km_args_has(args,'a') || km_args_has(args,'b')) {
        int room=km_make_room(target->winlink,km_args_has(args,'b')); if(room>=0) index=room;
    }
    bool empty=km_args_has(args,'E') || (km_args_count(args)==1 && !*km_args_string(args,0));
    KmSpawn how={.session=session,.name=name,.index=index,.empty=empty,.detached=km_args_has(args,'d'),.kill=km_args_has(args,'k')};
    km_spawn_arguments(item,&how); KmWinlink *place=km_spawn_window(&how,&error); km_spawn_arguments_free(&how);
    if(!place) { km_item_error(item,"create window failed: %s",error); km_free(error); return KM_FAILED; }
    KmScope made=km_scope(NULL,session,place,place->window->active);
    if(!km_args_has(args,'d') || place==session->current) km_item_set_current(item,&made);
    KmScope printed=made; printed.client=item->target_client;
    km_print_place(item,PLACE,&printed); km_item_hook(item,"after-new-window",&made);
    return KM_DONE;
}
KmResult km_cmd_new_window(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; bool empty=km_args_has(args,'E'); KmScope target; int index; char *name=NULL;
    if(empty && !km_empty_argument(item,&empty)) return KM_FAILED;
    if(!km_target_window_index(item,km_args_get(args,'t'),&target,&index)) return KM_FAILED;
    if(km_args_has(args,'n')) {
        KmScope scope={.client=item->client,.session=target.session};
        name=km_name_argument(item,km_args_get(args,'n'),&scope,"window"); if(!name) return KM_FAILED;
    }
    KmResult result=make_window(item,&target,index,name); km_free(name);
    return result;
}
KmResult km_cmd_respawn_window(KmCommand *command, KmItem *item) {
    KmWinlink *place=item->target.winlink; KmWindow *window=place->window; char *error=NULL; bool kill=km_args_has(command->args,'k'),good=true;
    for(size_t i=0;!kill && i<window->panes.count;++i) if(((KmPane *)window->panes.items[i])->io) {
        km_item_error(item,"respawn window failed: window %s:%d still active",item->target.session->name,place->index); return KM_FAILED;
    }
    km_window_unzoom(window);
    KmPane *pane=window->panes.items[0];
    if(window->modal) window->modal=NULL;
    while(window->panes.count>1) km_window_remove_pane(window,km_list_last(&window->panes));
    if(pane->floating) { km_layout_tile(window->layout,pane->id); km_window_apply_layout(window); }
    KmSpawn how={.session=item->target.session,.place=place,.empty=km_args_has(command->args,'E')};
    km_spawn_arguments(item,&how); good=km_pane_respawn(pane,&how,kill,&error); km_spawn_arguments_free(&how);
    if(!good) { km_item_error(item,"respawn window failed: %s",error); km_free(error); return KM_FAILED; }
    km_window_redraw(window);
    return KM_DONE;
}

/* ---- kill-window and unlink-window */
static void close_window(KmWindow *window) {
    km_window_ref(window);
    while(window->places.count) { KmWinlink *place=km_list_last(&window->places); km_session_unlink(place->session,place); }
    km_window_unref(window);
}
static bool passes(KmItem *item, KmSession *session, KmWinlink *place, const char *filter) {
    if(!filter) return true;
    KmScope scope={.session=session,.winlink=place}; KmFormat *format=km_item_format(item,&scope); bool good=km_filter(format,filter);
    km_format_free(format);
    return good;
}
static KmWinlink *next_to_kill(KmItem *item, KmSession *session, const KmWindow *keep, const char *filter) {
    for(size_t i=0;i<session->places.count;++i) {
        KmWinlink *place=session->places.items[i]; if(place->window!=keep && passes(item,session,place,filter)) return place;
    }
    return NULL;
}
static KmResult kill_others(KmItem *item, const char *filter) {
    KmSession *session=item->target.session; KmWindow *window=item->target.winlink->window; KmWinlink *place; unsigned found=0; bool wanted=false;
    if(session->places.count<2) return KM_DONE;
    km_session_ref(session); km_window_ref(window);
    while((place=next_to_kill(item,session,window,filter))) close_window(place->window);
    /* If it has more than one place in the session, it is not the only one either. */
    for(size_t i=0;i<session->places.count;++i) {
        place=session->places.items[i];
        if(place->window==window) { ++found; wanted=wanted || passes(item,session,place,filter); }
    }
    if(wanted && found>1) close_window(window);
    km_window_unref(window); km_session_unref(session);
    for(size_t i=0;i<km_server.sessions.count;++i) {
        KmSession *s=km_server.sessions.items[i]; if(km_options_number(s->options,"renumber-windows")) km_session_renumber(s);
    }
    km_windows_fit();
    return KM_DONE;
}
KmResult km_cmd_kill_window(KmCommand *command, KmItem *item) {
    const char *filter=km_args_get(command->args,'f'); bool all=km_args_has(command->args,'a');
    if(filter && !all) { km_item_error(item,"-f only valid with -a"); return KM_FAILED; }
    if(all) return kill_others(item,filter);
    km_window_close(item->target.winlink->window); km_windows_fit();
    return KM_DONE;
}
KmResult km_cmd_unlink_window(KmCommand *command, KmItem *item) {
    KmSession *session=item->target.session; const KmWindow *window=item->target.winlink->window;
    size_t own=session->group?session->group->sessions.count:1;
    if(!km_args_has(command->args,'k') && window->places.count==own) { km_item_error(item,"window only linked to one session"); return KM_FAILED; }
    km_unlink_window(session,item->target.winlink); km_windows_fit();
    return KM_DONE;
}

/* ---- list-windows */
KmResult km_cmd_list_windows(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; bool all=km_args_has(args,'a'); const char *text=km_args_get(args,'F'); KmSort sort;
    if(!km_sort_args(item,args,&sort)) return KM_FAILED;
    if(!text) text=all?"#{session_name}:#{window_index}: #{window_name}#{window_raw_flags} (#{window_panes} panes) "
                       "[#{window_width}x#{window_height}] ":
                       "#{window_index}: #{window_name}#{window_raw_flags} (#{window_panes} panes) "
                       "[#{window_width}x#{window_height}] [layout #{window_layout}] #{window_id}#{?window_active, (active),}";
    KmList places=km_sorted_places(all?NULL:item->target.session,&sort); KmListing listing={item,text,km_args_get(args,'f'),places.count};
    for(size_t i=0;i<places.count;++i) {
        KmWinlink *place=places.items[i]; KmScope scope={.client=item->client,.session=place->session,.winlink=place};
        listing.line=places.count; km_listing_print(&listing,km_listing_format(&listing,&scope));
    }
    km_list_free(&places);
    return KM_DONE;
}

/* ---- select-window and its short forms */
static KmResult after_select(KmItem *item, KmSession *session, const KmScope *current) {
    km_item_hook(item,"after-select-window",current);
    if(item->client && item->client->session) session->current->window->latest=item->client;
    km_windows_fit();
    return KM_DONE;
}
static KmResult step(KmItem *item, int direction /* 0: the last one */) {
    KmSession *session=item->target.session; bool alert=km_args_has(item->command->args,'a');
    KmWinlink *place=direction?km_session_next(session,session->current,direction,alert):km_session_last(session);
    if(!place || !km_session_select(session,place)) {
        km_item_error(item,direction>0?"no next window":direction?"no previous window":"no last window"); return KM_FAILED;
    }
    KmScope now=km_scope(NULL,session,session->current,session->current->window->active); km_item_set_current(item,&now);
    return after_select(item,session,&now);
}
KmResult km_cmd_next_window(KmCommand *command, KmItem *item) { (void)command; return step(item,1); }
KmResult km_cmd_previous_window(KmCommand *command, KmItem *item) { (void)command; return step(item,-1); }
KmResult km_cmd_last_window(KmCommand *command, KmItem *item) { (void)command; return step(item,0); }
KmResult km_cmd_select_window(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmSession *session=item->target.session; KmWinlink *place=item->target.winlink;
    if(km_args_has(args,'n')) return step(item,1);
    if(km_args_has(args,'p')) return step(item,-1);
    if(km_args_has(args,'l')) return step(item,0);
    KmScope current=km_item_current(item); bool changed;
    if(km_args_has(args,'T') && place==session->current) {
        if(!km_session_select(session,km_session_last(session))) { km_item_error(item,"no last window"); return KM_FAILED; }
        changed=current.session==session;
    } else changed=km_session_select(session,place);
    if(changed) { current=km_scope(NULL,session,session->current,session->current->window->active); km_item_set_current(item,&current); }
    return after_select(item,session,&current);
}

/* ---- move-window, link-window and swap-window */
static KmResult move(KmItem *item, bool link) {
    const KmArgs *args=item->command->args; KmWinlink *from=item->source.winlink; KmSession *source=item->source.session; KmScope target; int index;
    if(km_args_has(args,'r')) {
        if(!km_target_find(item,km_args_get(args,'t'),KM_TARGET_SESSION,KM_FIND_QUIET,&target)) return KM_FAILED;
        km_session_renumber(target.session); km_windows_fit();
        return KM_DONE;
    }
    if(!km_target_window_index(item,km_args_get(args,'t'),&target,&index)) return KM_FAILED;
    bool before=km_args_has(args,'b');
    if(km_args_has(args,'a') || before) {
        index=km_make_room(target.winlink?target.winlink:target.session->current,before); if(index<0) return KM_FAILED;
    }
    if(!km_link_window(item,from,target.session,index,km_args_has(args,'k'),!km_args_has(args,'d'))) return KM_FAILED;
    km_session_ref(source);
    if(!link) km_unlink_window(source,from);
    /* Only here: the other session has the index that was asked for. */
    if(km_session_alive(source) && !km_args_has(args,'s') && km_options_number(source->options,"renumber-windows")) km_session_renumber(source);
    km_session_unref(source); km_windows_fit();
    return KM_DONE;
}
KmResult km_cmd_move_window(KmCommand *command, KmItem *item) { (void)command; return move(item,false); }
KmResult km_cmd_link_window(KmCommand *command, KmItem *item) { (void)command; return move(item,true); }
KmResult km_cmd_swap_window(KmCommand *command, KmItem *item) {
    KmSession *from=item->source.session,*to=item->target.session; KmWinlink *a=item->source.winlink,*b=item->target.winlink;
    if(from!=to && from->group && from->group==to->group) { km_item_error(item,"can't move window, sessions are grouped"); return KM_FAILED; }
    if(a->window==b->window) return KM_DONE;
    KmWindow *was_a=a->window,*was_b=b->window;
    km_list_remove(&was_a->places,a); km_list_remove(&was_b->places,b);
    a->window=was_b; b->window=was_a;
    km_list_add(&was_a->places,b); km_list_add(&was_b->places,a);
    if(km_server.marked_place==a) km_server.marked_place=b;
    if(km_args_has(command->args,'d')) { km_session_select(to,b); if(from!=to) km_session_select(from,a); }
    km_group_synchronise(from); km_session_redraw(from);
    if(from!=to) { km_group_synchronise(to); km_session_redraw(to); }
    km_windows_fit();
    return KM_DONE;
}

/* ---- rename-window */
KmResult km_cmd_rename_window(KmCommand *command, KmItem *item) {
    KmScope scope=km_target_scope(item); char *name=km_name_argument(item,km_args_string(command->args,0),&scope,"window");
    if(!name) return KM_FAILED;
    km_window_set_name(item->target.winlink->window,name,true); km_free(name);
    return KM_DONE;
}
/* It shows what it finds in choose-tree. */
KmResult km_cmd_find_window(KmCommand *command, KmItem *item) {
    km_item_error(item,"%s: not implemented in kmux yet",command->entry->name); return KM_FAILED;
}
