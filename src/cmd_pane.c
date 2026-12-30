/* SPDX-License-Identifier: ISC */
/* Panes, following cmd-split-window.c, cmd-kill-pane.c, cmd-list-panes.c and cmd-select-pane.c of tmux 3.8a.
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
#include "events.h"
#include "utf8.h"
#include <limits.h>
#include <string.h>

/* Panes that come, go and are chosen: split-window, new-pane, kill-pane, respawn-pane, list-panes, select-pane. */

#define PLACE "#{session_name}:#{window_index}.#{pane_index}"

/* ---- split-window and new-pane */
/* The new pane grows with the mouse until the button is released. */
static void drag_new(KmClient *client, const KmMouse *mouse) {
    KmPane *pane=km_pane_by_id(client->drag_pane); int x,y;
    if(!pane || !pane->floating) { client->drag=NULL; return; }
    km_mouse_in_window(mouse,false,&x,&y);
    int border=km_borderless(pane->options)?0:1,from[2]={(int)client->drag_x,(int)client->drag_y},to[2]={x,y},at[2],size[2];
    for(int i=0;i<2;++i) {
        bool forward=to[i]>=from[i]; size[i]=(forward?to[i]-from[i]:from[i]-to[i])+1; at[i]=(forward?from[i]:from[i]-size[i]+1)+border;
        size[i]-=2*border; if(size[i]<KM_PANE_MINIMUM) size[i]=KM_PANE_MINIMUM;
    }
    if(km_layout_move_floating(pane->window->layout,pane->id,at[0],at[1],(unsigned)size[0],(unsigned)size[1])) km_window_apply_layout(pane->window);
}
static bool active_over_zoom(const KmWindow *window) {
    return km_window_zoomed_pane(window) && window->active && window->active->over_zoom && window->active->floating;
}
/* -x, -y, -X and -Y. *error is the reason. */
static bool float_request(KmItem *item, const KmWindow *window, bool borderless, KmFloatRequest *request, char **error) {
    const KmArgs *args=item->command->args; char *reason=NULL; int edge=borderless?0:2; *request=(KmFloatRequest){KM_UNSET,KM_UNSET,KM_UNSET,KM_UNSET};
    int cols=(int)window->cols,rows=(int)window->rows,wide=cols/2,high=rows/4; int64_t n; bool good=true;
    if(good && km_args_has(args,'x') && (good=km_flag_size(item,'x',0,KM_LAYOUT_MAXIMUM,cols,&n,&reason))) { request->cols=(int)n; wide=(int)n-edge; }
    if(good && km_args_has(args,'y') && (good=km_flag_size(item,'y',0,KM_LAYOUT_MAXIMUM,rows,&n,&reason))) { request->rows=(int)n; high=(int)n-edge; }
    if(good && km_args_has(args,'X') && (good=km_flag_size(item,'X',-wide,cols,cols,&n,&reason))) request->x=(int)n;
    if(good && km_args_has(args,'Y') && (good=km_flag_size(item,'Y',-high,rows,rows,&n,&reason))) request->y=(int)n;
    if(!good) { *error=km_printf("position %s",reason); km_free(reason); }
    return good;
}
bool km_float_place(KmItem *item, KmWindow *window, uint32_t pane, bool borderless, KmPlace *place, char **error) {
    KmFloatRequest request;
    return float_request(item,window,borderless,&request,error) && km_layout_choose_place(window->layout,pane,borderless,&request,place,error);
}
static bool set_style(KmItem *item, KmPane *pane, const char *option, char flag, const char *what) {
    const char *style=km_args_get(item->command->args,flag); char *error=NULL;
    if(!style || km_options_set(pane->options,option,style,false,&error)) return true;
    km_free(error); km_item_error(item,"bad %s: %s",what,style);
    return false;
}
void km_set_title(KmPane *pane, const char *title) {
    if(!km_screen_set_title(pane->screen,title)) return;
    KmFormat *f=km_event_details(); km_format_add(f,"hook_new_title","%s",title); km_notify_with("pane-title-changed",NULL,pane->window,pane,NULL,f); km_window_redraw(pane->window); km_window_redraw_status(pane->window);
}
/* The flags that change options of the new pane. */
static bool dress(KmItem *item, KmPane *pane, int lines) {
    const KmArgs *args=item->command->args; char *error=NULL;
    if(km_args_has(args,'O')) {
        pane->capture_keys=km_args_has(args,'K'); pane->close_on_click=km_args_has(args,'C'); pane->close_on_cancel=km_args_has(args,'D');
    }
    if(!set_style(item,pane,"window-style",'s',"style") || !set_style(item,pane,"window-active-style",'s',"style") ||
       !set_style(item,pane,"pane-active-border-style",'S',"active border style") ||
       !set_style(item,pane,"pane-border-style",'R',"inactive border style")) return false;
    if(lines>=0) { km_options_set_number(pane->options,"pane-border-lines",lines); km_window_apply_layout(pane->window); }
    if(km_args_has(args,'k') || km_args_has(args,'m')) {
        km_options_set(pane->options,"remain-on-exit","key",false,&error); km_free(error);
        if(km_args_has(args,'m')) km_options_set_string(pane->options,"remain-on-exit-format",km_args_get(args,'m'));
    }
    if(km_args_has(args,'T')) { char *title=km_expand_target(item,km_args_get(args,'T')); km_set_title(pane,title); km_free(title); }
    return true;
}
static KmResult split(KmItem *item, bool new_pane) {
    const KmArgs *args=item->command->args; KmPane *beside=item->target.pane; KmWindow *window=beside->window; KmClient *client=item->target_client;
    bool over=active_over_zoom(window),floating=new_pane?!km_args_has(args,'L'):beside->floating,follow=km_args_has(args,'M') && floating;
    int lines=-1; char *error=NULL;
    if(!new_pane && !(over && beside->visible)) { km_window_unzoom(window); over=false; }
    if(km_args_has(args,'O') && !floating) { km_item_error(item,"modal pane must be floating"); return KM_FAILED; }
    if(km_args_has(args,'O') && window->modal) { km_item_error(item,"window already has a modal pane"); return KM_FAILED; }
    if(follow && (!item->mouse.valid || !client)) return KM_DONE;
    bool input=km_args_has(args,'I'),empty=input || km_args_has(args,'E');
    if(!km_empty_argument(item,&empty)) return KM_FAILED;
    if(km_args_has(args,'B') && (lines=km_option_choice(km_option_find("pane-border-lines"),km_args_get(args,'B'),&error))<0) {
        km_item_error(item,"pane-border-lines %s",error); km_free(error); return KM_FAILED;
    }
    const KmOptionEntry *entry=km_option_find("pane-border-lines"); bool borderless=lines<0?km_borderless(window->options):!strcmp(entry->choices[lines],"none");
    KmSpawn how={.session=item->target.session,.place=item->target.winlink,.beside=beside,.index=-1,.empty=empty,.floating=floating,.borderless=borderless,
                 .split=km_args_has(args,'h')?KM_SPLIT_LEFTRIGHT:KM_SPLIT_TOPBOTTOM,.detached=km_args_has(args,'d'),.modal=km_args_has(args,'O'),
                 .split_flags=(km_args_has(args,'b')?KM_SPLIT_BEFORE:0)|(km_args_has(args,'f')?KM_SPLIT_FULL_SIZE:0)};
    how.over_zoom=how.modal || (floating && km_args_has(args,'A'));
    bool restore=over || (how.over_zoom && km_window_zoomed_pane(window)); KmPlace place={0}; bool good;
    if(!floating) good=km_split_size(item,beside,how.split,how.split_flags&KM_SPLIT_FULL_SIZE,&how.size,&error);
    else good=!new_pane || km_float_place(item,window,KM_PANE_NONE,borderless,&place,&error);
    if(!good) { km_item_error(item,"%s",error); km_free(error); return KM_FAILED; }
    if(new_pane && floating) { how.x=place.x; how.y=place.y; how.cols=place.cols; how.rows=place.rows; }
    /* The zoom ends for the change. What floats above a zoomed pane leaves it zoomed. */
    KmZoom zoom=restore?km_zoom_push(window,false,true):km_zoom_push(window,true,km_args_has(args,'Z'));
    km_spawn_arguments(item,&how); KmPane *pane=km_spawn_pane(&how,&error); km_spawn_arguments_free(&how);
    if(!pane) {
        bool started=!strncmp(error,"fork failed",11);
        km_item_error(item,"%s%s",started?"create pane failed: ":"",error); km_free(error);
        if(restore || started) km_zoom_pop(&zoom);
        return KM_FAILED;
    }
    KmResult result=dress(item,pane,lines)?input?km_input_start(item,pane):KM_DONE:KM_FAILED;
    if(result==KM_FAILED) { km_window_remove_pane(window,pane); km_zoom_pop(&zoom); return result; }
    KmScope made=km_scope(NULL,how.session,how.place,pane); if(!how.detached) km_item_set_current(item,&made);
    km_zoom_pop(&zoom); km_window_redraw(window);
    if(follow) { client->drag_pane=pane->id; client->drag=drag_new; drag_new(client,&item->mouse); }
    KmScope printed=made; printed.client=client;
    km_print_place(item,PLACE,&printed); km_item_hook(item,"after-split-window",&made);
    if(result==KM_DONE && km_args_has(args,'W')) { pane->waiter=item; return KM_WAIT; }
    return result;
}
KmResult km_cmd_split_window(KmCommand *command, KmItem *item) { (void)command; return split(item,false); }
KmResult km_cmd_new_pane(KmCommand *command, KmItem *item) { (void)command; return split(item,true); }
KmResult km_cmd_respawn_pane(KmCommand *command, KmItem *item) {
    KmPane *pane=item->target.pane; char *error=NULL;
    KmSpawn how={.session=item->target.session,.place=item->target.winlink,.empty=km_args_has(command->args,'E')};
    km_spawn_arguments(item,&how); bool good=km_pane_respawn(pane,&how,km_args_has(command->args,'k'),&error); km_spawn_arguments_free(&how);
    if(!good) { km_item_error(item,"respawn pane failed: %s",error); km_free(error); return KM_FAILED; }
    km_window_redraw(pane->window); km_window_redraw_status(pane->window);
    return KM_DONE;
}

/* ---- kill-pane */
static KmResult kill_others(KmItem *item, const char *filter) {
    KmWindow *window=item->target.winlink->window; KmList panes={0}; km_window_unzoom(window);
    for(size_t i=0;i<window->panes.count;++i) if(window->panes.items[i]!=item->target.pane) km_list_add(&panes,window->panes.items[i]);
    for(size_t i=0;i<panes.count;++i) {
        KmScope scope={.session=item->target.session,.winlink=item->target.winlink,.pane=panes.items[i]};
        KmFormat *format=km_item_format(item,&scope); bool good=km_filter(format,filter); km_format_free(format);
        if(good) km_window_remove_pane(window,panes.items[i]);
    }
    km_list_free(&panes);
    return KM_DONE;
}
KmResult km_cmd_kill_pane(KmCommand *command, KmItem *item) {
    const char *filter=km_args_get(command->args,'f'); bool all=km_args_has(command->args,'a'); KmPane *pane=item->target.pane;
    if(filter && !all) { km_item_error(item,"-f only valid with -a"); return KM_FAILED; }
    if(all) return kill_others(item,filter);
    if(!pane) { km_item_error(item,"no active pane to kill"); return KM_FAILED; }
    KmWindow *window=pane->window;
    if(window->panes.count==1) { km_window_close(window); km_windows_fit(); return KM_DONE; }
    km_window_remove_pane(window,pane);
    return KM_DONE;
}

/* ---- list-panes */
#define PANE "#{pane_index}: [#{pane_width}x#{pane_height}#{?pane_floating_flag, #{pane_x}#,#{pane_y}#,#{pane_z}}] " \
    "[history #{history_size}/#{history_limit}, #{history_bytes} bytes] #{pane_id}#{?pane_active, (active),}#{?pane_dead, (dead),}"
static void list_window(KmItem *item, KmWinlink *place, const char *fallback, const KmSort *sort) {
    const KmArgs *args=item->command->args; const char *text=km_args_get(args,'F'); KmList panes=km_sorted_panes(NULL,place->window,sort);
    KmListing listing={item,text?text:fallback,km_args_get(args,'f'),0};
    for(size_t i=0;i<panes.count;++i) {
        KmScope scope={.client=item->client,.session=place->session,.winlink=place,.pane=panes.items[i]};
        listing.line=panes.count; km_listing_print(&listing,km_listing_format(&listing,&scope));
    }
    km_list_free(&panes);
}
KmResult km_cmd_list_panes(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmSort sort; bool all=km_args_has(args,'a');
    if(!km_sort_args(item,args,&sort)) return KM_FAILED;
    if(!all && !km_args_has(args,'s')) { list_window(item,item->target.winlink,PANE,&sort); return KM_DONE; }
    for(size_t n=0;n<km_server.sessions.count;++n) {
        KmSession *session=km_server.sessions.items[n];
        for(size_t i=0;(all || session==item->target.session) && i<session->places.count;++i)
            list_window(item,session->places.items[i],all?"#{session_name}:#{window_index}." PANE:"#{window_index}." PANE,&sort);
    }
    return KM_DONE;
}

/* ---- select-pane and last-pane */
static void set_input(KmPane *pane, bool off) {
    pane->input_off=off; km_window_redraw(pane->window); km_window_redraw_status(pane->window);
}
static bool choose(KmItem *item, KmPane *pane) {
    KmWindow *window=pane->window; bool visible=(window->modal && pane!=window->modal) || pane->visible,keep=km_args_has(item->command->args,'Z');
    KmZoom zoom={0}; if(!visible) zoom=km_zoom_push(window,false,keep);
    bool changed=km_window_select_pane(window,pane);
    if(!visible) km_zoom_pop(&zoom);
    if(changed) { KmScope now=km_scope(NULL,item->target.session,item->target.winlink,pane); km_item_set_current(item,&now); }
    km_window_redraw(window); km_window_redraw_status(window);
    return changed;
}
KmResult km_cmd_last_pane(KmCommand *command, KmItem *item) {
    KmWindow *window=item->target.winlink->window; KmPane *pane=window->last.count?window->last.items[0]:NULL;
    /* The other one of two may never have been active, for example after split-window -d. */
    if(!pane && window->panes.count==2) pane=window->panes.items[window->panes.items[0]==window->active];
    if(!pane) { km_item_error(item,"no last pane"); return KM_FAILED; }
    if(km_args_has(command->args,'e')) set_input(pane,false);
    else if(km_args_has(command->args,'d')) set_input(pane,true);
    else choose(item,pane);
    return KM_DONE;
}
static KmResult mark(KmItem *item) {
    const KmArgs *args=item->command->args; KmPane *pane=item->target.pane; KmScope old;
    if(km_args_has(args,'m') && !pane->visible) return KM_DONE;
    KmPane *before=km_target_marked(&old)?old.pane:NULL;
    if(km_args_has(args,'M') || (before==pane && old.winlink==item->target.winlink)) { km_server.marked=NULL; km_server.marked_place=NULL; }
    else { km_server.marked=pane; km_server.marked_place=item->target.winlink; }
    KmPane *now=km_server.marked,*about=now?now:before?before:pane;
    KmFormat *f=km_event_details(); km_event_pane(f,"new_pane",now); km_event_pane(f,"old_pane",before); km_format_add(f,"hook_marked","%d",now!=NULL);
    km_notify_with("marked-pane-changed",NULL,about->window,about,NULL,f);
    if(before) { before->style_changed=true; km_window_redraw(before->window); km_window_redraw_status(before->window); }
    if(now) { now->style_changed=true; km_window_redraw(now->window); km_window_redraw_status(now->window); }
    if(pane->floating) km_window_select_pane(pane->window,pane);
    return KM_DONE;
}
KmResult km_cmd_select_pane(KmCommand *command, KmItem *item) {
    static const struct { char flag; int x,y; } ways[]={{'L',-1,0},{'R',1,0},{'U',0,-1},{'D',0,1}};
    const KmArgs *args=command->args; KmPane *pane=item->target.pane; KmWindow *window=pane->window;
    if(km_args_has(args,'l')) return km_cmd_last_pane(command,item);
    if(km_args_has(args,'m') || km_args_has(args,'M')) return mark(item);
    if(!set_style(item,pane,"window-style",'P',"style") || !set_style(item,pane,"window-active-style",'P',"style")) return KM_FAILED;
    if(km_args_has(args,'P')) km_window_redraw(window);
    if(km_args_has(args,'g')) { km_item_print(item,"%s",km_options_string(pane->options,"window-style")); return KM_DONE; }
    for(size_t i=0;i<KM_COUNT(ways);++i) {
        if(!km_args_has(args,ways[i].flag)) continue;
        KmZoom zoom=km_zoom_push(window,false,true); pane=km_window_neighbour(window,pane,ways[i].x,ways[i].y); km_zoom_pop(&zoom);
        break;
    }
    if(!pane) return KM_DONE;
    if(km_args_has(args,'e') || km_args_has(args,'d')) { set_input(pane,!km_args_has(args,'e')); return KM_DONE; }
    if(km_args_has(args,'T')) { char *title=km_expand_target(item,km_args_get(args,'T')); km_set_title(pane,title); km_free(title); return KM_DONE; }
    if(pane==window->active) return KM_DONE;
    choose(item,pane);
    KmScope current=km_item_current(item); km_item_hook(item,"after-select-pane",&current);
    return KM_DONE;
}
