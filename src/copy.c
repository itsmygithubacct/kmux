/* SPDX-License-Identifier: ISC */
/* Copy mode and view mode: where their text comes from, and what others ask about them, following
 * window-copy.c of tmux 3.8a.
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
#include "copy_internal.h"
#include "links.h"
#include "screen_draw.h"
#include "utf8.h"
#include "variables.h"
#include <limits.h>
#include <string.h>

Copy *copy_of(const KmPane *p) { return p && (p->mode==&km_copy_mode || p->mode==&km_view_mode)?p->mode_data:NULL; }
bool copy_vi_keys(const Copy *c) { return !strcmp(km_options_choice(c->pane->window->options,"mode-keys"),"vi"); }

/* ---- the text */
/* Lines keep their number: those at the top go into the history, or come back from it. The position follows
 * its character. */
static void resize_text(KmScreen *s, KmImages *images, unsigned cols, unsigned rows, unsigned *x, unsigned *line) {
    unsigned at=km_grid_history(s->grid)+s->cy,cx=s->cx; bool wrap=cols!=s->cols;
    if(rows!=s->rows) km_grid_resize_rows(s->grid,rows,s->cy,false);
    if(wrap) { km_images_reflow(images,s->grid,cols,x,line); cx=0; at=km_grid_history(s->grid); }
    unsigned history=km_grid_history(s->grid);
    s->cols=cols; s->rows=rows; s->top=0; s->bottom=rows-1;
    if(wrap) km_screen_reset_tabs(s);
    if(at>=history) { s->cx=cx; s->cy=at-history; } else s->cx=s->cy=0;
    ++s->revision;
}
static void take_cursor(KmScreen *to, const KmScreen *from) {
    bool inside=from->cy<to->rows; to->cx=inside?from->cx:0; to->cy=inside?from->cy:to->rows-1;
}
/* Empty lines at the end are left out if trim. x and line get the place of the cursor, or may be NULL. */
static KmScreen *copy_screen(const KmScreen *from, KmImages *images, unsigned cols, unsigned rows, bool trim, unsigned *x, unsigned *line) {
    KmScreen *to=km_screen_new(from->cols,1,0); km_grid_free(to->grid); to->grid=km_grid_copy(from->grid); KmGrid *g=to->grid;
    km_grid_keep_history(g,true); /* so that no line gets lost when the size changes */
    unsigned history=km_grid_history(g),n=km_grid_rows(g);
    while(trim && n>1 && !km_grid_line_cells(g,history+n-1)) --n;
    if(n<km_grid_rows(g)) {
        unsigned flags=km_grid_line_flags(g,history+n-1); km_grid_resize_rows(g,n,n-1,true); km_grid_set_line_flags(g,history+n-1,flags);
    }
    km_links_free(to->links); to->links=km_links_ref(from->links);
    to->rows=n; take_cursor(to,from);
    if(x) { *x=to->cx; *line=history+to->cy; }
    resize_text(to,images,cols,rows,x,line);
    return to;
}
static void take_text(Copy *c, const KmPane *from, unsigned *x, unsigned *line) {
    km_images_free(c->images); c->images=km_images_copy(from->screen);
    KmScreen *text=copy_screen(from->screen,c->images,c->screen->cols,c->screen->rows,from!=c->pane,x,line);
    km_screen_free(c->text); c->text=text; c->since=km_grid_counters(from->screen->grid);
}

/* ---- keeping it up to date. Not for a view of another pane, which may go away. */
bool copy_can_refresh(const Copy *c) { return !c->view && c->source==c->pane->id; }
/* After the text has changed. */
static void changed(Copy *c) {
    bool marked=c->marks_state!=MARKS_NONE;
    copy_select_clear(c); copy_marks_clear(c);
    if(marked && !c->timed_out) copy_marks_all(c);
    c->has_search_start=true; c->search_x=c->cx; c->search_y=c->cy; c->search_oy=c->oy;
}
void copy_refresh(Copy *c) {
    const KmScreen *from=c->pane->screen; bool at_end=!c->oy && c->cy==c->screen->rows-1; /* then follow the output */
    unsigned top=c->oy>copy_history(c)?0:copy_top(c);
    if(km_grid_follow(c->text->grid,from->grid,c->since)) {
        c->since=km_grid_counters(from->grid); take_cursor(c->text,from);
        km_images_free(c->images); c->images=km_images_copy(from);
    }
    else take_text(c,c->pane,NULL,NULL);
    unsigned history=copy_history(c);
    if(at_end) { c->cy=c->screen->rows-1; c->cx=copy_limit(c,history+c->cy,false); c->oy=0; }
    else if(top<=history) c->oy=history-top;
    else { c->cy=0; c->oy=history; }
    changed(c); c->pane->unseen=false;
}
static void refresh_tick(void *data) {
    Copy *c=data; KmPane *p=c->pane;
    if(p->mode_data!=c || !c->refreshing) return; /* under another mode */
    if(p->unseen && !c->selected && c->follows==FOLLOWS_NOTHING) { copy_refresh(c); copy_draw(c); }
    km_timer_start(&c->refresh_timer,COPY_TICK_MS,refresh_tick,c);
}
void copy_set_refresh(Copy *c, bool on) {
    if(!on) { c->refreshing=false; km_timer_stop(&c->refresh_timer); return; }
    if(c->refreshing || !copy_can_refresh(c)) return;
    c->refreshing=true; km_timer_start(&c->refresh_timer,COPY_TICK_MS,refresh_tick,c);
}

/* ---- the mode */
static Copy *begin(KmPane *p) {
    Copy *c=km_alloc(sizeof(*c)); KmStyle colour;
    c->pane=p; c->source=p->id; c->search_all=true; c->numbers=1; c->repeat=1; c->recentre=RECENTRE_MIDDLE;
    if(p->search) { c->search=km_strdup(p->search); c->search_regex=p->search_regex; c->search_type=SEARCH_UP; }
    c->screen=km_screen_new(p->screen->cols,p->screen->rows,0);
    km_screen_set_cursor_style(c->screen,(int)km_options_number(km_server.window_options,"cursor-style"));
    if(km_options_style(km_server.window_options,"cursor-colour",NULL,&colour) && colour.cell.fg!=KM_COLOUR_DEFAULT) c->screen->cursor_colour=colour.cell.fg;
    c->vi=copy_vi_keys(c); p->mode_data=c; p->mode_screen=c->screen;
    return c;
}
static bool copy_open(KmPane *p, KmItem *item, const KmScope *source, KmArgs *args) {
    Copy *c=begin(p); const KmPane *from=source && source->pane?source->pane:p; unsigned x,line; (void)item;
    c->source=from->id; take_text(c,from,&x,&line);
    unsigned history=copy_history(c); c->cx=x;
    if(line<history) c->oy=history-line; else c->cy=line-history;
    if(c->cy>=c->screen->rows) c->cy=c->screen->rows-1;
    c->leave_at_end=args && km_args_has(args,'e'); c->hide_position=args && km_args_has(args,'H');
    km_links_free(c->screen->links); c->screen->links=km_links_ref(from->screen->links);
    c->mark=(Place){x,copy_line(c)};
    copy_draw(c);
    return true;
}
static bool view_open(KmPane *p, KmItem *item, const KmScope *target, KmArgs *args) {
    (void)item; (void)target; (void)args;
    Copy *c=begin(p); c->view=true; c->numbers=0;
    c->text=km_screen_new(c->screen->cols,c->screen->rows,UINT_MAX);
    km_links_free(c->screen->links); c->screen->links=km_links_ref(c->text->links);
    c->vt=km_vt_new(c->text,NULL,NULL,NULL); km_vt_options(c->vt)->allow_alternate=false;
    return true;
}
static void copy_close(KmPane *p) {
    Copy *c=p->mode_data;
    km_timer_stop(&c->drag_timer); km_timer_stop(&c->refresh_timer); km_timer_stop(&c->draw_timer);
    km_vt_free(c->vt); km_screen_free(c->text); km_images_free(c->images); km_free(c->search); km_free(c->marks); km_free(c->separators); km_free(c);
}
static void copy_resize(KmPane *p, unsigned cols, unsigned rows) {
    Copy *c=p->mode_data; unsigned history=copy_history(c),x=c->cx,line;
    if(c->screen->cols==cols && c->screen->rows==rows) return;
    km_screen_resize(c->screen,cols,rows,false); cols=c->screen->cols; rows=c->screen->rows;
    if(c->oy>history+c->cy) c->oy=history+c->cy;
    line=copy_line(c); resize_text(c->text,c->images,cols,rows,&x,&line);
    history=copy_history(c); c->cx=x;
    if(line<history) { c->cy=0; c->oy=history-line; } else { c->cy=line-history; c->oy=0; }
    if(c->cy>=rows) c->cy=rows-1;
    changed(c); copy_draw(c);
}
static void copy_style_changed(KmPane *p) { Copy *c=p->mode_data; if(c->selected) copy_select_set(c,true); copy_draw(c); }
static const char *copy_key_table(KmPane *p) { return copy_vi_keys(p->mode_data)?"copy-mode-vi":"copy-mode"; }
static void copy_repeat(KmPane *p, unsigned count) { Copy *c=p->mode_data; c->repeat=count; }
static KmScreen *copy_text_screen(KmPane *p) { Copy *c=p->mode_data; return c->text; }
static void copy_position(KmPane *p, unsigned *offset, unsigned *lines) { const Copy *c=p->mode_data; *lines=copy_history(c); *offset=copy_top(c); }
static const KmImages *copy_images(KmPane *p, int *x, int *y) {
    const Copy *c=p->mode_data; *x=(int)copy_numbers_width(c); *y=-(int)copy_top(c); return c->images;
}

static void add(KmFormat *f, const char *name, char *value) { if(value) km_format_add(f,name,"%s",value); km_free(value); }
#define ADD(f,name,value) do { if(km_format_wants((f),(name))) add((f),(name),(value)); } while(0)
static void copy_formats(KmPane *p, KmFormat *f) {
    Copy *c=p->mode_data; unsigned history=copy_history(c); bool absolute=copy_numbers_absolute(c); KmBuf match={0};
    km_format_add(f,"top_line_time","%lld",(long long)km_grid_line_time(copy_grid(c),copy_top(c)));
    km_format_add(f,"scroll_position","%u",c->oy);
    km_format_add(f,"copy_position","%u",absolute?copy_top(c)+1:c->oy);
    km_format_add(f,"copy_position_limit","%u",absolute?history+km_grid_rows(copy_grid(c)):history);
    km_format_add(f,"copy_line_numbers","%d",copy_numbers(c)!=NUMBERS_OFF);
    km_format_add(f,"refresh_active","%d",c->refreshing); km_format_add(f,"rectangle_toggle","%d",c->rectangle);
    km_format_add(f,"copy_cursor_x","%u",c->cx); km_format_add(f,"copy_cursor_y","%u",c->cy);
    if(c->selected) {
        km_format_add(f,"selection_start_x","%u",c->start.x); km_format_add(f,"selection_start_y","%u",c->start.line);
        km_format_add(f,"selection_end_x","%u",c->end.x); km_format_add(f,"selection_end_y","%u",c->end.line);
    }
    km_format_add(f,"selection_active","%d",c->selected && c->follows!=FOLLOWS_NOTHING);
    km_format_add(f,"selection_present","%d",c->selected && (c->start.x!=c->end.x || c->start.line!=c->end.line));
    km_format_add(f,"selection_mode","%s",c->by==SELECT_CHAR?"char":c->by==SELECT_WORD?"word":"line");
    km_format_add(f,"search_present","%d",c->marks_state!=MARKS_NONE); km_format_add(f,"search_timed_out","%d",c->timed_out);
    if(c->count!=-1) { km_format_add(f,"search_count","%d",c->count); km_format_add(f,"search_count_partial","%d",c->more); }
    if(km_format_wants(f,"search_match") && copy_match_text(c,&match)) km_format_add(f,"search_match","%s",km_buf_string(&match));
    km_buf_free(&match);
    ADD(f,"copy_cursor_word",km_copy_word_at(p,c->cx,c->cy)); ADD(f,"copy_cursor_line",km_copy_line_at(p,c->cy));
    ADD(f,"copy_cursor_hyperlink",km_link_at(c->screen,c->cx,c->cy));
}
const KmMode km_copy_mode={.name="copy-mode",.images=copy_images,.open=copy_open,.close=copy_close,.resize=copy_resize,.key_table=copy_key_table,
    .command=copy_command,.repeat=copy_repeat,.formats=copy_formats,.style_changed=copy_style_changed,.screen=copy_text_screen,.history=copy_position};
const KmMode km_view_mode={.name="view-mode",.open=view_open,.close=copy_close,.resize=copy_resize,.key_table=copy_key_table,
    .command=copy_command,.repeat=copy_repeat,.formats=copy_formats,.style_changed=copy_style_changed,.screen=copy_text_screen,.history=copy_position};

/* ---- output of commands */
static void draw_later(void *data) { copy_draw(data); }
static void add_line(Copy *c, const char *line, bool plain) {
    KmScreen *s=c->text; unsigned history=copy_history(c); const KmCell cell=KM_CELL_DEFAULT;
    if(c->written) { km_draw_set_cursor(s,0,-1); km_draw_line_feed(s,false,KM_COLOUR_DEFAULT); }
    c->written=true;
    if(plain) km_screen_put_text(s,&cell,line,0); else km_vt_feed(c->vt,line,strlen(line));
    c->oy+=copy_history(c)-history; /* the view stays */
    /* Below the view only the position changes, and there may be thousands of lines. */
    if(!c->oy) copy_draw(c); else if(!km_timer_running(&c->draw_timer)) km_timer_start(&c->draw_timer,0,draw_later,c);
}
void km_pane_view(KmPane *p, const char *line, bool plain) {
    if(p->mode!=&km_view_mode) km_mode_open(p,&km_view_mode,NULL,NULL,NULL);
    if(p->mode==&km_view_mode) add_line(p->mode_data,line,plain);
}
void km_client_view(KmClient *client, const char *text) {
    if(!client->session || !client->session->current) return;
    KmPane *p=client->session->current->window->active; char *copy=*text?km_strdup(text):NULL,*line=copy;
    if(p->mode!=&km_view_mode) km_mode_open(p,&km_view_mode,NULL,NULL,NULL); /* also for no text at all */
    for(char *next;line;line=next) { next=strchr(line,'\n'); if(next) *next++=0; km_pane_view(p,line,false); }
    km_free(copy);
}

/* ---- for others */
char *km_copy_word_at(KmPane *p, unsigned x, unsigned y) { const Copy *c=copy_of(p); return c?km_grid_word_at(copy_grid(c),x,copy_top(c)+y):NULL; }
char *km_copy_line_at(KmPane *p, unsigned y) { const Copy *c=copy_of(p); return c?km_grid_line_at(copy_grid(c),copy_top(c)+y):NULL; }
const KmScreen *km_copy_screen(const KmPane *p) { const Copy *c=copy_of(p); return c?c->screen:NULL; }
void km_copy_line_numbers(KmPane *p, bool on) {
    if(p->mode==&km_copy_mode) { Copy *c=p->mode_data; copy_set_numbers(c,on,false); copy_draw(c); }
}
void km_copy_page_up(KmPane *p, bool half) { Copy *c=copy_of(p); if(c) { copy_page_up(c,half); copy_draw(c); } }
void km_copy_page_down(KmPane *p, bool half, bool leave) {
    Copy *c=copy_of(p); if(!c) return;
    if(copy_page_down(c,half,leave)) km_mode_close(p); else copy_draw(c);
}
