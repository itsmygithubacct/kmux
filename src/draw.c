/* SPDX-License-Identifier: MIT */
/* What a client shows: describes its window, panes and status lines for compose.c. */
#include "menu.h"
#include "mode.h"
#include "model.h"
#include "overlay.h"
#include "prompt.h"
#include <string.h>

typedef struct {
    KmClient *client; KmScene scene; bool again; /* formats are worked out again */
    KmList panes;                    /* KmPane, one for each in shown, lowest first */
    KmScenePane *shown;
    KmList made;                     /* KmScreen, only for this frame */
    KmSceneScreen lines[KM_COUNT(((KmClient *)0)->status)+1],focus,menu,over;
    unsigned still_row;              /* of the message or prompt */
    bool prompts; int prompt_x,prompt_y; /* the cursor of the client's prompt */
} Picture;

/* What comes from formats and styles. As in tmux it is worked out when a client or its status line is drawn again, and
 * stays the same while programs only write. */
typedef struct {
    uint32_t pane; bool active; KmCell border;
    bool has_bar; unsigned bar_width,bar_pad; KmCell bar;
    KmScreen *text; KmCell text_base; /* the status line, if it was needed */
} PaneLook;
struct KmDrawn {
    bool known; uint32_t window,active; int32_t theme[KM_THEME_COLOURS]; KmCell border,inside,outside; char *title;
    PaneLook *panes; size_t count;
};
static void forget(struct KmDrawn *k) {
    for(size_t i=0;i<k->count;++i) km_screen_free(k->panes[i].text);
    km_free(k->panes); km_free(k->title); *k=(struct KmDrawn){0};
}
void km_client_drawn_free(KmClient *c) { if(c->drawn) forget(c->drawn); km_free(c->drawn); c->drawn=NULL; }

static KmCell option_cell(KmOptions *options, const char *name, const KmScope *scope) {
    KmStyle style; km_options_style(options,name,scope,&style); return style.cell;
}

static PaneLook *look_of(const Picture *d, const KmPane *p) {
    struct KmDrawn *k=d->client->drawn; bool active=p->window->active==p;
    for(size_t i=0;i<k->count;++i) if(k->panes[i].pane==p->id) return &k->panes[i];
    k->panes=km_realloc(k->panes,k->count+1,sizeof(*k->panes)); PaneLook *l=&k->panes[k->count++];
    const KmScope scope=km_scope(d->client,NULL,NULL,(KmPane *)p);
    *l=(PaneLook){.pane=p->id,.active=active,.border=option_cell(p->options,active?"pane-active-border-style":"pane-border-style",&scope)};
    return l;
}
static void bar_look(const KmPane *p, PaneLook *l) {
    /* What the option does not say comes from its default, not from no style. */
    KmStyle style; const KmCell base=KM_CELL_DEFAULT; const KmOption *option=km_options_get(p->options,"pane-scrollbars-style");
    const KmScope nothing={0}; const char *own=km_options_string(p->options,"pane-scrollbars-style"),*texts[]={km_option_entry(option)->default_text,own};
    km_style_from_cell(&style,&base);
    for(size_t i=0;i<KM_COUNT(texts);++i) { char *text=km_format_text(&nothing,texts[i]); km_style_parse(&style,&base,text); km_free(text); }
    l->bar_width=style.width>0?(unsigned)style.width:1; l->bar_pad=style.pad>0?(unsigned)style.pad:0; l->bar=style.cell; l->has_bar=true;
}

/* The scroll bar. Works out pane->bar as well, which the mouse uses. */
static void describe_bar(KmPane *p, KmScenePane *out, PaneLook *look) {
    const KmWindow *w=p->window; const char *when=km_options_choice(w->options,"pane-scrollbars"); const KmPane *zoomed=km_window_zoomed_pane(w);
    bool scrolls=p->mode && p->mode->history,modal=!strcmp(when,"modal"),hides=modal || !strcmp(when,"auto-hide");
    p->bar.over=hides; p->bar.on=strcmp(when,"off") && (!modal || scrolls) && !p->screen->saved_grid &&
                                 !(zoomed && zoomed->mode && zoomed->mode->hides_border_status);
    if(!p->bar.on) return;
    if(!look->has_bar) bar_look(p,look);
    p->bar.width=look->bar_width; p->bar.pad=look->bar_pad;
    if(scrolls) { p->mode->history(p,&out->bar.offset,&out->bar.lines); out->bar.moved=true; }
    km_compose_slider(out,&p->bar.y,&p->bar.rows);
    if(hides && !p->bar.shown) return;
    out->bar.width=p->bar.width; out->bar.pad=p->bar.pad; out->bar.style=look->bar; out->bar.overlay=hides;
    out->bar.left=!strcmp(km_options_choice(w->options,"pane-scrollbars-position"),"left");
}
static void describe_pane(const Picture *d, KmPane *p, KmScenePane *out) {
    const KmWindow *w=p->window; int index=km_window_pane_index(w,p);
    *out=(KmScenePane){.screen=km_pane_shown(p),.x=p->x,.y=p->y,.cols=p->cols,.rows=p->rows,.floating=p->floating,
                       .index=index>0?(unsigned)index:0,.palette=&p->palette,.status=km_pane_border_status(p)};
    out->lines=(KmLines)km_options_number(p->floating?p->options:w->options,"pane-border-lines");
    const KmPaneStyle style=km_pane_style(p); out->fg=style.fg; out->bg=style.bg; out->dim=style.dim>0?(unsigned)style.dim:0;
    PaneLook *look=look_of(d,p); out->border=look->border;
    describe_bar(p,out,look);
    if(!p->mode_screen) out->images=p->screen->images; else if(p->mode && p->mode->images) out->images=p->mode->images(p,&out->images_x,&out->images_y);
}
/* From the lowest to the top one. */
static void describe_panes(Picture *d) {
    const KmWindow *w=d->client->session->current->window; size_t n=km_layout_count(w->layout);
    for(size_t i=0;i<w->panes.count;++i) ((KmPane *)w->panes.items[i])->bar.on=false;
    uint32_t *order=km_alloc((n+1)*sizeof(*order)); n=km_layout_stack(w->layout,order,n);
    d->shown=km_alloc((n+1)*sizeof(*d->shown));
    while(n-->0) {
        KmPane *p=km_pane_by_id(order[n]); if(!p || p->window!=w || !p->visible) continue;
        int at=(int)d->panes.count; describe_pane(d,p,&d->shown[at]); km_list_add(&d->panes,p);
        KmScreen *prompt=km_pane_prompt_screen(p); if(prompt) { d->shown[at].prompt=prompt; km_list_add(&d->made,prompt); }
        if(p==w->active) d->scene.active=at;
        if(p==km_server.marked && km_server.marked_place==d->client->session->current) d->scene.marked=at;
    }
    km_free(order); d->scene.panes=d->shown; d->scene.pane_count=d->panes.count;
}

/* The status line of a pane. What the format leaves empty stays border. */
static const KmScreen *border_text(void *data, size_t at, unsigned width) {
    Picture *d=data; KmPane *p=d->panes.items[at]; const KmScope scope=km_scope(d->client,NULL,NULL,p); PaneLook *look=look_of(d,p);
    if(look->text && look->text->cols==width && !memcmp(&look->text_base,&d->shown[at].border,sizeof(look->text_base))) return look->text;
    KmFormat *f=km_format_new(&scope); km_format_set_flags(f,KM_FORMAT_STATUS); km_format_set_kind(f,'P');
    char *text=km_format_expand_time(f,km_options_string(p->options,"pane-border-format")); km_format_free(f);
    KmScreen *s=km_screen_new(width,1,0); km_screen_free(look->text); look->text=s; look->text_base=d->shown[at].border;
    km_style_ranges_free(&p->border_ranges);
    km_styled_draw(s,&d->shown[at].border,width,text,&p->border_ranges,false); km_free(text);
    return s;
}

/* fill-character, for cells of the window without a pane or outside the window. */
static KmCell fill(const KmWindow *w, bool inside) {
    const KmScope scope={.pane=w->active}; KmFormat *f=km_format_new(&scope); km_format_no_jobs(f); km_format_set_kind(f,'W');
    km_format_add(f,"is_inside","%d",inside); km_format_add(f,"is_outside","%d",!inside);
    char *text=km_format_expand(f,km_options_string(w->options,"fill-character")); km_format_free(f);
    const KmCell base=KM_CELL_DEFAULT; KmCell c; KmScreen *s=km_screen_new(1,1,0);
    km_styled_draw(s,&base,1,text,NULL,false); km_free(text);
    km_grid_get(s->grid,0,km_grid_history(s->grid),&c); km_screen_free(s);
    if(c.width!=1) c.size=0;
    c.link=0; return c;
}

/* Which part of a window larger than the client is seen. */
static unsigned pinned(unsigned at, unsigned seen, unsigned all) { return seen>=all?0:at>all-seen?all-seen:at; }
static void choose_view(Picture *d) {
    KmClient *c=d->client; KmWindow *w=c->session->current->window; unsigned rows=km_client_view_rows(c);
    bool all=c->cols>=w->cols && rows>=w->rows;
    if(!all && c->view_window==w) { c->view_x=pinned(c->view_x,c->cols,w->cols); c->view_y=pinned(c->view_y,rows,w->rows); }
    else { c->view_window=NULL; km_compose_follow(&d->scene,&c->view_x,&c->view_y); }
    d->scene.view_x=c->view_x; d->scene.view_y=c->view_y;
}

/* Status lines, and a message over one of them. */
static void describe_lines(Picture *d) {
    KmClient *c=d->client; int row=km_status_row(c); unsigned n=km_client_status_lines(c),at;
    d->scene.status_lines=n; d->scene.lines=d->lines;
    d->scene.status_top=!strcmp(km_options_choice(c->session->options,"status-position"),"top");
    if(row>=0) {
        if(d->again) km_status_update(c);
        for(unsigned i=0;i<n;++i) d->lines[d->scene.line_count++]=(KmSceneScreen){c->status[i],0,row+(int)i};
    }
    KmScreen *message=km_status_message(c,&at);
    KmScreen *over=message?message:km_status_prompt(c,&at); if(!over) return;
    km_list_add(&d->made,over); d->still_row=at;
    const KmSceneScreen line={over,0,(int)at}; d->lines[d->scene.line_count++]=line;
    if(!message) { d->focus=line; d->scene.focus=&d->focus; d->prompts=true; d->prompt_x=(int)over->cx; d->prompt_y=(int)(at+over->cy); }
}

/* A menu over the panes and a popup over everything. The one on top has the cursor and says which mouse events
 * are wanted, then prompts, then the active pane. */
static void describe_top(Picture *d) {
    KmClient *c=d->client; KmWindow *w=c->session->current->window; KmScene *s=&d->scene;
    if(w->menu) {
        d->menu=km_menu_draw(w); s->menus=&d->menu; s->menu_count=1;
        d->focus=d->menu; d->focus.x-=(int)s->view_x; d->focus.y+=(s->status_top?(int)s->status_lines:0)-(int)s->view_y; s->focus=&d->focus;
    }
    if(!c->overlay) return;
    KmOverlayPicture p={0}; c->overlay->kind->draw(c,c->overlay->data,&p); if(!p.screen) return;
    d->over=(KmSceneScreen){p.screen,p.x,p.y}; s->over=&d->over; s->over_count=1;
    if(p.inside) { d->focus=(KmSceneScreen){p.inside,p.inside_x,p.inside_y}; s->focus=&d->focus; } else { s->focus=NULL; s->no_cursor=true; }
}

/* The cursor is in the prompt of the active pane, if that has one and the client has not. */
static void focus_prompt(Picture *d) {
    const KmScene *s=&d->scene; const KmScenePane *p=s->active>=0?&d->shown[s->active]:NULL;
    if(s->focus || !p || !p->prompt) return;
    int top=s->status_top?(int)s->status_lines:0;
    d->focus=(KmSceneScreen){p->prompt,p->x-(int)s->view_x,p->y+(s->status_top?0:(int)p->rows-1)-(int)s->view_y+top}; d->scene.focus=&d->focus;
}

/* What dimming starts from where a program uses the terminal's own colour. */
static int32_t own_colour(const KmClient *c, bool foreground) {
    int32_t known=foreground?c->fg:c->bg;
    if(known!=KM_COLOUR_NONE) return known;
    if(c->theme==KM_THEME_UNKNOWN) return KM_COLOUR_DEFAULT;
    return foreground==(c->theme==KM_THEME_DARK)?7:0;
}

/* Shape and colour that the options give to a cursor for which the program has not chosen them. */
static void default_cursor(const Picture *d, KmFrame *f) {
    const KmClient *c=d->client; const KmPane *p=c->session->current->window->active; KmOptions *options=km_server.window_options; const KmScreen *s=d->scene.focus?d->scene.focus->screen:NULL;
    if(!f->cursor_visible || (d->scene.focus && !c->overlay)) return; /* prompts have options of their own */
    if(!s) { s=km_pane_shown(p); if(!p->mode) options=p->options; else if(!p->mode->history) return; }
    if(s->cursor_colour==KM_COLOUR_NONE) { KmStyle style; km_options_style(options,"cursor-colour",NULL,&style); f->cursor_colour=style.cell.fg; }
    if(s->cursor_style!=KM_CURSOR_DEFAULT) return;
    static const KmCursorStyle shapes[]={KM_CURSOR_DEFAULT,KM_CURSOR_BLOCK,KM_CURSOR_BLOCK,KM_CURSOR_UNDERLINE,KM_CURSOR_UNDERLINE,KM_CURSOR_BAR,KM_CURSOR_BAR};
    int64_t shape=km_options_number(options,"cursor-style"); if(shape<0 || (size_t)shape>=KM_COUNT(shapes)) shape=0;
    f->cursor_style=shapes[shape]; if(!(s->mode&KM_MODE_CURSOR_BLINKING_SET)) f->cursor_blinking=shape%2==1;
}
void km_client_draw(KmClient *c) {
    KmWindow *w=c->session->current->window; KmOptions *options=c->session->options; if(!w->active || !w->layout) return;
    if(!c->frame) c->frame=km_frame_new(c->cols,c->rows);
    if(c->frame->cols!=c->cols || c->frame->rows!=c->rows) km_frame_resize(c->frame,c->cols,c->rows);
    KmFrame *f=c->frame; Picture d={.client=c,.scene=KM_SCENE_EMPTY}; KmScene *s=&d.scene; const KmScope scope=km_scope(c,NULL,NULL,NULL);
    if(!c->drawn) c->drawn=km_alloc(sizeof(*c->drawn));
    struct KmDrawn *k=c->drawn; d.again=c->redraw || c->redraw_status || !k->known || k->window!=w->id || k->active!=w->active->id;
    if(d.again) {
        forget(k); k->known=true; k->window=w->id; k->active=w->active->id; km_client_theme_colours(c,k->theme);
        k->border=option_cell(w->options,"pane-border-style",&scope); k->inside=fill(w,true); k->outside=fill(w,false);
        if(km_options_number(options,"set-titles")) {
            KmFormat *format=km_format_new(&scope); k->title=km_format_expand_time(format,km_options_string(options,"set-titles-string")); km_format_free(format);
        }
    }
    km_tty_cell_size(c->tty,c->cell_width,c->cell_height); s->shows=km_tty_shows(c->tty);
    s->cols=c->cols; s->rows=c->rows; s->window_cols=w->cols; s->window_rows=w->rows;
    describe_lines(&d); describe_panes(&d); choose_view(&d); describe_top(&d); focus_prompt(&d);
    s->indicators=(KmIndicators)km_options_number(w->options,"pane-border-indicators");
    s->halves=km_layout_two_panes(w->layout,&s->halves_split);
    s->border=k->border; s->inside=k->inside; s->outside=k->outside;
    s->pane_status=border_text; s->data=&d;
    const char *bars=km_options_choice(w->options,"pane-scrollbars");
    s->mouse=km_options_number(options,"mouse")!=0; s->plain_bold=km_tty_has_capability(c->tty,"Nobr");
    static const struct { const char *name; unsigned erases; } ways[]={{"el",KM_ERASES_END},{"el1",KM_ERASES_START},{"ech",KM_ERASES_SOME}};
    s->erases=km_tty_erases_colour(c->tty)?KM_ERASES_COLOUR:0;
    for(size_t i=0;i<KM_COUNT(ways);++i) if(km_tty_has_capability(c->tty,ways[i].name)) s->erases|=ways[i].erases;
    s->mouse_moves=km_options_number(options,"focus-follows-mouse") || !strcmp(bars,"modal") || !strcmp(bars,"auto-hide");
    s->theme=k->theme; s->default_fg=own_colour(c,true); s->default_bg=own_colour(c,false);
    /* With a prompt the panes still say if all movement is wanted. */
    if(s->focus && !w->menu && !c->overlay) for(size_t i=0;i<s->pane_count;++i) if(d.shown[i].screen->mode&KM_MODE_MOUSE_ALL) s->mouse_moves=true;
    km_compose(&c->composer,s,f); default_cursor(&d,f);
    /* With a menu or popup on top a prompt still has the cursor, but they say if it shows. */
    if(d.prompts && (w->menu || c->overlay) && d.prompt_x<(int)f->cols && d.prompt_y<(int)f->rows) { f->cx=(unsigned)d.prompt_x; f->cy=(unsigned)d.prompt_y; }
    else if(w->menu && !c->overlay && d.focus.y+(int)d.focus.screen->cy>=(int)f->rows) { f->cx=(unsigned)(d.focus.x+(int)d.focus.screen->cx); f->cy=f->rows-1; if(f->cx>=f->cols) f->cx=f->cols-1; }
    if(c->message) f->cursor_visible=false;
    /* Under a message or prompt that freezes the panes only the status lines change, until all is drawn again. */
    bool frozen=km_client_frozen(c) && !c->redraw; int row=km_status_row(c);
    for(unsigned y=0;y<f->rows;++y) {
        f->kept[y]=frozen && y!=d.still_row && (row<0 || y<(unsigned)row || y>=(unsigned)row+s->status_lines);
        if(f->kept[y]) f->wrapped[y]=false;
    }
    if(frozen) f->scroll_lines=0;

    f->title=k->title; f->path=w->active->screen->path;
    f->together=c->together; c->together=false; km_tty_draw(c->tty,f);
    f->title=f->path=NULL;
    for(size_t i=0;i<d.made.count;++i) km_screen_free(d.made.items[i]);
    km_list_free(&d.made); km_list_free(&d.panes); km_free(d.shown);
}
