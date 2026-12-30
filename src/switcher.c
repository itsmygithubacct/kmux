/* SPDX-License-Identifier: ISC */
/* The keys, the texts and the formats follow window-switch.c in tmux 3.8a:
 *
 * Copyright (c) 2026 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "fuzzy.h"
#include "variables.h"
#include <stdlib.h>
#include <string.h>

/* switch-mode: sessions, or all windows, that match what is typed on the last line. */

typedef struct { uint32_t session; int index; char *text; bool *match; unsigned score,order; } Item; /* index -1: the session */
typedef struct {
    KmPane *pane; KmScreen *screen; char *format,*command,*filter; bool windows,zoomed;
    KmPrompt *prompt; Item *items; size_t count; unsigned shown,capacity; /* the first ones match, best first */
    unsigned current,offset;
} Data;

static void free_items(Data *d) {
    for(size_t i=0;i<d->count;++i) { km_free(d->items[i].text); km_free(d->items[i].match); }
    d->count=0; d->shown=0;
}
static void add(Data *d, const KmScope *scope) {
    if(d->count==d->capacity) { d->capacity=d->capacity?d->capacity*2:32; d->items=km_realloc(d->items,d->capacity,sizeof(*d->items)); }
    d->items[d->count]=(Item){.session=scope->session->id,.index=scope->winlink?scope->winlink->index:-1,.text=km_format_text(scope,d->format),
                              .order=(unsigned)d->count};
    ++d->count;
}
/* Those that match, then the better match, then as they were. */
static int compare(const void *x, const void *y) {
    const Item *a=x,*b=y;
    if(!a->match!=!b->match) return a->match?-1:1;
    if(a->score!=b->score) return a->score>b->score?-1:1;
    return a->order<b->order?-1:a->order>b->order;
}
static void build(Data *d) {
    KmSort sort={.order=KM_SORT_NAME}; KmList list=d->windows?km_sorted_places(NULL,&sort):km_sorted_sessions(&sort);
    free_items(d);
    for(size_t i=0;i<list.count;++i) {
        KmWinlink *place=d->windows?list.items[i]:NULL;
        add(d,&(KmScope){.session=place?place->session:list.items[i],.winlink=place});
    }
    km_list_free(&list); d->shown=(unsigned)d->count;
    if(!*d->filter || !d->count) return;
    d->shown=0;
    for(size_t i=0;i<d->count;++i) {
        Item *item=&d->items[i]; item->match=km_fuzzy_match(d->filter,item->text,d->screen->cols,&item->score);
        if(item->match) ++d->shown; else item->score=0;
    }
    qsort(d->items,d->count,sizeof(*d->items),compare);
}
static unsigned rows_of(const Data *d) { return d->screen->rows>1?d->screen->rows-1:0; }
static void go(Data *d, unsigned to) {
    unsigned rows=rows_of(d);
    if(!d->shown) { d->current=d->offset=0; return; }
    d->current=to<d->shown?to:d->shown-1;
    if(d->current<d->offset) d->offset=d->current; else if(rows && d->current>=d->offset+rows) d->offset=d->current-rows+1;
}
static void draw(Data *d) {
    KmScreen *s=d->screen; KmOptions *options=d->pane->options; unsigned top=km_grid_history(s->grid);
    KmCell match=km_tree_style(options,"switch-mode-match-style",NULL),chosen=km_tree_style(options,"mode-style",NULL);
    km_screen_clear(s,0,0,s->cols,s->rows,KM_COLOUR_DEFAULT); km_pane_redraw(d->pane);
    if(s->rows<=1) return;
    for(unsigned y=0;y<rows_of(d) && d->offset+y<d->shown;++y) {
        const Item *item=&d->items[d->offset+y]; bool here=d->offset+y==d->current;
        if(here) km_screen_clear(s,0,y,s->cols,1,chosen.bg);
        km_tree_styled(s,0,y,s->cols,here?&chosen:NULL,item->text,false);
        for(unsigned x=0;item->match && x<s->cols;++x) {
            if(!item->match[x]) continue;
            KmCell cell; km_grid_get(s->grid,x,top+y,&cell); if(cell.flags&KM_CELL_PADDING) continue;
            cell.attr=match.attr; cell.fg=match.fg; cell.bg=match.bg;
            km_screen_move(s,(int)x,(int)y); km_screen_put_cell(s,&cell);
        }
    }
    if(d->prompt) { s->mode|=KM_MODE_CURSOR; km_prompt_draw(d->prompt,s,0,s->cols,s->rows-1); }
}
static bool typed(void *data, KmClient *c, const char *text, KmPromptKey how) {
    Data *d=data; (void)c;
    if(how!=KM_PROMPT_USED) return false;
    char *filter=km_strdup(text && *text?text+1:""); km_free(d->filter); d->filter=filter; /* after the = */
    build(d); d->current=d->offset=0; return false;
}

/* False if there is nothing to go to. */
static bool choose(Data *d, KmClient *c) {
    if(!d->shown) return false;
    const Item *item=&d->items[d->current]; KmScope scope={0}; char *target=NULL;
    for(size_t i=0;i<km_server.sessions.count;++i) { KmSession *s=km_server.sessions.items[i]; if(s->id==item->session) scope.session=s; }
    if(!scope.session) return false;
    if(item->index<0) { scope.winlink=scope.session->current; target=km_printf("=%s:",scope.session->name); }
    else if((scope.winlink=km_session_place(scope.session,item->index))) target=km_printf("=%s:%d.",scope.session->name,scope.winlink->index);
    if(!target) return false;
    scope.pane=scope.winlink?scope.winlink->window->active:NULL;
    km_choice_run(c,&scope,d->command,target); km_free(target); return true;
}
#define PANE_MOUSE(what,button) KM_KEY_MOUSE_CODE(what,KM_AT_PANE,button)
#define CTRL(c) (KM_KEY_CTRL|(c))
static void mouse(KmPane *p, Data *d, KmClient *c, KmKey key, const KmMouse *m) {
    unsigned x,y; bool twice=key==PANE_MOUSE(KM_MOUSE_DOUBLE_CLICK,1);
    if(!m || !km_mouse_position(p,m,false,&x,&y)) return;
    if(d->prompt && y==d->screen->rows-1 && !m->release && !(m->button&(3|32|64|128))) { km_prompt_mouse(d->prompt,c,x,0,d->screen->cols); draw(d); return; }
    if(key==PANE_MOUSE(KM_MOUSE_WHEEL_UP,0)) { if(d->current) go(d,d->current-1); }
    else if(key==PANE_MOUSE(KM_MOUSE_WHEEL_DOWN,0)) go(d,d->current+1);
    else if(twice || key==PANE_MOUSE(KM_MOUSE_DOWN,1)) {
        if(y>=rows_of(d) || d->offset+y>=d->shown) return;
        go(d,d->offset+y);
        if(twice) { if(choose(d,c)) km_mode_close(p); return; }
    } else return;
    draw(d);
}
static void key_pressed(KmPane *p, KmClient *c, KmKey key, const KmMouse *m) {
    Data *d=p->mode_data; unsigned rows=rows_of(d);
    if(km_key_is_mouse(key)) { mouse(p,d,c,key,m); return; }
    if(key==CTRL('p') || key==CTRL('k')) key=KM_KEY_UP; else if(key==CTRL('n') || key==CTRL('j')) key=KM_KEY_DOWN;
    if(key=='\r') { if(choose(d,c)) km_mode_close(p); return; }
    if(key==27 || key==CTRL('[') || key==CTRL('c') || key==CTRL('g')) { km_mode_close(p); return; }
    if(d->prompt) {
        KmPromptResult result=km_prompt_key(d->prompt,c,key);
        if(result.redraw) draw(d);
        if(result.key==KM_PROMPT_USED || result.key==KM_PROMPT_IGNORED) return;
    }
    switch(key) {
    case KM_KEY_UP: go(d,d->current?d->current-1:d->shown-1); break;
    case KM_KEY_DOWN: go(d,d->current+1<d->shown?d->current+1:0); break;
    case KM_KEY_PPAGE: go(d,d->current>=rows?d->current-rows:0); break;
    case KM_KEY_NPAGE: go(d,d->current+rows); break;
    case KM_KEY_HOME: go(d,0); break;
    case KM_KEY_END: go(d,d->shown?d->shown-1:0); break;
    }
    draw(d);
}
static void close(KmPane *p) {
    Data *d=p->mode_data;
    if(d->zoomed) km_window_unzoom(p->window);
    free_items(d); km_free(d->items); km_prompt_free(d->prompt); km_free(d->filter); km_free(d->format); km_free(d->command); km_free(d);
}
static void resize(KmPane *p, unsigned cols, unsigned rows) { Data *d=p->mode_data; km_screen_resize(d->screen,cols,rows,false); build(d); go(d,d->current); draw(d); }
static bool open(KmPane *p, KmItem *item, const KmScope *target, KmArgs *args) {
    Data *d=km_alloc(sizeof(*d)); (void)item;
    *d=(Data){.pane=p,.windows=km_args_has(args,'w')!=0,.filter=km_strdup(""),.format=km_choose_text(args,'F',km_switcher_mode.default_format),
        .command=km_strdup(km_args_count(args)?km_args_string(args,0):"switch-client -Zt '%%'")};
    d->screen=km_screen_new(p->screen->cols,p->screen->rows,0); p->mode_data=d; p->mode_screen=d->screen;
    d->prompt=km_prompt_new(&(KmPromptStart){.options=target->session?target->session->options:km_server.session_options,.scope=target,.label="(search) ",
        .input="",.type=KM_PROMPT_SEARCH,.flags=KM_PROMPT_INCREMENTAL|KM_PROMPT_NO_FORMAT|KM_PROMPT_IN_MODE|KM_PROMPT_EDIT_ARROWS,.entered=typed,.data=d});
    if(km_args_has(args,'Z') && !km_window_zoomed_pane(p->window)) { d->zoomed=true; km_window_zoom(p->window,p); }
    build(d); km_prompt_begin(d->prompt,NULL); draw(d); return true;
}
const KmMode km_switcher_mode={.name="switch-mode",.open=open,.close=close,.resize=resize,.key=key_pressed,
    .default_format="#{?window_format,#{window_name} #[dim]#{session_name}:#{window_index}#{window_flags}#[default] "
        "#[dim]#{pane_current_command}#[default] #[dim]#{?#{!=:#{pane_title},#{host_short}},#{pane_title},}#[default]"
        ",#{session_name} #[dim]#{session_windows} windows#[default] #{?session_attached,attached,#[dim]detached#[default]} "
        "#[dim]#{window_name}#[default]}"};
