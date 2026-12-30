/* SPDX-License-Identifier: ISC */
/* What keys and the mouse do in a menu, and how it is drawn, follows menu.c of tmux 3.8a:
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
#include "menu.h"
#include "cmd.h"
#include <string.h>

typedef struct { char *name,*command; KmKey key; } Item; /* name NULL: a line */
struct KmMenu {
    char *title; Item *items; size_t count; unsigned width; /* of the widest name */
    /* Once it is open. */
    KmWindow *window; KmScreen *screen; unsigned x,y,flags; int choice,lines;
    char *style,*selected_style,*border_style; KmScope scope; KmKey key; KmMouse mouse;
    KmMenuChosen *chosen; void *data;
};
enum { BUTTONS=0xc3, RELEASED=3, WHEEL_UP=64, WHEEL_DOWN=65, MOVING=0x20, PAGE=5 };

/* ---- Making one */
KmMenu *km_menu_new(const char *title) {
    KmMenu *m=km_alloc(sizeof(*m)); m->title=km_strdup(title); m->width=km_styled_width(title); m->choice=-1; return m;
}
void km_menu_free(KmMenu *m) {
    if(!m) return;
    for(size_t i=0;i<m->count;++i) { km_free(m->items[i].name); km_free(m->items[i].command); }
    km_screen_free(m->screen); km_free(m->style); km_free(m->selected_style); km_free(m->border_style);
    km_free(m->items); km_free(m->title); km_free(m);
}
size_t km_menu_count(const KmMenu *m) { return m->count; }
unsigned km_menu_cols(const KmMenu *m) { return m->width+4; }
unsigned km_menu_rows(const KmMenu *m) { return (unsigned)m->count+2; }

static char *expand(KmItem *item, const KmScope *scope, const char *text) {
    KmFormat *f=item?km_item_format(item,scope):km_format_new(scope); char *out=km_format_expand(f,text);
    km_format_free(f); return out;
}
static void add(KmMenu *m, Item item) { m->items=km_realloc(m->items,m->count+1,sizeof(*m->items)); m->items[m->count++]=item; }
/* The key goes after the name if it takes less than a quarter of the space, or if both fit. */
static char *name_with_key(const char *name, KmKey key, size_t space) {
    size_t length=strlen(name); char *shown=NULL;
    if(*name!='-' && key!=KM_KEY_NONE && key!=KM_KEY_UNKNOWN) {
        shown=km_strdup(km_key_name(key,false)); size_t need=strlen(shown)+3;
        if(need<=space/4) space-=need;
        else if(need>=space || length>=space-need) { km_free(shown); shown=NULL; }
    }
    bool cut=length>space; if(cut) --space;
    char *start=km_styled_trim_right(name,space>UINT16_MAX?UINT16_MAX:(unsigned)space);
    char *out=km_printf("%s%s%s%s%s",start,cut?">":"",shown?"#[default] #[align=right](":"",shown?shown:"",shown?")":"");
    km_free(start); km_free(shown); return out;
}
void km_menu_add(KmMenu *m, KmItem *item, const KmScope *scope, const char *name, KmKey key, const char *command) {
    if(!name || !*name) { if(m->count && m->items[m->count-1].name) add(m,(Item){.key=KM_KEY_NONE}); return; }
    char *text=expand(item,scope,name); if(!*text) { km_free(text); return; }
    unsigned cols=scope->client?scope->client->cols:80;
    char *shown=name_with_key(text,key,cols>4?cols-4:1); km_free(text);
    unsigned width=km_styled_width(shown)-(*shown=='-'); if(width>m->width) m->width=width;
    add(m,(Item){shown,command?expand(item,scope,command):NULL,key});
}

/* ---- Showing one */
static bool usable(const KmMenu *m, int at) { const char *name=m->items[at].name; return name && *name!='-'; }
static int first_choice(const KmMenu *m, int start) {
    int n=(int)m->count,step=1; if(start<0) return -1;
    if(start>=n) { start=n-1; step=-1; }
    for(int i=0,at=start;i<n;++i,at=(at+step+n)%n) if(usable(m,at)) return at;
    return -1;
}
/* The far edge is in the window, if it is not wider than that. */
static unsigned pull_in(unsigned at, unsigned size, unsigned all) { return size>=all?0:at>all-size?all-size:at; }
static void changed(KmWindow *w) { km_pane_focus(w->active); km_window_redraw(w); }
/* Nothing here touches the window any more, because what is told may close it. */
static void finish(KmMenu *m, KmClient *c, int choice, KmKey key) {
    if(m->chosen) m->chosen(m->data,c,choice,key);
    km_menu_free(m);
}
void km_menu_drop(KmWindow *w) { KmMenu *m=w->menu; w->menu=NULL; if(m) finish(m,NULL,-1,KM_KEY_NONE); }
void km_menu_close(KmWindow *w) { if(!w->menu) return; km_window_ref(w); km_menu_drop(w); changed(w); km_window_unref(w); }

static char *copy(const char *text) { return text?km_strdup(text):NULL; }
void km_menu_open(KmMenu *m, KmClient *c, const KmMenuStart *start) {
    KmWindow *w=start->window?start->window:c->session->current->window;
    m->window=w; m->flags=start->flags; m->chosen=start->chosen; m->data=start->data;
    if(start->scope) m->scope=*start->scope; else km_target_from_window(w,&m->scope);
    m->scope.client=m->scope.asker=NULL; /* it may outlive them */
    const KmWindow *about=start->scope && start->scope->winlink?start->scope->winlink->window:w;
    m->lines=start->lines==KM_BOX_DEFAULT?(int)km_options_number(about->options,"menu-border-lines"):start->lines;
    m->style=copy(start->style); m->selected_style=copy(start->selected_style); m->border_style=copy(start->border_style);
    m->key=start->key?start->key:KM_KEY_NONE; m->mouse=start->mouse;
    m->x=w->menu_x=pull_in(start->x,km_menu_cols(m),w->cols); m->y=w->menu_y=pull_in(start->y,km_menu_rows(m),w->rows);
    m->screen=km_screen_new(km_menu_cols(m),km_menu_rows(m),0); m->screen->mode&=~(uint32_t)KM_MODE_CURSOR;
    if(!(m->flags&KM_MENU_NO_MOUSE)) m->screen->mode|=KM_MODE_MOUSE_ALL|KM_MODE_MOUSE_BUTTON;
    m->choice=m->flags&KM_MENU_NO_MOUSE?first_choice(m,start->choice):-1;
    km_window_ref(w); km_menu_close(w); w->menu=m; changed(w); km_window_unref(w);
}
void km_menu_fit(KmWindow *w) {
    KmMenu *m=w->menu; if(!m) return;
    m->x=pull_in(m->x,km_menu_cols(m),w->cols); m->y=pull_in(m->y,km_menu_rows(m),w->rows);
}
KmSceneScreen km_menu_draw(KmWindow *w) {
    KmMenu *m=w->menu; KmScreen *s=m->screen; KmScope scope={0}; KmOptions *options=w->options;
    if(km_target_valid(&m->scope)) { scope=m->scope; options=scope.winlink->window->options; }
    const KmCell normal=km_box_style(options,"menu-style",&scope,m->style),selected=km_box_style(options,"menu-selected-style",&scope,m->selected_style),
                 border=km_box_style(options,"menu-border-style",&scope,m->border_style);
    km_screen_clear(s,0,0,s->cols,s->rows,KM_COLOUR_DEFAULT);
    km_box_draw(s,0,0,km_menu_cols(m),km_menu_rows(m),m->lines,&border,m->title);
    for(unsigned i=0;i<m->count && i+1<s->rows;++i) {
        const char *name=m->items[i].name; if(!name) { km_box_separator(s,0,i+1,km_menu_cols(m),m->lines,&border); continue; }
        KmCell cell=(int)i==m->choice && *name!='-'?selected:normal,blank=KM_CELL_DEFAULT;
        memcpy(cell.text,blank.text,sizeof(cell.text)); cell.size=cell.width=1;
        km_screen_move(s,1,(int)i+1); for(unsigned x=1;x<=m->width+2 && x<s->cols;++x) km_screen_put_cell(s,&cell);
        if(*name=='-') { cell.attr|=KM_ATTR_DIM; ++name; }
        km_screen_move(s,2,(int)i+1); km_styled_draw(s,&cell,m->width,name,NULL,false);
    }
    km_screen_move(s,2,m->choice+1);
    return (KmSceneScreen){s,(int)m->x,(int)m->y};
}

/* ---- Using one */
typedef enum { STAY, CLOSE, CHOOSE } Next;
static Next on_mouse(KmMenu *m, const KmClient *c, const KmMouse *mouse) {
    unsigned b=mouse->release?RELEASED:mouse->button,buttons=b&BUTTONS; bool released=buttons==RELEASED,moving=(b&MOVING)!=0;
    bool wheel=buttons==WHEEL_UP || buttons==WHEEL_DOWN,stays=(m->flags&KM_MENU_STAY_OPEN)!=0;
    if(m->flags&KM_MENU_NO_MOUSE) return buttons?CLOSE:STAY;
    int row=km_status_row(c); unsigned lines=km_client_status_lines(c),x=mouse->x+c->view_x,y=mouse->y; bool outside=false;
    if(row==0) { if(y<lines) outside=true; else y-=lines; }
    else if(row>0 && y>=(unsigned)row) outside=true;
    y+=c->view_y;
    /* One column more than there is on the right, as in tmux. */
    if(outside || x<m->x || x>m->x+km_menu_cols(m) || y<=m->y || y>m->y+m->count) {
        if(stays?!released && !wheel && !moving:released && !moving) return CLOSE;
        m->choice=-1; return STAY;
    }
    /* Movement without a button looks like a release. It only shows where the mouse is, or a menu that was opened
     * by a key would go as soon as the mouse moves over it. */
    if(stays?!wheel && !moving:released && !moving) return CHOOSE;
    m->choice=(int)(y-m->y)-1; return STAY;
}
static void step(KmMenu *m, int by) {
    int n=(int)m->count,start=m->choice<0?0:m->choice;
    do {
        if(by<0) m->choice=m->choice<=0?n-1:m->choice-1; else m->choice=m->choice<0 || m->choice==n-1?0:m->choice+1;
    } while(!usable(m,m->choice) && m->choice!=start);
}
/* From where it is to the first choice in this direction, or the end. */
static void settle(KmMenu *m, int by) { while(!usable(m,m->choice) && m->choice!=(by<0?0:(int)m->count-1)) m->choice+=by; }
static void page(KmMenu *m, int by) {
    int end=by<0?0:(int)m->count-1;
    if(by<0?m->choice<=PAGE:m->choice>=(int)m->count-PAGE) m->choice=end;
    else for(int left=PAGE;left && m->choice!=end;) { m->choice+=by; if(usable(m,m->choice)) --left; }
    if(by>0) settle(m,-1);
}
static Next on_key(KmMenu *m, KmKey key) {
    key&=~KM_KEY_FLAGS;
    for(size_t i=0;i<m->count;++i) if(usable(m,(int)i) && (m->items[i].key&~KM_KEY_FLAGS)==key) { m->choice=(int)i; return CHOOSE; }
    switch(key) {
    case KM_KEY_BTAB: case KM_KEY_UP: case 'k': step(m,-1); return STAY;
    case KM_KEY_BACKSPACE: return m->flags&KM_MENU_TAB?CLOSE:STAY;
    case '\t':
        if(!(m->flags&KM_MENU_TAB)) return STAY;
        if(m->choice==(int)m->count-1) return CLOSE;
        step(m,1); return STAY;
    case KM_KEY_DOWN: case 'j': step(m,1); return STAY;
    case KM_KEY_PPAGE: case 'b'|KM_KEY_CTRL: page(m,-1); return STAY;
    case KM_KEY_NPAGE: page(m,1); return STAY;
    case KM_KEY_HOME: case 'g': m->choice=0; settle(m,1); return STAY;
    case KM_KEY_END: case 'G': m->choice=(int)m->count-1; settle(m,-1); return STAY;
    case '\r': return CHOOSE;
    case 27: case '['|KM_KEY_CTRL: case 'c'|KM_KEY_CTRL: case 'g'|KM_KEY_CTRL: case 'q': return CLOSE;
    default: return STAY;
    }
}
static KmResult report(KmItem *item, void *data) { km_item_error(item,"%s",(char *)data); km_free(data); return KM_DONE; }
static void run(const KmMenu *m, KmClient *c, const char *text) {
    KmConfigLoad how={0}; char *error=NULL; KmCommandList *list=km_text_commands(text,&how,&error);
    if(!list) { km_queue_append_callback(c,"error",report,error); return; }
    KmOrigin origin={.scope=m->scope};
    if(m->key!=KM_KEY_NONE) { origin.key=m->key; origin.mouse=m->mouse; }
    km_queue_append(c,list,&origin); km_commands_free(list);
}
bool km_menu_key(KmClient *c, KmKey key, const KmMouse *mouse) {
    KmWindow *w=c->session->current->window; KmMenu *m=w->menu; if(!m) return false;
    static const KmMouse nowhere; int before=m->choice;
    Next next=km_key_is_mouse(key)?on_mouse(m,c,mouse?mouse:&nowhere):on_key(m,key);
    if(next==CHOOSE && m->choice>=0 && !usable(m,m->choice) && m->flags&KM_MENU_STAY_OPEN) next=STAY;
    if(next==STAY) { if(m->choice!=before) km_window_redraw(w); return true; }
    if(next==CLOSE || m->choice<0 || !usable(m,m->choice)) { km_menu_close(w); return true; }
    int choice=m->choice; w->menu=NULL; changed(w);
    if(!m->chosen && m->items[choice].command) run(m,c,m->items[choice].command);
    finish(m,c,choice,m->items[choice].key); return true;
}
