/* SPDX-License-Identifier: ISC */
/* Moving panes, following cmd-join-pane.c, cmd-break-pane.c and cmd-swap-pane.c of tmux 3.8a.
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
#include <limits.h>
#include <string.h>

/* Panes that go elsewhere: join-pane, move-pane, break-pane and swap-pane. */

/* Indexes are -1 if the window has none, or no more. */
static void moved(KmPane *pane, const KmWindow *from, int old, KmWindow *to, int index) {
    KmFormat *f=km_event_details(); km_event_window(f,"old_window",from); km_event_window(f,"new_window",to);
    if(old!=-1) km_format_add(f,"hook_old_window_index","%d",old);
    if(index!=-1) { km_format_add(f,"hook_window_index","%d",index); km_format_add(f,"hook_new_window_index","%d",index); }
    km_notify_with("pane-moved",NULL,to,pane,NULL,f);
}
static void changed(KmWindow *window) { km_notify("window-layout-changed",NULL,window,NULL,NULL); }

/* ---- move-pane, for a floating pane */
static KmResult place_at(KmItem *item, KmPane *pane, const char *position) {
    if(!km_layout_put(pane->window->layout,pane->id,position)) { km_item_error(item,"unknown position: %s",position); return KM_FAILED; }
    km_window_apply_layout(pane->window); changed(pane->window);
    return KM_DONE;
}
static KmResult set_depth(KmItem *item, KmPane *pane, const char *text) {
    int64_t depth; const char *why=NULL;
    if(!km_number(text,0,UINT_MAX,&depth,&why)) { km_item_error(item,"z-index %s",why); return KM_FAILED; }
    km_layout_set_depth(pane->window->layout,pane->id,(unsigned)depth); km_window_apply_layout(pane->window); changed(pane->window);
    return KM_DONE;
}
static bool coordinate(KmItem *item, char flag, unsigned full, bool border, int *at) {
    int64_t n; char *error=NULL;
    if(!km_args_has(item->command->args,flag)) return true;
    if(!km_flag_size(item,flag,-(int64_t)full,full,full,&n,&error)) { km_item_error(item,"position %s",error); km_free(error); return false; }
    *at=(int)n+(border?1:0);
    return true;
}
static int limited(int64_t n) { return n<-KM_LAYOUT_MAXIMUM?-KM_LAYOUT_MAXIMUM:n>KM_LAYOUT_MAXIMUM?KM_LAYOUT_MAXIMUM:(int)n; }
static KmResult shift(KmItem *item, KmPane *pane) {
    const KmArgs *args=item->command->args; KmWindow *window=pane->window; KmPlace place; bool border=!km_borderless(pane->options);
    if(!km_layout_place(window->layout,pane->id,&place)) return KM_DONE;
    int x=place.x,y=place.y;
    if(!coordinate(item,'X',window->cols,border,&x) || !coordinate(item,'Y',window->rows,border,&y)) return KM_FAILED;
    for(const char *flag="UDLR";*flag;++flag) {
        const char *text=km_args_get(args,*flag),*why=NULL; int64_t by;
        if(!km_args_has(args,*flag)) continue;
        if(!km_number(text?text:"1",INT_MIN,INT_MAX,&by,&why)) { km_item_error(item,"offset %s",why); return KM_FAILED; }
        if(*flag=='U' || *flag=='L') by=-by;
        if(*flag=='U' || *flag=='D') y=limited(y+by); else x=limited(x+by);
    }
    if(x==place.x && y==place.y) return KM_DONE;
    km_layout_move_floating(window->layout,pane->id,x,y,place.cols,place.rows); km_window_apply_layout(window); changed(window);
    return KM_DONE;
}
static void drag(KmClient *client, const KmMouse *mouse) {
    KmPane *pane=km_pane_by_id(client->drag_pane); KmPlace place; int x,y,from_x,from_y;
    if(!pane || !pane->floating || !km_layout_place(pane->window->layout,pane->id,&place)) { client->drag=NULL; return; }
    km_mouse_in_window(mouse,false,&x,&y); km_mouse_in_window(mouse,true,&from_x,&from_y);
    if(x==from_x && y==from_y) return;
    km_layout_move_floating(pane->window->layout,pane->id,place.x+x-from_x,place.y+y-from_y,place.cols,place.rows);
    km_window_apply_layout(pane->window);
}
static KmResult follow_mouse(KmItem *item) {
    KmClient *client=item->client; KmScope at;
    if(!km_target_from_mouse(&item->mouse,true,&at) || !client || client->session!=at.session || !at.pane->floating) return KM_DONE;
    km_window_focus_pane(at.pane->window,at.pane);
    client->drag_pane=at.pane->id; client->drag=drag; drag(client,&item->mouse);
    return KM_DONE;
}

/* ---- join-pane */
static KmResult tile(KmItem *item, KmPane *pane) {
    KmWindow *window=pane->window;
    if(!km_layout_tile(window->layout,pane->id)) { km_item_error(item,"no space for a new pane"); return KM_FAILED; }
    km_window_apply_layout(window);
    if(!km_args_has(item->command->args,'d')) km_window_select_pane(window,pane);
    changed(window);
    return KM_DONE;
}
static KmResult join(KmItem *item) {
    const KmArgs *args=item->command->args; KmPane *pane=item->source.pane,*beside=item->target.pane; KmWindow *from=pane->window,*to=beside->window;
    KmSession *session=item->target.session; int index=item->target.winlink->index,old=item->source.winlink->index,size; char *error=NULL;
    if(pane==from->modal || beside==to->modal) { km_item_error(item,"pane is modal"); return KM_FAILED; }
    km_window_unzoom(to); km_window_unzoom(from);
    if(pane==beside) {
        if(pane->floating) return tile(item,pane);
        km_item_error(item,"source and target panes must be different"); return KM_FAILED;
    }
    KmSplit split=km_args_has(args,'h')?KM_SPLIT_LEFTRIGHT:KM_SPLIT_TOPBOTTOM; bool full=km_args_has(args,'f');
    bool good=km_split_size(item,beside,split,full,&size,&error);
    if(good && !km_layout_join(to->layout,beside->id,from->layout,pane->id,split,size,(km_args_has(args,'b')?KM_SPLIT_BEFORE:0)|(full?KM_SPLIT_FULL_SIZE:0))) {
        good=false; error=km_strdup("no space for a new pane");
    }
    if(!good) { km_item_error(item,"size or position %s",error); km_free(error); return KM_FAILED; }
    km_window_ref(from);
    if(from!=to) { km_window_release_pane(from,pane); if(from->panes.count) km_window_apply_layout(from); }
    changed(from);
    km_window_adopt_pane(to,pane); km_windows_fit();
    if(!km_args_has(args,'d')) {
        km_window_select_pane(to,pane); km_session_select(session,km_session_place(session,index));
        KmScope now=km_scope(NULL,session,session->current,session->current->window->active); km_item_set_current(item,&now);
    }
    km_session_redraw(session); moved(pane,from,old,to,index);
    if(!from->panes.count) { km_window_close(from); km_windows_fit(); } else changed(from);
    changed(to); km_window_unref(from);
    return KM_DONE;
}
KmResult km_cmd_join_pane(KmCommand *command, KmItem *item) { (void)command; return join(item); }
KmResult km_cmd_move_pane(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmPane *pane=item->target.pane; bool moves=false;
    if(km_args_has(args,'M')) return follow_mouse(item);
    for(const char *flag="PzXYUDLR";*flag;++flag) moves=moves || km_args_has(args,*flag);
    if(!moves) return join(item);
    if(!pane->floating) { km_item_error(item,"pane is not floating"); return KM_FAILED; }
    if(km_args_has(args,'P')) return place_at(item,pane,km_args_get(args,'P'));
    if(km_args_has(args,'z')) return set_depth(item,pane,km_args_get(args,'z'));
    return shift(item,pane);
}

/* ---- break-pane */
static KmResult start_floating(KmItem *item, KmPane *pane) {
    KmWindow *window=pane->window; KmPlace place; char *error=NULL;
    if(pane->floating) { km_item_error(item,"pane is already floating"); return KM_FAILED; }
    if(km_window_zoomed_pane(window)) { km_item_error(item,"can't float a pane while window is zoomed"); return KM_FAILED; }
    if(!km_float_place(item,window,pane->id,km_borderless(window->options),&place,&error)) {
        km_item_error(item,"failed to float pane: %s",error); km_free(error); return KM_FAILED;
    }
    km_layout_float(window->layout,pane->id,place.x,place.y,place.cols,place.rows); km_window_apply_layout(window);
    if(!km_args_has(item->command->args,'d')) km_window_select_pane(window,pane);
    changed(window);
    return KM_DONE;
}
/* The pane becomes a window of its own. */
static KmWinlink *new_home(KmItem *item, KmPane *pane, KmSession *to, int index, const char *name) {
    KmWindow *old=pane->window,*window=km_window_new(old->cols,old->rows); char *error=NULL;
    window->cell_width=old->cell_width; window->cell_height=old->cell_height; window->latest=item->target_client;
    km_window_release_pane(old,pane); km_layout_remove(old->layout,pane->id); km_window_apply_layout(old); changed(old);
    window->layout=km_layout_new(window->cols,window->rows,pane->id); km_window_adopt_pane(window,pane); km_window_select_pane(window,pane);
    char *words=pane->command.count?km_words_text(&pane->command):NULL,*own=name?km_strdup(name):km_window_name_from(words && *words?words:pane->shell?pane->shell:"");
    km_free(window->name); window->name=own; km_free(words);
    if(name) { window->fixed_name=true; km_options_set_number(window->options,"automatic-rename",0); }
    KmWinlink *place=km_session_link(to,window,index,&error);
    if(place) { km_notify("window-linked",to,window,NULL,NULL); km_group_synchronise(to); km_notify("window-created",NULL,window,NULL,NULL); }
    else { km_item_error(item,"%s",error); km_free(error); }
    km_window_unref(window);
    return place;
}
static KmResult break_out(KmItem *item, const char *name) {
    const KmArgs *args=item->command->args; KmPane *pane=item->source.pane; KmWindow *window=pane->window; KmSession *source=item->source.session;
    KmScope target; int index; bool before=km_args_has(args,'b'),select=!km_args_has(args,'d'); KmWinlink *place;
    if(!km_target_window_index(item,km_args_get(args,'t'),&target,&index)) return KM_FAILED;
    if(km_args_has(args,'a') || before) {
        index=km_make_room(target.winlink?target.winlink:target.session->current,before); if(index<0) return KM_FAILED;
    }
    int old=item->source.winlink->index; km_window_unzoom(window); km_session_ref(source); km_window_ref(window);
    if(window->panes.count==1) {
        if(!km_link_window(item,item->source.winlink,target.session,index,false,select)) { km_session_unref(source); km_window_unref(window); return KM_FAILED; }
        if(name) km_window_set_name(window,name,true);
        km_unlink_window(source,item->source.winlink); km_windows_fit(); place=km_window_place_in(window,target.session);
    } else {
        if(index>=0 && km_session_place(target.session,index)) {
            km_item_error(item,"index in use: %d",index);
            km_session_unref(source); km_window_unref(window); return KM_FAILED;
        }
        place=new_home(item,pane,target.session,index,name);
        if(place && select) {
            km_session_select(target.session,place);
            KmScope now=km_scope(NULL,target.session,place,pane); km_item_set_current(item,&now);
        }
    }
    if(km_session_alive(source)) km_session_redraw(source);
    km_session_unref(source);
    if(!place) { km_window_unref(window); return KM_FAILED; }
    km_session_redraw(target.session); moved(pane,window,old,place->window,place->index); km_window_unref(window);
    KmScope printed=km_scope(NULL,target.session,place,pane); printed.client=item->target_client;
    km_print_place(item,"#{session_name}:#{window_index}.#{pane_index}",&printed);
    return KM_DONE;
}
KmResult km_cmd_break_pane(KmCommand *command, KmItem *item) {
    const char *text=km_args_get(command->args,'n'); char *name=NULL;
    if(item->source.pane==item->source.pane->window->modal) { km_item_error(item,"pane is modal"); return KM_FAILED; }
    if(km_args_has(command->args,'W')) return start_floating(item,item->source.pane);
    if(text && !(name=km_clean_name(text,false))) { km_item_error(item,"invalid window name: %s",text); return KM_FAILED; }
    KmResult result=break_out(item,name); km_free(name);
    return result;
}

/* ---- swap-pane */
/* The next tiled pane in this direction, going round. */
static KmPane *tiled_beside(const KmWindow *window, const KmPane *pane, int step) {
    size_t n=window->panes.count,at=km_list_index(&window->panes,pane);
    for(size_t i=0;i<n;++i) { at=(at+(step>0?1:n-1))%n; KmPane *p=window->panes.items[at]; if(!p->floating) return p; }
    return NULL;
}
static void exchange(KmPane *a, KmPane *b) {
    KmWindow *from=a->window,*to=b->window;
    if(from==to) { km_layout_swap(from->layout,a->id,b->id); km_window_apply_layout(from); return; }
    km_layout_swap_between(from->layout,a->id,to->layout,b->id);
    from->panes.items[km_list_index(&from->panes,a)]=b; to->panes.items[km_list_index(&to->panes,b)]=a;
    a->window=to; b->window=from;
    km_window_adopt_pane(from,b); km_window_adopt_pane(to,a);
}
KmResult km_cmd_swap_pane(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmPane *a=item->source.pane,*b=item->target.pane; KmWindow *to=b->window,*from=a->window;
    bool down=km_args_has(args,'D'),up=km_args_has(args,'U'),keep=km_args_has(args,'Z');
    if(a==from->modal || b==to->modal) { km_item_error(item,"pane is modal"); return KM_FAILED; }
    KmZoom zoom=km_zoom_push(to,false,keep),other={0}; int from_index=item->source.winlink->index,to_index=item->target.winlink->index;
    if(down || up) {
        if(b->floating) { km_item_error(item,"cannot swap %s on floating pane",down?"down":"up"); km_zoom_pop(&zoom); return KM_FAILED; }
        from=to; a=tiled_beside(to,b,down?1:-1);
    }
    if(from!=to) other=km_zoom_push(from,false,keep);
    if(a && a!=b) {
        exchange(a,b);
        if(!km_args_has(args,'d')) { km_window_select_pane(from,b); if(from!=to) km_window_select_pane(to,a); }
        else { if(from->active==a) km_window_select_pane(from,b); if(to->active==b) km_window_select_pane(to,a); }
        if(from!=to) {
            km_list_remove(&from->last,a); km_list_remove(&to->last,b);
            km_window_redraw(from); moved(a,from,from_index,to,to_index); moved(b,to,to_index,from,from_index);
        }
        km_window_redraw(to); changed(from); if(from!=to) changed(to);
    }
    if(from!=to) km_zoom_pop(&other);
    km_zoom_pop(&zoom);
    return KM_DONE;
}
