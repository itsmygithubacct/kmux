/* SPDX-License-Identifier: ISC */
/* Sizes and layouts, following cmd-resize-pane.c, cmd-resize-window.c, cmd-rotate-window.c and cmd-select-layout.c of tmux 3.8a.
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

/* Sizes of windows and panes: resize-window, resize-pane, rotate-window and the layout commands. */

static void changed(KmWindow *window) {
    km_window_apply_layout(window); km_notify("window-layout-changed",NULL,window,NULL,NULL);
}

/* ---- resize-window */
KmResult km_cmd_resize_window(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmWindow *window=item->target.winlink->window; int64_t by=1,cols=window->cols,rows=window->rows;
    const char *why=NULL,*text=km_args_string(args,0); char *error=NULL;
    if(text && !km_number(text,1,INT_MAX,&by,&why)) { km_item_error(item,"adjustment %s",why); return KM_FAILED; }
    if(km_args_has(args,'x') && !km_flag_number(item,args,'x',"width",1,KM_LAYOUT_MAXIMUM,&cols)) return KM_FAILED;
    if(km_args_has(args,'y') && !km_flag_number(item,args,'y',"height",1,KM_LAYOUT_MAXIMUM,&rows)) return KM_FAILED;
    if(km_args_has(args,'L')) { if(cols>=by) cols-=by; }
    else if(km_args_has(args,'R')) cols+=by;
    else if(km_args_has(args,'U')) { if(rows>=by) rows-=by; }
    else if(km_args_has(args,'D')) rows+=by;
    unsigned c=(unsigned)cols,r=(unsigned)rows;
    if(km_args_has(args,'A') || km_args_has(args,'a')) km_window_client_size(window,item->target.session,km_args_has(args,'A'),&c,&r);
    km_options_set(window->options,"window-size","manual",false,&error); km_free(error);
    window->manual_cols=c<1?1:c>KM_LAYOUT_MAXIMUM?KM_LAYOUT_MAXIMUM:c; window->manual_rows=r<1?1:r>KM_LAYOUT_MAXIMUM?KM_LAYOUT_MAXIMUM:r;
    km_windows_fit();
    return KM_DONE;
}

/* ---- resize-pane */
/* -T: what is below the cursor goes, and as many lines come back from the history. */
static KmResult trim(KmPane *pane) {
    KmScreen *screen=pane->screen; unsigned below=screen->rows-1-screen->cy,history=km_grid_history(screen->grid);
    if(pane->mode) return KM_DONE;
    if(below>history) below=history;
    if(!below) return KM_DONE;
    km_grid_resize_rows(screen->grid,screen->rows-below,screen->cy,true); km_grid_resize_rows(screen->grid,screen->rows,screen->cy,true);
    screen->cy+=below; ++screen->revision; km_pane_redraw(pane);
    return KM_DONE;
}
static void drag_border(KmClient *client, const KmMouse *mouse) {
    KmScope at; int x,y,from_x,from_y;
    if(!km_target_from_mouse(mouse,false,&at)) { client->drag=NULL; return; }
    KmWindow *window=at.winlink->window;
    km_mouse_in_window(mouse,false,&x,&y); km_mouse_in_window(mouse,true,&from_x,&from_y);
    if(x<0 || y<0 || from_x<0 || from_y<0) return;
    if(km_layout_drag(window->layout,(unsigned)from_x,(unsigned)from_y,(unsigned)x,(unsigned)y)) changed(window);
}
static int at_least_one(int size) { return size<KM_PANE_MINIMUM?KM_PANE_MINIMUM:size; }
/* A border or a corner of a floating pane. The top border moves it. The column next to a corner counts as the
 * corner, because cells are narrow. */
static void drag_floating(KmClient *client, const KmMouse *mouse) {
    KmPane *pane=km_pane_by_id(client->drag_pane); KmPlace p; int x,y,fx,fy;
    if(!pane || !pane->floating || !km_layout_place(pane->window->layout,pane->id,&p)) { client->drag=NULL; return; }
    km_mouse_in_window(mouse,false,&x,&y); km_mouse_in_window(mouse,true,&fx,&fy);
    int left=p.x-1,right=p.x+(int)p.cols,top=p.y-1,bottom=p.y+(int)p.rows,cols=(int)p.cols,rows=(int)p.rows;
    bool near_left=fx==left || fx==left+1,near_right=fx==right || fx==right+1;
    if((near_left || near_right) && (fy==top || fy==bottom)) {
        cols=at_least_one(near_left?cols+fx-x:x-p.x); rows=fy==top?rows+fy-y:y-p.y;
        if(rows<KM_PANE_MINIMUM && near_left && fy==bottom) return;
        rows=at_least_one(rows);
        if(near_left) p.x=x+1;
        if(fy==top) p.y=y+1;
    } else if(fx==right) cols=x-p.x;
    else if(fx==left) { cols+=fx-x; p.x=x+1; }
    else if(fy==bottom) rows=y-p.y;
    else if(fy==top) { p.x+=x-fx; p.y=y+1; }
    else return;
    if(cols<KM_PANE_MINIMUM || rows<KM_PANE_MINIMUM) return;
    if(km_layout_move_floating(pane->window->layout,pane->id,p.x,p.y,(unsigned)cols,(unsigned)rows)) km_window_apply_layout(pane->window);
}
static KmResult follow_mouse(KmItem *item) {
    KmClient *client=item->client; KmScope at;
    if(!km_target_from_mouse(&item->mouse,true,&at) || !client || client->session!=at.session) return KM_DONE;
    if(at.pane->floating) { km_window_focus_pane(at.pane->window,at.pane); client->drag_pane=at.pane->id; client->drag=drag_floating; }
    else client->drag=drag_border;
    client->drag(client,&item->mouse);
    return KM_DONE;
}
static bool size_to(KmItem *item, char flag, KmSplit split, const char *name) {
    KmPane *pane=item->target.pane; KmWindow *window=pane->window; int64_t size; char *error=NULL; bool rows=split==KM_SPLIT_TOPBOTTOM;
    if(!km_args_size(item->command->args,flag,0,KM_LAYOUT_MAXIMUM,rows?window->rows:window->cols,&size,&error)) {
        km_item_error(item,"%s %s",name,error); km_free(error); return false;
    }
    /* The status line of the pane takes a row of its place. */
    KmBorderStatus status=km_window_border_status(window);
    if(rows && ((status==KM_BORDER_STATUS_TOP && pane->y==1) ||
                (status==KM_BORDER_STATUS_BOTTOM && pane->y+(int)pane->rows==(int)window->rows-1))) ++size;
    if(!pane->floating) { km_layout_resize_pane_to(window->layout,pane->id,split,(unsigned)size); changed(window); }
    else if(!km_layout_resize_floating_to(window->layout,pane->id,split,(unsigned)size,&error)) {
        km_item_error(item,"size %s",error); km_free(error); return false;
    }
    return true;
}
KmResult km_cmd_resize_pane(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmPane *pane=item->target.pane; KmWindow *window=pane->window; bool opposite=false;
    if(km_args_has(args,'T')) return trim(pane);
    if(km_args_has(args,'M')) return follow_mouse(item);
    if(km_args_has(args,'Z')) { if(!km_window_unzoom(window)) km_window_zoom(window,pane); return KM_DONE; }
    if(!pane->floating) km_window_unzoom(window);
    if(km_args_has(args,'x') && !size_to(item,'x',KM_SPLIT_LEFTRIGHT,"width")) return KM_FAILED;
    if(km_args_has(args,'y') && !size_to(item,'y',KM_SPLIT_TOPBOTTOM,"height")) return KM_FAILED;
    for(const char *flag="UDLR";*flag;++flag) {
        if(!km_args_has(args,*flag)) continue;
        const char *text=km_args_get(args,*flag),*why=NULL; int64_t by; char *error=NULL; bool less=*flag=='L' || *flag=='U';
        KmSplit split=*flag=='L' || *flag=='R'?KM_SPLIT_LEFTRIGHT:KM_SPLIT_TOPBOTTOM;
        if(!text) text=km_args_count(args)?km_args_string(args,0):"1";
        if(!km_number(text,INT_MIN,INT_MAX,&by,&why)) { km_item_error(item,"adjustment %s",why); return KM_FAILED; }
        if(!pane->floating) { km_layout_resize_pane(window->layout,pane->id,split,(int)(less && by>INT_MIN?-by:by),true); changed(window); continue; }
        opposite=opposite || less; /* and it stays so for the flags that follow, as in tmux */
        if(!km_layout_resize_floating(window->layout,pane->id,split,(int)by,opposite,&error)) {
            km_item_error(item,"adjustment %s",error); km_free(error); return KM_FAILED;
        }
    }
    changed(window);
    return KM_DONE;
}

/* ---- rotate-window */
KmResult km_cmd_rotate_window(KmCommand *command, KmItem *item) {
    KmWindow *window=item->target.winlink->window; size_t count=window->panes.count; bool down=km_args_has(command->args,'D');
    KmZoom zoom=km_zoom_push(window,false,km_args_has(command->args,'Z'));
    km_layout_rotate(window->layout,down); km_window_apply_layout(window);
    /* The place that was active stays active, with another pane in it. */
    size_t at=km_list_index(&window->panes,window->active); KmPane *pane=window->panes.items[(at+(down?count-1:1))%count];
    km_window_select_pane(window,pane);
    KmScope now=km_scope(NULL,item->target.session,item->target.winlink,pane); km_item_set_current(item,&now);
    km_zoom_pop(&zoom); km_window_redraw(window);
    return KM_DONE;
}

/* ---- select-layout, next-layout and previous-layout */
static char *layout_now(const KmWindow *window, const KmClient *client) {
    unsigned flags=client && client->flags&KM_CLIENT_CONTROL && !(client->flags&KM_CLIENT_NEW_LAYOUTS)?KM_LAYOUT_OLD:0;
    uint32_t *last=km_alloc((window->last.count+1)*sizeof(*last));
    for(size_t i=0;i<window->last.count;++i) last[i]=((const KmPane *)window->last.items[i])->id;
    char *text=km_layout_print(window->layout,flags,(unsigned)km_options_number(window->options,"pane-base-index"),last,window->last.count);
    km_free(last);
    return text;
}
static void arrange(KmWindow *window, int index) {
    KmLayoutSizes sizes={.main_width=km_options_string(window->options,"main-pane-width"),.main_height=km_options_string(window->options,"main-pane-height"),
                         .other_width=km_options_string(window->options,"other-pane-width"),.other_height=km_options_string(window->options,"other-pane-height"),
                         .tiled_columns=(unsigned)km_options_number(window->options,"tiled-layout-max-columns")};
    km_layout_arrange(window->layout,index,&sizes); window->layout_index=index;
}
/* From the text of a layout, with the panes that were active in it. */
static bool apply_text(KmItem *item, KmWindow *window, const char *text) {
    KmLayoutFocus focus={0}; char *error=NULL;
    if(!km_layout_apply(window->layout,text,window->id,&focus,&error)) { km_item_error(item,"%s: %s",error,text); km_free(error); return false; }
    km_window_apply_layout(window);
    /* tmux tells twice about a layout in the old format, and programs for its control mode know that. */
    if(text[strspn(text," \t\r\n")]!='{') changed(window);
    if(!focus.focus) return true;
    KmPane *active=focus.active==KM_PANE_NONE?NULL:km_pane_by_id(focus.active);
    if(active && active->window==window) km_window_select_pane(window,active);
    window->last.count=0;
    for(size_t i=0;i<focus.last_count;++i) {
        KmPane *pane=km_pane_by_id(focus.last[i]);
        if(pane && pane->window==window && pane!=window->active && km_list_index(&window->last,pane)==window->last.count) km_list_add(&window->last,pane);
    }
    km_free(focus.last);
    return true;
}
static KmResult layout_done(KmWindow *window, char *old) {
    km_free(old); km_window_apply_layout(window);
    km_layout_size(window->layout,&window->cols,&window->rows); /* the text can have another size, for a moment */
    km_windows_fit(); changed(window);
    return KM_DONE;
}
static KmResult layout_step(KmItem *item, int step) {
    KmWindow *window=item->target.winlink->window; km_window_unzoom(window);
    char *old=window->old_layout; window->old_layout=layout_now(window,item->target_client);
    arrange(window,km_layout_next(window->layout_index,step));
    return layout_done(window,old);
}
KmResult km_cmd_next_layout(KmCommand *command, KmItem *item) { (void)command; return layout_step(item,1); }
KmResult km_cmd_previous_layout(KmCommand *command, KmItem *item) { (void)command; return layout_step(item,-1); }
KmResult km_cmd_select_layout(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmWindow *window=item->target.winlink->window; bool undo=km_args_has(args,'o'); const char *name=km_args_string(args,0);
    if(km_args_has(args,'n')) return layout_step(item,1);
    if(km_args_has(args,'p')) return layout_step(item,-1);
    km_window_unzoom(window);
    char *old=window->old_layout; window->old_layout=layout_now(window,item->target_client);
    if(km_args_has(args,'E')) { km_layout_spread(window->layout,item->target.pane->id); return layout_done(window,old); }
    if(!name && undo) name=old;
    if(!undo) {
        int index=name?km_layout_find(name):window->layout_index;
        if(index>=0) { arrange(window,index); return layout_done(window,old); }
    }
    if(!name) { km_free(old); return KM_DONE; }
    if(!apply_text(item,window,name)) { km_free(window->old_layout); window->old_layout=old; return KM_FAILED; }
    return layout_done(window,old);
}
