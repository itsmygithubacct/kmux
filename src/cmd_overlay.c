/* SPDX-License-Identifier: ISC */
/* The places that -x and -y name follow cmd-display-menu.c of tmux 3.8a:
 *
 * Copyright (c) 2019 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "clock.h"
#include "cmd.h"
#include "menu.h"
#include "overlay.h"
#include <stdlib.h>
#include <string.h>

/* display-menu, display-popup, display-panes and clock-mode. */

/* ---- Places. A place is worked out from its lower left corner, as in tmux, and a menu is placed in the window,
 * a popup on the terminal. Some numbers wrap below 0 in tmux and scripts can print them, so they do here. */
static void add(KmFormat *f, const char *name, int64_t n) { km_format_add(f,name,"%lld",(long long)n); }
static int64_t at_least_0(int64_t n) { return n<0?0:n; }

/* Where the name of the window is in the status line. False if it is not there. */
static bool in_status(const KmClient *c, const KmWinlink *l, unsigned *line, unsigned *start) {
    for(*line=0;*line<km_client_status_lines(c);++*line) {
        const KmStyleRanges *ranges=&c->status_ranges[*line];
        for(size_t i=0;i<ranges->count;++i) if(ranges->items[i].type==KM_RANGE_WINDOW && ranges->items[i].argument==(unsigned)l->index) { *start=ranges->items[i].start; return true; }
    }
    return false;
}
static int64_t expand(KmFormat *f, const KmArgs *args, char flag) {
    static const struct { char flag; const char *letter,*format; } names[]={
        {'x',"C","#{popup_centre_x}"},{'x',"R","#{popup_pane_right}"},{'x',"P","#{popup_pane_left}"},{'x',"M","#{popup_mouse_centre_x}"},
        {'x',"L","#{popup_last_x}"},{'x',"W","#{popup_window_status_line_x}"},
        {'y',"C","#{popup_centre_y}"},{'y',"P","#{popup_pane_bottom}"},{'y',"M","#{popup_mouse_top}"},
        {'y',"L","#{popup_last_y}"},{'y',"S","#{popup_status_line_y}"},{'y',"W","#{popup_window_status_line_y}"}};
    const char *text=km_args_get(args,flag); if(!text) text="C";
    for(size_t i=0;i<KM_COUNT(names);++i) if(names[i].flag==flag && !strcmp(text,names[i].letter)) { text=names[i].format; break; }
    char *value=km_format_expand(f,text); int64_t n=strtol(value,NULL,10); km_free(value); return n;
}
static void menu_place(KmClient *c, KmItem *item, const KmArgs *args, unsigned cols, unsigned rows, unsigned *x, unsigned *y) {
    const KmScope scope=km_target_scope(item); const KmPane *p=item->target.pane; const KmMouse *m=&item->mouse;
    const KmWindow *shown=c->session->current->window,*w=m->valid?shown:item->target.winlink->window;
    const int64_t high=rows,most_x=w->cols>cols?w->cols-cols:0,most_y=w->rows>rows?w->rows-rows:0,all=w->rows; unsigned line,start;
    const bool top=!strcmp(km_options_choice(c->session->options,"status-position"),"top"); KmFormat *f=km_item_format(item,&scope);
    add(f,"popup_width",cols); add(f,"popup_height",rows); add(f,"popup_last_x",w->menu_x); add(f,"popup_last_y",w->menu_y+high);
    if(km_client_status_lines(c)) {
        if(in_status(c,item->target.winlink,&line,&start)) { add(f,"popup_window_status_line_x",start+c->view_x); add(f,"popup_window_status_line_y",top?high:all); }
        add(f,"popup_status_line_y",top?high:all);
    }
    int64_t n=(all-1)/2+rows/2; add(f,"popup_centre_x",at_least_0(((int64_t)w->cols-1)/2-cols/2)); add(f,"popup_centre_y",n>=all?most_y:n);
    if(m->valid) {
        unsigned view=km_client_view_rows(c); if(c->cols>=shown->cols && view>=shown->rows) view=shown->rows;
        int64_t mx=(int64_t)m->x+c->view_x,my=(int64_t)m->y+c->view_y;
        if(!m->status_at) my=m->y>=m->status_lines?my-m->status_lines:c->view_y; else if(m->status_at>0 && m->y>=(unsigned)m->status_at) my=(int64_t)c->view_y+view-1;
        add(f,"popup_mouse_x",mx); add(f,"popup_mouse_y",my); add(f,"popup_mouse_centre_x",at_least_0(mx-cols/2));
        n=my-rows/2; add(f,"popup_mouse_centre_y",n+high>=all?most_y:n);
        add(f,"popup_mouse_top",my+high>=all?all-1:my+high); add(f,"popup_mouse_bottom",at_least_0(my-high));
    }
    n=p->y+high; add(f,"popup_pane_top",n>=all?most_y:n); add(f,"popup_pane_bottom",(uint32_t)(p->y+(int)p->rows));
    add(f,"popup_pane_left",(uint32_t)p->x); add(f,"popup_pane_right",at_least_0((int64_t)p->x+p->cols-cols));
    n=at_least_0(expand(f,args,'x')); *x=(unsigned)(n>most_x?most_x:n);
    n=expand(f,args,'y'); n=n<high?0:n-high; *y=(unsigned)(n>most_y?most_y:n);
    km_format_free(f);
}
/* cols and rows are not more than the terminal has. */
static void popup_place(const KmClient *c, KmItem *item, const KmArgs *args, unsigned cols, unsigned rows, unsigned *x, unsigned *y) {
    const KmScope scope=km_target_scope(item); const KmPane *p=item->target.pane; const KmWindow *w=item->target.winlink->window; const KmMouse *m=&item->mouse;
    const int64_t high=rows,all=c->rows,lines=km_client_status_lines(c); unsigned line,start;
    const bool top=!strcmp(km_options_choice(c->session->options,"status-position"),"top"); const int64_t above=top?lines:0; KmFormat *f=km_item_format(item,&scope);
    add(f,"popup_width",cols); add(f,"popup_height",rows); add(f,"popup_last_x",w->menu_x); add(f,"popup_last_y",w->menu_y+high);
    if(lines) {
        if(in_status(c,item->target.winlink,&line,&start)) { add(f,"popup_window_status_line_x",start); add(f,"popup_window_status_line_y",top?line+1+high:all-lines+line); }
        add(f,"popup_status_line_y",top?lines+high:all-lines);
    }
    int64_t n=(all-1)/2+rows/2; add(f,"popup_centre_x",at_least_0(((int64_t)c->cols-1)/2-cols/2)); add(f,"popup_centre_y",n>=all?all-high:n);
    if(m->valid) {
        add(f,"popup_mouse_x",m->x); add(f,"popup_mouse_y",m->y); add(f,"popup_mouse_centre_x",at_least_0((int64_t)m->x-cols/2));
        n=(uint32_t)(m->y-rows/2); add(f,"popup_mouse_centre_y",n+high>=all?all-high:n);
        n=m->y+high; add(f,"popup_mouse_top",n>=all?all-1:n); add(f,"popup_mouse_bottom",(uint32_t)(m->y-rows));
    }
    n=(uint32_t)(above+p->y-c->view_y+high); add(f,"popup_pane_top",n>=all?all-high:n); add(f,"popup_pane_bottom",(uint32_t)(above+p->y+p->rows-c->view_y));
    add(f,"popup_pane_left",(uint32_t)(p->x-(int)c->view_x)); add(f,"popup_pane_right",at_least_0((int64_t)p->x+p->cols-c->view_x-cols));
    n=expand(f,args,'x'); *x=(unsigned)(n+cols>=c->cols?c->cols-cols:at_least_0(n));
    n=expand(f,args,'y'); n=n<high?0:n-high; *y=(unsigned)(n+high>=all?all-high:n);
    km_format_free(f);
}

/* ---- Commands */
static bool border_lines(KmItem *item, const KmArgs *args, const char *option, int *lines) {
    const char *value=km_args_get(args,'b'); char *error=NULL; *lines=KM_BOX_DEFAULT; if(!value) return true;
    *lines=km_option_choice(km_option_find(option),value,&error); if(!error) return true;
    km_item_error(item,"%s %s",option,error); km_free(error); return false;
}
static char *title_of(KmItem *item, const KmArgs *args) { return km_args_has(args,'T')?km_expand_target(item,km_args_get(args,'T')):km_strdup(""); }

KmResult km_cmd_display_menu(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmClient *c=item->target_client; int64_t choice=0; char *error=NULL; const char *first=km_args_get(args,'C');
    if(!c || !c->session) return KM_DONE;
    if(first && !strcmp(first,"-")) choice=-1;
    else if(km_args_has(args,'C') && !km_args_number(args,'C',0,UINT32_MAX,&choice,&error)) { km_item_error(item,"starting choice %s",error); km_free(error); return KM_FAILED; }
    char *title=title_of(item,args); KmMenu *menu=km_menu_new(title); km_free(title);
    const KmScope scope=km_target_scope(item); const unsigned count=km_args_count(args);
    for(unsigned i=0;i<count;++i) {
        const char *name=km_args_string(args,i); if(!*name) { km_menu_add(menu,item,&scope,NULL,KM_KEY_NONE,NULL); continue; }
        if(count-i<3) { km_item_error(item,"not enough arguments"); km_menu_free(menu); return KM_FAILED; }
        const KmKey key=km_key_parse(km_args_string(args,i+1)); km_menu_add(menu,item,&scope,name,key,km_args_string(args,i+2)); i+=2;
    }
    if(!km_menu_count(menu)) { km_menu_free(menu); return KM_DONE; }
    KmMenuStart start={.window=item->mouse.valid?c->session->current->window:item->target.winlink->window,.choice=(int)choice,.style=km_args_get(args,'s'),
        .selected_style=km_args_get(args,'H'),.border_style=km_args_get(args,'S'),.scope=&item->target,.key=item->key,.mouse=item->mouse};
    menu_place(c,item,args,km_menu_cols(menu),km_menu_rows(menu),&start.x,&start.y);
    if(!border_lines(item,args,"menu-border-lines",&start.lines)) { km_menu_free(menu); return KM_FAILED; }
    if(km_args_has(args,'O')) start.flags|=KM_MENU_STAY_OPEN;
    if(!item->mouse.valid && !km_args_has(args,'M')) start.flags|=KM_MENU_NO_MOUSE;
    km_menu_open(menu,c,&start); return KM_DONE;
}

static bool popup_size(KmItem *item, const KmArgs *args, char flag, const char *name, unsigned full, unsigned *size) {
    int64_t n=full/2; char *error=NULL;
    if(km_args_has(args,flag) && !km_args_size(args,flag,1,full,full,&n,&error)) { km_item_error(item,"%s %s",name,error); km_free(error); return false; }
    *size=(unsigned)n; return true;
}
KmResult km_cmd_display_popup(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmClient *c=item->target_client; KmSession *s=item->target.session;
    if(!c || !c->session) return KM_DONE;
    if(km_args_has(args,'C')) { km_overlay_close(c); return KM_DONE; }
    const bool change=km_popup_present(c); if(c->flags&KM_CLIENT_CONTROL || (!change && c->overlay)) return KM_DONE;
    KmPopupStart start={.session=s,.style=km_args_get(args,'s'),.border_style=km_args_get(args,'S'),.item=item};
    if(!change) {
        if(!popup_size(item,args,'h',"height",c->rows,&start.rows) || !popup_size(item,args,'w',"width",c->cols,&start.cols)) return KM_FAILED;
        popup_place(c,item,args,start.cols,start.rows,&start.x,&start.y);
    }
    if(km_args_has(args,'B')) start.lines=KM_BOX_NONE; else if(!border_lines(item,args,"popup-border-lines",&start.lines)) return KM_FAILED;
    /* Without any of these flags a popup that is there keeps what it has. */
    const unsigned exits=km_args_has(args,'E'); const bool given=!change || exits || km_args_has(args,'N') || km_args_has(args,'k');
    start.flags=(exits>1?KM_POPUP_CLOSE_ON_SUCCESS:exits?KM_POPUP_CLOSE_ON_EXIT:0u)|(km_args_has(args,'k')?KM_POPUP_CLOSE_ON_KEY:0u);
    char *title=title_of(item,args); start.title=title; bool opened=false;
    if(change) km_popup_change(c,title,start.style,start.border_style,start.lines,given?(int)start.flags:-1);
    else {
        char *folder=km_args_has(args,'d')?km_expand_target(item,km_args_get(args,'d')):km_strdup(km_client_folder(c,s)); KmEnviron *environ=km_environ_argument(args);
        unsigned count=km_args_count(args); const char **words=km_alloc((count+1)*sizeof(*words));
        for(unsigned i=0;i<count;++i) words[i]=km_args_string(args,i);
        if(!count) words[count++]=km_options_string(s->options,"default-command");
        start.folder=folder; start.environ=environ; start.command=words; start.command_count=count; opened=km_popup_open(c,&start);
        km_free(words); km_environ_free(environ); km_free(folder);
    }
    km_free(title); return opened?KM_WAIT:KM_DONE;
}

KmResult km_cmd_display_panes(KmCommand *command, KmItem *item) { km_mode_open(item->target.pane,&km_panes_mode,item,&item->target,command->args); return KM_DONE; }
KmResult km_cmd_clock_mode(KmCommand *command, KmItem *item) { km_mode_open(item->target.pane,&km_clock_mode,item,&item->target,command->args); return KM_DONE; }
