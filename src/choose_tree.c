/* SPDX-License-Identifier: ISC */
/* What is shown, the texts and formats, and how previews share the space follow window-tree.c in tmux 3.8a:
 *
 * Copyright (c) 2017 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#define _GNU_SOURCE
#include "choose.h"
#include <ctype.h>
#include <string.h>

/* choose-tree: sessions, their windows and the panes in them. */

typedef enum { NOTHING, SESSION, WINDOW, PANE } Type;
typedef struct { Type type; uint32_t session,pane; int index; } Item; /* numbers, because any of it can go away */
typedef struct {
    KmPane *pane; KmTree *tree; char *format,*key_format,*command;
    KmScope from; Type start;                      /* where it was opened, only for comparing; start until the first list is made */
    bool all_of_groups,hide_this,info; unsigned prompt_flags;
    uint64_t shown; int offset;                    /* scrolls the previews of the item with this tag */
    int left,right; unsigned first,end,each;       /* of the previews drawn last, for the mouse */
    const char *entered;
} Data;
static uint64_t tag_of(const void *object) { return (uint64_t)(uintptr_t)object; }

/* All NULL if it is gone. */
static KmScope find(const Item *item) {
    KmScope scope={0}; KmSession *session=NULL;
    for(size_t i=0;i<km_server.sessions.count && !session;++i) {
        KmSession *s=km_server.sessions.items[i]; if(s->id==item->session) session=s;
    }
    if(!session) return scope;
    KmWinlink *place=item->type==SESSION?session->current:km_session_place(session,item->index);
    if(!place) return scope;
    KmPane *pane=place->window->active;
    if(item->type==PANE) {
        pane=km_pane_by_id(item->pane);
        if(!pane || pane->window!=place->window) return scope;
    }
    return (KmScope){.session=session,.winlink=place,.pane=pane};
}

/* ---- The list */
static KmTreeItem *add(Data *d, KmTreeItem *parent, Type type, const KmScope *scope, KmPane *job_pane, uint64_t tag, const char *name, bool open) {
    Item *item=km_alloc(sizeof(*item)); KmFormat *f=km_format_new(scope);
    *item=(Item){.type=type,.session=scope->session->id,.pane=scope->pane?scope->pane->id:0,.index=scope->winlink?scope->winlink->index:-1};
    if(job_pane) km_format_set_kind(f,'P');
    char *text=km_format_expand(f,d->format); km_format_free(f);
    KmTreeItem *added=km_tree_add(d->tree,parent,item,tag,name,text,open); km_free(text);
    if(type!=SESSION) km_tree_item_align(added,1);
    return added;
}
static bool matches(const KmScope *scope, const char *filter) {
    if(!filter) return true;
    char *value=km_format_text(scope,filter); bool yes=km_format_true(value);
    km_free(value); return yes;
}
static bool add_window(Data *d, KmTreeItem *parent, KmWinlink *place, const KmSort *sort, const char *filter) {
    KmScope scope={.session=place->session,.winlink=place}; char *name=km_printf("%d",place->index); bool found=false;
    KmTreeItem *item=add(d,parent,WINDOW,&scope,place->window->active,tag_of(place),name,d->start==NOTHING || d->start==PANE);
    KmList panes=km_sorted_panes(NULL,place->window,sort);
    for(size_t i=0;i<panes.count;++i) {
        scope.pane=panes.items[i];
        if(!matches(&scope,filter)) continue;
        found=true;
        if(d->hide_this && scope.pane==d->pane) continue;
        char *number=km_printf("%d",km_window_pane_index(place->window,scope.pane));
        add(d,item,PANE,&scope,scope.pane,tag_of(scope.pane),number,true); km_free(number);
    }
    km_list_free(&panes); km_free(name);
    if(!found) km_tree_remove(d->tree,item);
    return found;
}
static void add_session(Data *d, KmSession *session, const KmSort *sort, const char *filter) {
    KmScope scope={.session=session}; bool found=false;
    KmTreeItem *item=add(d,NULL,SESSION,&scope,session->current?session->current->window->active:NULL,tag_of(session),session->name,d->start!=SESSION);
    KmList places=km_sorted_places(session,sort);
    for(size_t i=0;i<places.count;++i) if(add_window(d,item,places.items[i],sort,filter)) found=true;
    km_list_free(&places);
    if(!found) km_tree_remove(d->tree,item);
}
static void build(void *data, const KmSort *sort, uint64_t *current, const char *filter) {
    Data *d=data; KmList sessions=km_sorted_sessions(sort);
    bool alive=km_list_index(&km_server.sessions,d->from.session)<km_server.sessions.count;
    const KmGroup *own=alive?d->from.session->group:NULL;
    for(size_t i=0;i<sessions.count;++i) {
        KmSession *s=sessions.items[i];
        /* One session stands for its group: the one we are in, else the first. */
        if(!d->all_of_groups && s->group && s!=(s->group==own?d->from.session:s->group->sessions.items[0])) continue;
        add_session(d,s,sort,filter);
    }
    km_list_free(&sessions);
    if(d->start==SESSION) *current=tag_of(d->from.session);
    else if(d->start==WINDOW || (d->start==PANE && d->from.winlink->window->panes.count==1)) *current=tag_of(d->from.winlink);
    else if(d->start==PANE) *current=tag_of(d->from.pane);
}
static KmKey key_of(void *data, void *value, unsigned line) {
    Data *d=data; const Item *item=value; KmScope scope=find(item);
    if(item->type==SESSION) scope.winlink=NULL;
    if(item->type!=PANE) scope.pane=NULL;
    return km_choose_key(km_format_new(&scope),d->key_format,line);
}
static bool search(void *data, void *value, const char *text, bool ignore_case) {
    const Item *item=value; KmScope scope=find(item); char *command=NULL; const char *in; (void)data;
    if(!scope.session) return false;
    if(item->type==SESSION) in=scope.session->name;
    else if(item->type==WINDOW) in=scope.winlink->window->name;
    else in=command=km_pane_current_command(scope.pane);
    bool found=in && (ignore_case?strcasestr(in,text):strstr(in,text))!=NULL;
    km_free(command); return found;
}
static bool swap(void *a, void *b, const KmSort *sort) {
    const Item *one=a,*two=b;
    if(one->type!=WINDOW || two->type!=WINDOW || one->session!=two->session) return false;
    KmWinlink *x=find(one).winlink,*y=find(two).winlink;
    /* The numbers change places. In another order the lines might not, which would be confusing. */
    if(!x || !y || (sort->order!=KM_SORT_INDEX && km_sort_places_differ(x,y,sort->order))) return false;
    KmSession *session=x->session; KmWindow *was=x->window;
    km_list_remove(&x->window->places,x); km_list_remove(&y->window->places,y);
    x->window=y->window; y->window=was;
    km_list_add(&x->window->places,x); km_list_add(&y->window->places,y);
    if(session->current==x) km_session_select(session,y); else if(session->current==y) km_session_select(session,x);
    km_group_synchronise(session);
    for(size_t i=0;session->group && i<session->group->sessions.count;++i) km_session_redraw(session->group->sessions.items[i]);
    km_session_redraw(session); km_windows_fit();
    return true;
}

/* ---- Previews */
enum { LEAST_WIDTH=24, ARROW_WIDTH=3 };
static void draw_label(KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows, const KmCell *border, const KmCell *style, const char *text) {
    if(cols<5 || rows<3) return;
    unsigned width=km_styled_width(text); char *cut=NULL;
    if(width>cols-4) { cut=km_styled_trim_left(text,cols-4); text=cut; width=km_styled_width(cut); }
    if(width) {
        unsigned at=(cols-width+1)/2,middle=(rows+1)/2;
        km_tree_box(s,x+at-2,y+middle-1,width+4,3,border); km_screen_clear(s,x+at-1,y+middle,width+2,1,border->bg);
        km_tree_styled(s,x+at,y+middle,width,style,text,false);
    }
    km_free(cut);
}
static void draw_one(KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows, const KmScope *scope, KmPane *pane, KmOptions *options, KmCell *border) {
    KmFormat *f=km_format_new(scope); km_format_set_kind(f,scope->pane?'P':'W');
    KmCell style=km_tree_style(options,"tree-mode-preview-style",f);
    *border=km_tree_style(options,"tree-mode-border-style",f); style.bg=border->bg;
    km_tree_preview(s,x,y,cols,rows,pane->screen);
    char *label=km_format_expand(f,km_options_string(options,"tree-mode-preview-format"));
    if(*label) draw_label(s,x,y,cols,rows,border,&style,label);
    km_free(label); km_format_free(f);
}
/* Windows of a session or panes of a window side by side: as many as fit, around the current one. */
static void draw_row(Data *d, KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows, const KmList *items, bool panes, const KmScope *scope, unsigned current) {
    unsigned total=(unsigned)items->count;
    if(!total) return;
    unsigned visible=cols/total<LEAST_WIDTH?cols/LEAST_WIDTH:total;
    if(!visible) visible=1;
    int first=current<visible?0:current>=total-visible?(int)(total-visible):(int)(current-visible/2),end=first+(int)visible;
    if(d->offset<-first) d->offset=-first;
    if(d->offset>(int)total-end) d->offset=(int)total-end;
    first+=d->offset; end+=d->offset;
    bool left=first!=0,right=end!=(int)total; unsigned arrows=(unsigned)(left+right)*ARROW_WIDTH;
    if(cols<=arrows) { left=right=false; arrows=0; }
    unsigned each=(cols-arrows)/visible,rest=cols-arrows-visible*each;
    if(!each) return;
    KmCell border=km_tree_style(d->pane->window->options,"tree-mode-border-style",NULL);
    d->left=d->right=-1;
    if(left) {
        d->left=(int)x+2; km_tree_line_down(s,x+2,y,rows,&border);
        km_screen_move(s,(int)x,(int)(y+rows/2)); km_screen_put_text(s,&border,"<",0);
    }
    if(right) {
        d->right=(int)(x+cols)-3; km_tree_line_down(s,x+cols-3,y,rows,&border);
        km_screen_move(s,(int)(x+cols)-1,(int)(y+rows/2)); km_screen_put_text(s,&border,">",0);
    }
    d->first=(unsigned)first; d->end=(unsigned)end; d->each=each;
    unsigned at=x+(left?ARROW_WIDTH:0);
    for(int i=first;i<end;++i,at+=each) {
        KmScope one=*scope; KmPane *pane; KmOptions *options; unsigned width=i==end-1?each+rest:each-1;
        if(panes) { one.pane=pane=items->items[i]; options=pane->options; }
        else { one.winlink=items->items[i]; one.pane=NULL; pane=one.winlink->window->active; options=one.winlink->window->options; }
        draw_one(s,at,y,width,rows,&one,pane,options,&border);
        if(i!=end-1) km_tree_line_down(s,at+width,y,rows,&border);
    }
}

#define FLAG(label,name) "#{?" name ",#[fg=themegreen],#[fg=themelightgrey]}" label "#[default]"
#define GREY(text) "#[fg=themelightgrey](" text ")#[default]"
#define TIME(name) "#{t:" name "} " GREY("#{t/r:" name "}")
static const char *const pane_info[]={
    KM_CHOOSE_INFO("Pane         ","#{pane_index} " GREY("#{pane_id}")),
    KM_CHOOSE_INFO("Title        ","#{pane_title}"),
    KM_CHOOSE_INFO("Command      ","#{pane_current_command} " GREY("PID #{pane_pid}")),
    KM_CHOOSE_INFO("Path         ","#{pane_current_path}"),
    KM_CHOOSE_INFO("TTY          ","#{pane_tty}"),
    KM_CHOOSE_INFO("Position     ","#{pane_x},#{pane_y} #{pane_width}x#{pane_height}"),
    KM_CHOOSE_INFO("Mode         ","#{?pane_in_mode,#{pane_mode},none}"),
    KM_CHOOSE_INFO("Flags        ",FLAG("active","pane_active") " " FLAG("zoomed","window_zoomed_flag") " " FLAG("marked","pane_marked") " "
                   FLAG("sync","pane_synchronized") " " FLAG("dead","pane_dead") " " FLAG("piped","pane_pipe")),NULL};
static const char *const window_info[]={
    KM_CHOOSE_INFO("Window       ","#{window_index}: #{window_name} " GREY("#{window_id}")),
    KM_CHOOSE_INFO("Size         ","#{window_width}x#{window_height}"),
    KM_CHOOSE_INFO("Panes        ","#{window_panes}"),
    KM_CHOOSE_INFO("Activity Time",TIME("window_activity")),
    KM_CHOOSE_INFO("Sessions     ","#{s/,/ /:window_linked_sessions_list}"),
    KM_CHOOSE_INFO("Flags        ",FLAG("active","window_active") " " FLAG("last","window_last_flag") " " FLAG("bell","window_bell_flag") " "
                   FLAG("activity","window_activity_flag") " " FLAG("silence","window_silence_flag") " " FLAG("zoomed","window_zoomed_flag") " "
                   FLAG("marked","window_marked_flag")),NULL};
static const char *const session_info[]={
    KM_CHOOSE_INFO("Session      ","#{session_name} " GREY("#{session_id}")),
    KM_CHOOSE_INFO("Created Time ",TIME("session_created")),
    KM_CHOOSE_INFO("Activity Time",TIME("session_activity")),
    KM_CHOOSE_INFO("Attached Time","#{?#{t:session_last_attached}," TIME("session_last_attached") ",never}"),
    KM_CHOOSE_INFO("Clients      ","#{s/,/ /:session_attached_list}"),
    KM_CHOOSE_INFO("Windows      ","#{session_windows}"),
    KM_CHOOSE_INFO("Path         ","#{session_path}"),
    KM_CHOOSE_INFO("Group        ","#{?session_grouped,#{session_group} (#{session_group_size}),none}"),
    KM_CHOOSE_INFO("Flags        ",FLAG("attached","session_attached") " " FLAG("grouped","session_grouped") " " FLAG("marked","session_marked") " "
                   FLAG("bell","session_bell_flag") " " FLAG("activity","session_activity_flag") " " FLAG("silence","session_silence_flag")),NULL};
static void draw_info(Data *d, KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows, Type type, const KmScope *scope) {
    const char *const *const parts[]={session_info,window_info,pane_info}; KmFormat *f=km_format_new(scope); unsigned at=0;
    KmCell border=km_tree_style(d->pane->window->options,"tree-mode-border-style",NULL);
    for(int part=(int)type-SESSION;part>=0 && at<rows;--part) {
        for(const char *const *line=parts[part];*line && at<rows;++line,++at) {
            char *text=km_format_expand(f,*line); km_tree_styled(s,x,y+at,cols,NULL,text,false); km_free(text);
        }
        if(!part || at==rows) continue;
        km_tree_line_across(s,x,y+at,cols,&border);
        if(cols>KM_CHOOSE_INFO_COLUMN) {
            KmCell cross=border; cross.attr|=KM_ATTR_CHARSET; cross.text[0]='n';
            km_screen_move(s,(int)(x+KM_CHOOSE_INFO_COLUMN),(int)(y+at)); km_screen_put_cell(s,&cross);
        }
        ++at;
    }
    if(cols>KM_CHOOSE_INFO_COLUMN && at<rows) km_tree_line_down(s,x+KM_CHOOSE_INFO_COLUMN,y+at,rows-at,&border);
    km_format_free(f);
}
static void draw(void *data, void *value, KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows) {
    Data *d=data; const Item *item=value; KmScope scope=find(item); unsigned current=0;
    if(!scope.pane) return;
    if(d->info) { draw_info(d,s,x,y,cols,rows,item->type,&scope); return; }
    if(item->type==PANE) { if(!d->hide_this || scope.pane!=d->pane) km_tree_preview(s,x,y,cols,rows,scope.pane->screen); return; }
    if(item->type==SESSION) {
        draw_row(d,s,x,y,cols,rows,&scope.session->places,false,&scope,(unsigned)km_list_index(&scope.session->places,scope.session->current)); return;
    }
    const KmWindow *window=scope.winlink->window; KmList panes={0};
    for(size_t i=0;i<window->panes.count;++i) if(!d->hide_this || window->panes.items[i]!=d->pane) km_list_add(&panes,window->panes.items[i]);
    current=(unsigned)km_list_index(&panes,window->active);
    draw_row(d,s,x,y,cols,rows,&panes,true,&scope,current); km_list_free(&panes);
}

/* ---- What to do with an item */
/* The target for commands; NULL if it is gone. */
static char *target_of(const Item *item, KmScope *scope) {
    *scope=find(item);
    if(!scope->session) return NULL;
    if(item->type==SESSION) return km_printf("=%s:",scope->session->name);
    if(item->type==WINDOW) return km_printf("=%s:%d.",scope->session->name,scope->winlink->index);
    return km_printf("=%s:%d.%%%u",scope->session->name,scope->winlink->index,scope->pane->id);
}
/* After the commands or whatever the end of the panes has queued. */
static KmResult show_again(KmItem *item, void *data) {
    KmTree *t=km_tree_find((uint32_t)(uintptr_t)data); (void)item;
    if(t) { km_tree_build(t); km_tree_draw(t); }
    return KM_DONE;
}
static void run_for(void *data, void *value, KmClient *c, KmKey key) {
    Data *d=data; KmScope scope; char *name=target_of(value,&scope); (void)key;
    if(name) km_choice_run(c,&scope,d->entered,name);
    km_free(name);
}
static bool command_entered(void *data, KmClient *c, const char *text, KmPromptKey how) {
    Data *d=data; (void)how;
    if(!text || !*text) return true;
    d->entered=text; km_tree_each_tagged(d->tree,run_for,c,KM_KEY_NONE,true); d->entered=NULL;
    km_queue_append_callback(c,"choose-tree",show_again,(void *)(uintptr_t)km_tree_id(d->tree));
    return true;
}
static void kill(void *data, void *value, KmClient *c, KmKey key) {
    const Item *item=value; KmScope scope=find(item); (void)data; (void)c; (void)key;
    if(!scope.session) return;
    if(item->type==SESSION) km_session_end(scope.session);
    else if(item->type==WINDOW) { km_window_close(scope.winlink->window); km_windows_fit(); }
    else { km_window_remove_pane(scope.pane->window,scope.pane); km_windows_fit(); }
}
static bool said_yes(const char *text) { return text && tolower((unsigned char)*text)=='y' && !text[1]; }
static bool kill_entered(Data *d, KmClient *c, const char *text, bool tagged) {
    uint32_t id=km_tree_id(d->tree);
    if(!said_yes(text)) return true;
    if(tagged) km_tree_each_tagged(d->tree,kill,c,KM_KEY_NONE,true);
    else { void *item=km_tree_current(d->tree); if(item) kill(d,item,c,KM_KEY_NONE); }
    km_queue_append_callback(c,"choose-tree",show_again,(void *)(uintptr_t)id);
    return true;
}
static bool kill_current(void *data, KmClient *c, const char *text, KmPromptKey how) { (void)how; return kill_entered(data,c,text,false); }
static bool kill_tagged(void *data, KmClient *c, const char *text, KmPromptKey how) { (void)how; return kill_entered(data,c,text,true); }
static void ask(Data *d, KmClient *c, char *question, unsigned flags, KmPromptInput *entered) {
    km_tree_prompt(d->tree,c,question,"",KM_PROMPT_COMMAND,KM_PROMPT_NO_FORMAT|flags,entered,NULL,NULL); km_free(question);
}
static void ask_kill(Data *d, KmClient *c, const Item *item) {
    KmScope scope=find(item);
    if(!scope.session) return;
    ask(d,c,item->type==SESSION?km_printf("Kill session %s? ",scope.session->name):
            item->type==WINDOW?km_printf("Kill window %d? ",scope.winlink->index):
            km_printf("Kill pane %d? ",km_window_pane_index(scope.pane->window,scope.pane)),KM_PROMPT_SINGLE|d->prompt_flags,kill_current);
}

/* ---- Keys */
/* A click on the previews: on an arrow, or on the window or pane to choose. */
static KmKey click(Data *d, unsigned x) {
    const Item *item=km_tree_current(d->tree);
    if(d->left!=-1 && x<=(unsigned)d->left) return '<';
    if(d->right!=-1 && x>=(unsigned)d->right) return '>';
    if(d->left!=-1) x-=(unsigned)d->left; else if(x) --x;
    if(!d->end || !d->each) x=0; else x/=d->each;
    if(d->end && d->first+x>=d->end) x=d->end-1; /* tmux adds the first one again below, so this may be past the last */
    KmScope scope=find(item);
    if(item->type==PANE || !scope.session) return KM_KEY_NONE;
    const KmList *list=item->type==SESSION?&scope.session->places:&scope.winlink->window->panes; unsigned at=d->first+x;
    km_tree_open_current(d->tree);
    if(at<list->count) km_tree_go(d->tree,tag_of(list->items[at]));
    return '\r';
}
static bool act(void *data, KmClient *c, KmKey key, const KmMouse *m, unsigned x, bool finished) {
    Data *d=data; KmScope scope; char *name; const Item *item;
    if(!km_tree_current(d->tree)) return finished;
    if(km_tree_current_tag(d->tree)!=d->shown) d->offset=0;
    if(km_key_is_mouse(key) && m) key=key==KM_KEY_MOUSE_CODE(KM_MOUSE_DOWN,KM_AT_PANE,1)?click(d,x):KM_KEY_NONE;
    if(km_tree_current_tag(d->tree)!=d->shown) d->offset=0;
    d->shown=km_tree_current_tag(d->tree); item=km_tree_current(d->tree);
    switch(key) {
    case '<': --d->offset; break;
    case '>': ++d->offset; break;
    case 'H':
        km_tree_open(d->tree,tag_of(d->from.session)); km_tree_open(d->tree,tag_of(d->from.winlink));
        if(!km_tree_go(d->tree,tag_of(d->pane))) km_tree_go(d->tree,tag_of(d->from.winlink));
        break;
    case 'm': scope=find(item); km_server.marked=scope.pane; km_server.marked_place=scope.winlink; km_tree_build(d->tree); break;
    case 'M': km_server.marked=NULL; km_server.marked_place=NULL; km_tree_build(d->tree); break;
    case 'i': d->info=!d->info; km_tree_view_name(d->tree,d->info?"info":"preview"); break;
    case 'x': ask_kill(d,c,item); break;
    case 'X':
        if(km_tree_tagged(d->tree)) ask(d,c,km_printf("Kill %u tagged? ",km_tree_tagged(d->tree)),KM_PROMPT_SINGLE|d->prompt_flags,kill_tagged);
        break;
    case ':':
        ask(d,c,km_tree_tagged(d->tree)?km_printf("(%u tagged) ",km_tree_tagged(d->tree)):km_strdup("(current) "),0,command_entered); break;
    case '\r':
        name=target_of(item,&scope); if(name) km_choice_run(c,NULL,d->command,name);
        km_free(name); return true;
    }
    return finished;
}

static const char *const help[]={
    KM_CHOOSE_HELP("      Enter","Choose selected item"),KM_CHOOSE_HELP("       S-Up","Swap current and previous window"),
    KM_CHOOSE_HELP("     S-Down","Swap current and next window"),KM_CHOOSE_HELP("          x","Kill selected item"),
    KM_CHOOSE_HELP("          X","Kill tagged items"),KM_CHOOSE_HELP("          <","Scroll previews left"),
    KM_CHOOSE_HELP("          >","Scroll previews right"),KM_CHOOSE_HELP("          m","Set the marked pane"),
    KM_CHOOSE_HELP("          M","Clear the marked pane"),KM_CHOOSE_HELP("          i","Toggle session, window and pane information"),
    KM_CHOOSE_HELP("          :","Run a command for each tagged item"),KM_CHOOSE_HELP("          f","Enter a format"),
    KM_CHOOSE_HELP("          H","Jump to the starting pane"),NULL};
/* C-t is written as tmux has it. There as here it is not the key that tags all. */
static const KmTreeMenu menu[]={{"Select",'\r'},{"Expand",KM_KEY_RIGHT},{"Mark",'m'},{"",0},{"Tag",'t'},{"Tag All",20},{"Tag None",'T'},{"",0},
    {"Kill",'x'},{"Kill Tagged",'X'},{"",0},{"Cancel",'q'},{NULL,0}};
static void free_data(void *data) { Data *d=data; km_free(d->format); km_free(d->key_format); km_free(d->command); km_free(d); }
static const KmSortOrder orders[]={KM_SORT_INDEX,KM_SORT_NAME,KM_SORT_ACTIVITY,KM_SORT_Z,KM_SORT_NONE};
static const KmTreeKind kind={.build=build,.free_item=km_free,.free_data=free_data,.draw=draw,.search=search,.key_of=key_of,.swap=swap,.act=act,
    .orders=orders,.help=help,.help_width=51,.item_word="item",.menu=menu};
static bool open(KmPane *p, KmItem *item, const KmScope *target, KmArgs *args) {
    Data *d=km_alloc(sizeof(*d)); (void)item;
    *d=(Data){.pane=p,.from=*target,.start=km_args_has(args,'s')?SESSION:km_args_has(args,'w')?WINDOW:PANE,
        .format=km_choose_text(args,'F',km_choose_tree_mode.default_format),.key_format=km_choose_text(args,'K',KM_CHOOSE_KEYS),
        .command=km_strdup(km_args_count(args)?km_args_string(args,0):"switch-client -Zt '%%'"),
        .all_of_groups=km_args_has(args,'G')!=0,.hide_this=km_args_has(args,'h')!=0,.prompt_flags=km_args_has(args,'y')?KM_PROMPT_ACCEPT:0};
    d->tree=km_tree_new(p,&kind,d,args); km_tree_view_name(d->tree,"preview");
    km_tree_start(d->tree,args); d->start=NOTHING; d->shown=km_tree_current_tag(d->tree);
    return true;
}
const KmMode km_choose_tree_mode={.name="tree-mode",.open=open,.close=km_tree_close,.resize=km_tree_resize,.key=km_tree_key,.update=km_tree_update,
    .default_format="#{?pane_format,#{?pane_marked,#[fg=thememagenta],}#{?pane_floating_flag,#[underscore],}"
        "#{pane_current_command}#[fg=themelightgrey]#{pane_flags}#{?#{&&:#{pane_title},#{!=:#{pane_title},#{host_short}}},: \"#{pane_title}\",}"
        ",window_format,#{?window_marked_flag,#[fg=thememagenta],}#{window_name}#[fg=themelightgrey]#{window_flags}"
        "#{?#{&&:#{==:#{window_panes},1},#{&&:#{pane_title},#{!=:#{pane_title},#{host_short}}}},: \"#{pane_title}\",}"
        ",#[fg=themelightgrey]#{session_windows} windows#{?session_grouped, (group #{session_group}: #{session_group_list}),}"
        "#{?session_attached, (attached),}}"};
