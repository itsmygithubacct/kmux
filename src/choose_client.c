/* SPDX-License-Identifier: ISC */
/* What is shown and the texts and formats follow window-client.c in tmux 3.8a:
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
#include "choose.h"
#include <string.h>

/* choose-client: the attached clients. */

typedef struct { KmClient *client; char *ttyname; } Item;
typedef struct { KmPane *pane; KmTree *tree; char *format,*key_format,*command; bool hide_this,info; } Data;

static bool attached(const KmClient *c) { return c->session && c->session->current && !(c->flags&(KM_CLIENT_DEAD|KM_CLIENT_SUSPENDED|KM_CLIENT_EXITING)); }
static void free_item(void *value) { Item *item=value; km_client_unref(item->client); km_free(item->ttyname); km_free(item); }
static void build(void *data, const KmSort *sort, uint64_t *current, const char *filter) {
    Data *d=data; KmList clients=km_sorted_clients(sort); (void)current;
    for(size_t i=0;i<clients.count;++i) {
        KmClient *c=clients.items[i]; KmScope scope={.client=c};
        char *value=filter?km_format_text(&scope,filter):NULL; bool wanted=!filter || km_format_true(value);
        km_free(value); if(!wanted) continue;
        Item *item=km_alloc(sizeof(*item)); *item=(Item){km_client_ref(c),km_strdup(c->ttyname?c->ttyname:"")};
        char *text=km_format_text(&scope,d->format);
        km_tree_add(d->tree,NULL,item,(uint64_t)(uintptr_t)c,c->name?c->name:"",text,true); km_free(text);
    }
    km_list_free(&clients);
}
static KmKey key_of(void *data, void *value, unsigned line) {
    const Data *d=data; const Item *item=value; KmScope scope={.client=item->client};
    return km_choose_key(km_format_new(&scope),d->key_format,line);
}

/* ---- Previews */
#define FEATURE(name) "#{?#{I/f:" name "},#[fg=themegreen],#[fg=themelightgrey]}#{p/15:#{l:" name "}}#[default]"
#define FOUR(a,b,c,d) FEATURE(a) " " FEATURE(b) " " FEATURE(c) " " FEATURE(d)
#define MORE(text) "              #[#{E:tree-mode-border-style},acs]x#[default] " text
#define TIME(name) "#{t:" name "} #[fg=themelightgrey](#{t/r:" name "})#[default]"
/* An option that needs something from the terminal: red if it is on without that. */
#define NEEDS(name,has,on,value,missing) KM_CHOOSE_INFO(name,"#{?" on ",#{?" has ",,#[fg=themered]}" value ",#[fg=themelightgrey]off} " \
    "#{?" has ",,#[align=right]unavailable: " missing "}")
#define NO_MS "[Ms] #{?clipboard_invalid,invalid,missing}"
static const char *const info[]={
    KM_CHOOSE_INFO("Client Name  ","#{client_name} #[fg=themelightgrey]#[fg=themelightgrey](PID #{client_pid})#[default]"),
    KM_CHOOSE_INFO("Session      ","#{session_name}"),
    KM_CHOOSE_INFO("Attach Time  ",TIME("client_created")),
    KM_CHOOSE_INFO("Activity Time",TIME("client_activity")),
    KM_CHOOSE_INFO("Terminal Type","#{?client_termtype,#{client_termtype},Unknown}"),
    KM_CHOOSE_INFO("TERM         ","#{client_termname}"),
    KM_CHOOSE_INFO("Size         ","#{client_width}x#{client_height} #[fg=themelightgrey](cell #{client_cell_width}x#{client_cell_height})#[default]"),
    KM_CHOOSE_INFO("Bytes Written","#{client_written} #[fg=themelightgrey](#{client_discarded} discarded)#[default]"),
    KM_CHOOSE_INFO("Features     ",FOUR("256","RGB","bpaste","ccolour")),
    MORE(FOUR("clipboard","cstyle","extkeys","focus")),
    MORE(FOUR("hyperlinks","ignorefkeys","margins","mouse")),
    MORE(FOUR("osc7","overline","progressbar","rectfill")),
    MORE(FOUR("sixel","strikethrough","sync","title")),
    MORE(FEATURE("usstyle") " " FEATURE("utf8")),
    "#[#{E:tree-mode-border-style},acs]qqqqqqqqqqqqqqn#{R:q,#{window_width}}#[default]",
    KM_CHOOSE_INFO("prefix       ","#{prefix}"),
    NEEDS("mouse        ","#{I/c:kmous}","mouse","on","[kmous] missing"),
    NEEDS("set-clipboard","#{I/c:Ms}","#{!=:#{set-clipboard},off}","#{set-clipboard}",NO_MS),
    NEEDS("get-clipboard","#{I/c:Ms}","#{!=:#{get-clipboard},off}","#{get-clipboard}",NO_MS),
    NEEDS("focus-events ","#{I/f:focus}","focus-events","on","[Enfcs] or [Dcfcs] missing"),
    NEEDS("extended-keys","#{I/f:extkeys}","#{!=:#{extended-keys},off}","#{extended-keys}","[Eneks] or [Dseks] missing"),
    KM_CHOOSE_INFO("set-titles   ","#{?set-titles,on,#[fg=themelightgrey]off}"),
    KM_CHOOSE_INFO("escape-time  ","#{escape-time} ms")};
static void draw_info(KmClient *c, KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows, const KmCell *border) {
    KmScope scope=km_scope(c,NULL,NULL,NULL); KmFormat *f=km_format_new(&scope); unsigned at=0;
    km_format_add(f,"clipboard_invalid",c->tty && km_tty_flags(c->tty)&KM_TTY_BAD_CLIPBOARD?"1":"0");
    for(;at<KM_COUNT(info) && at<rows;++at) { char *text=km_format_expand(f,info[at]); km_tree_styled(s,x,y+at,cols,NULL,text,false); km_free(text); }
    if(cols>KM_CHOOSE_INFO_COLUMN && at<rows) km_tree_line_down(s,x+KM_CHOOSE_INFO_COLUMN,y+at,rows-at,border);
    km_format_free(f);
}
static void draw(void *data, void *value, KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows) {
    const Data *d=data; KmClient *c=((Item *)value)->client;
    if(!attached(c)) return;
    KmWindow *w=c->session->current->window; KmPane *p=w->active; KmCell border=km_tree_style(w->options,"tree-mode-border-style",NULL);
    if(d->info) { draw_info(c,s,x,y,cols,rows,&border); return; }
    if(d->hide_this && p==d->pane) p=w->last.count?w->last.items[0]:NULL;
    unsigned lines=km_client_status_lines(c); if(lines>=rows) lines=0;
    bool top=lines && !km_status_row(c);
    if(p && rows>2+lines) km_tree_preview(s,x,y+(top?lines:0),cols,rows-2-lines,p->screen);
    /* With the status line at the top, tmux always puts this line in the third row. */
    km_tree_line_across(s,x,top?y+2:y+rows-1-lines,cols,&border);
    for(unsigned i=0;i<lines && i<KM_COUNT(c->status);++i)
        if(c->status[i]) km_tree_copy(s,x,(top?y:y+rows-lines)+i,cols,1,c->status[i],0,km_grid_history(c->status[i]->grid));
}

/* ---- Keys */
static void leave(void *data, void *value, KmClient *c, KmKey key) {
    const Data *d=data; KmClient *gone=((Item *)value)->client; (void)c;
    if(value==km_tree_current(d->tree)) km_tree_down(d->tree);
    if(!attached(gone)) return;
    if(key=='z' || key=='Z') km_client_suspend(gone); else km_client_detach(gone,key=='x' || key=='X',NULL);
}
static bool none_left(void) { for(size_t i=0;i<km_server.clients.count;++i) if(attached(km_server.clients.items[i])) return false; return true; }
static bool act(void *data, KmClient *c, KmKey key, const KmMouse *m, unsigned x, bool finished) {
    Data *d=data; Item *item=km_tree_current(d->tree); (void)m; (void)x;
    switch(key) {
    case 'd': case 'x': case 'z': if(item) leave(d,item,c,key); km_tree_build(d->tree); break;
    case 'D': case 'X': case 'Z': km_tree_each_tagged(d->tree,leave,c,key,false); km_tree_build(d->tree); break;
    case 'i': d->info=!d->info; km_tree_view_name(d->tree,d->info?"info":"preview"); km_tree_build(d->tree); break;
    case '\r': if(item) km_choice_run(c,NULL,d->command,item->ttyname); return true;
    }
    return finished || none_left();
}

static const char *const help[]={
    KM_CHOOSE_HELP("          i","Toggle info view"),KM_CHOOSE_HELP("      Enter","Choose selected %1"),
    KM_CHOOSE_HELP("          d","Detach selected %1"),KM_CHOOSE_HELP("          D","Detach tagged %1s"),
    KM_CHOOSE_HELP("          x","Detach selected %1"),KM_CHOOSE_HELP("          X","Detach tagged %1s"),
    KM_CHOOSE_HELP("          z","Suspend selected %1"),KM_CHOOSE_HELP("          Z","Suspend tagged %1s"),
    KM_CHOOSE_HELP("          f","Enter a filter"),NULL};
static const KmTreeMenu menu[]={{"Detach",'d'},{"Detach Tagged",'D'},{"",0},{"Tag",'t'},{"Tag All",20},{"Tag None",'T'},{"",0},{"Cancel",'q'},{NULL,0}};
static void free_data(void *data) { Data *d=data; km_free(d->format); km_free(d->key_format); km_free(d->command); km_free(d); }
static const KmSortOrder orders[]={KM_SORT_NAME,KM_SORT_SIZE,KM_SORT_CREATION,KM_SORT_ACTIVITY,KM_SORT_NONE};
static const KmTreeKind kind={.build=build,.free_item=free_item,.free_data=free_data,.draw=draw,.key_of=key_of,.act=act,.orders=orders,
    .help=help,.item_word="client",.menu=menu};
static bool open(KmPane *p, KmItem *item, const KmScope *target, KmArgs *args) {
    Data *d=km_alloc(sizeof(*d)); (void)item; (void)target;
    *d=(Data){.pane=p,.format=km_choose_text(args,'F',km_choose_client_mode.default_format),.key_format=km_choose_text(args,'K',KM_CHOOSE_KEYS),
        .command=km_strdup(km_args_count(args)?km_args_string(args,0):"detach-client -t '%%'"),
        .hide_this=km_args_has(args,'h')!=0,.info=km_args_has(args,'i')!=0};
    d->tree=km_tree_new(p,&kind,d,args); km_tree_view_name(d->tree,d->info?"info":"preview");
    km_tree_start(d->tree,args); return true;
}
const KmMode km_choose_client_mode={.name="client-mode",.open=open,.close=km_tree_close,.resize=km_tree_resize,.key=km_tree_key,.update=km_tree_update,
    .default_format="#[fg=themelightgrey]#{t/p:client_activity}: session #[default]#{session_name}"};
