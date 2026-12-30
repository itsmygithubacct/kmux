/* SPDX-License-Identifier: ISC */
/* How a popup moves, changes its size, takes keys and ends follows popup.c of tmux 3.8a:
 *
 * Copyright (c) 2020 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "overlay.h"
#include "buffers.h"
#include "cmd.h"
#include "program.h"
#include "prompt.h"
#include <signal.h>
#include <string.h>
#include <sys/wait.h>

/* There is an area for the program inside the border, or without one all of it is. */
typedef struct { unsigned x,y,cols,rows; } Area;
typedef struct {
    KmClient *client; KmItem *item; unsigned flags; int lines; char *title,*style,*border_style;
    KmScreen *screen,*picture; KmVt *vt; KmPalette palette;
    KmStream *io; pid_t pid; bool closed,reaped; int wait_status,status; /* as in KmPane; status is for the command that waits */
    Area now,wanted;                 /* wanted: without what a small terminal takes away */
    enum { STILL, MOVES, SIZES } drag; unsigned grip_x,grip_y; /* where in the popup the mouse holds it */
} Popup;
enum { BUTTONS=0xc3, RELEASED=3, MODIFIERS=4|8|16, META=8, MOVING=0x20, FIRST=0, THIRD=2, ANY_EXIT=KM_POPUP_CLOSE_ON_EXIT|KM_POPUP_CLOSE_ON_SUCCESS };
static const KmOverlayKind kind;

static bool bordered(const Popup *p) { return p->lines!=KM_BOX_NONE; }
static Area inside(const Popup *p) {
    Area a=p->now; if(!bordered(p)) return a;
    return (Area){a.x+1,a.y+1,a.cols>2?a.cols-2:0,a.rows>2?a.rows-2:0};
}

/* ---- The program */
static void on_reply(void *data, const void *bytes, size_t n) { Popup *p=data; if(p->io) km_stream_write(p->io,bytes,n); }
static void on_clipboard(void *data, const char *targets, const void *bytes, size_t n) {
    Popup *p=data; if(strcmp(km_options_choice(km_server.options,"set-clipboard"),"on")) return;
    if(p->client->tty) km_tty_clipboard(p->client->tty,targets,bytes,n);
    km_buffers_add(NULL,bytes,n);
}
static void on_clipboard_query(void *data, const char *targets, bool bel) {
    Popup *p=data; const KmBuffer *top=strcmp(km_options_choice(km_server.options,"get-clipboard"),"buffer")?NULL:km_buffers_top();
    if(top) km_vt_send_clipboard(p->vt,*targets,top->data,top->size,bel);
}
static void on_passthrough(void *data, const void *bytes, size_t n) { Popup *p=data; if(p->client->tty) km_tty_raw(p->client->tty,bytes,n); }
static const KmVtHost host={.reply=on_reply,.clipboard=on_clipboard,.clipboard_query=on_clipboard_query,.passthrough=on_passthrough};
static void apply_options(Popup *p) {
    KmVtOptions *o=km_vt_options(p->vt); const KmOptions *options=km_server.window_options;
    const char *extended=km_options_choice(km_server.options,"extended-keys");
    o->allow_rename=o->allow_title=o->scroll_on_clear=false; o->allow_alternate=true;
    o->allow_passthrough=strcmp(km_options_choice(options,"allow-passthrough"),"off")!=0;
    o->extended_keys=!strcmp(extended,"off")?0:!strcmp(extended,"always")?2:1;
    o->cursor_style=(uint8_t)km_options_number(options,"cursor-style");
    o->buffer_limit=(unsigned)km_options_number(km_server.options,"input-buffer-size");
    km_palette_from_options(&p->palette,options);
}
static void feed(void *data, KmBuf *input) {
    Popup *p=data; km_vt_feed(p->vt,km_buf_data(input),km_buf_length(input)); km_buf_clear(input);
    km_client_redraw(p->client); /* also under a prompt that keeps the panes still */
}
/* It has ended when its terminal is closed and its status is known. */
static void finish_if_ended(Popup *p) {
    if(!p->closed || !p->reaped) return;
    km_stream_free(p->io); p->io=NULL; p->pid=0;
    p->status=WIFEXITED(p->wait_status)?WEXITSTATUS(p->wait_status):WIFSIGNALED(p->wait_status)?WTERMSIG(p->wait_status):0;
    if(p->flags&KM_POPUP_CLOSE_ON_EXIT || (p->flags&KM_POPUP_CLOSE_ON_SUCCESS && !p->status)) km_overlay_close(p->client);
}
static void hung_up(void *data, int error) { Popup *p=data; (void)error; p->closed=true; finish_if_ended(p); }
static void reaped(void *data, int status) { Popup *p=data; p->reaped=true; p->wait_status=status; finish_if_ended(p); }
static const KmStreamCallbacks stream={.read=feed,.closed=hung_up};
static bool start(Popup *p, const KmPopupStart *how) {
    KmEnviron *environ=km_environ_for_programs(how->session); const char *shell=km_shell_for(how->session); Area a=inside(p);
    if(how->environ) km_environ_copy(how->environ,environ);
    /* An empty command is the shell itself, but not as a login shell. */
    bool none=!how->command_count || (how->command_count==1 && !*how->command[0]); KmStrings words={0};
    if(none) km_strings_add(&words,shell);
    for(unsigned i=0;i<how->command_count && !none;++i) km_strings_add(&words,how->command[i]);
    if(words.count==1 && !none) km_environ_set(environ,"SHELL",shell,false);
    const KmProgram program={.words=words.items,.count=words.count,.direct=none,.shell=shell,.folder=how->folder,.environ=environ,.cols=a.cols,.rows=a.rows};
    int fd=km_program_start(&program,&p->pid,NULL); km_environ_free(environ); km_strings_free(&words);
    if(fd<0) return false;
    p->io=km_stream_new(fd,fd,&stream,p); km_server_reaped(p->pid,reaped,p); return true;
}

/* ---- Place and size */
static void resize_program(Popup *p, bool reflow) {
    Area a=inside(p); if(!a.cols || !a.rows) return;
    km_screen_resize(p->screen,a.cols,a.rows,reflow); if(p->io) km_program_size(km_stream_fd(p->io),a.cols,a.rows,0,0);
}
static unsigned smaller(unsigned a, unsigned b) { return a<b?a:b; }
static void fit(KmClient *c, void *data) {
    Popup *p=data;
    p->now.cols=smaller(p->wanted.cols,c->cols); p->now.rows=smaller(p->wanted.rows,c->rows);
    p->now.x=smaller(p->wanted.x,c->cols-p->now.cols); p->now.y=smaller(p->wanted.y,c->rows-p->now.rows);
    resize_program(p,false);
}
static unsigned moved(unsigned mouse, unsigned grip, unsigned size, unsigned all) {
    return mouse<grip || size>=all?0:smaller(mouse-grip,all-size);
}
static void go_on(Popup *p, const KmMouse *m, unsigned button) {
    KmClient *c=p->client;
    if(!(button&MOVING)) { p->drag=STILL; return; }
    if(p->drag==MOVES) {
        p->now.x=p->wanted.x=moved(m->x,p->grip_x,p->now.cols,c->cols); p->now.y=p->wanted.y=moved(m->y,p->grip_y,p->now.rows,c->rows);
        p->grip_x=m->x-p->now.x; p->grip_y=m->y-p->now.y;
    } else {
        unsigned least=bordered(p)?3:1; if(m->x<p->now.x+least || m->y<p->now.y+least) return;
        p->now.cols=p->wanted.cols=m->x-p->now.x; p->now.rows=p->wanted.rows=m->y-p->now.y; resize_program(p,false);
    }
    km_client_redraw(c);
}

/* ---- Keys */
static void send_mouse(Popup *p, const KmMouse *m) {
    Area a=inside(p); KmBuf out={0}; km_mouse_encode(&out,m,m->x-a.x,m->y-a.y,p->screen->mode); /* on the border it is just outside */
    if(km_buf_length(&out)) km_stream_write(p->io,km_buf_data(&out),km_buf_length(&out));
    km_buf_free(&out);
}
static void on_mouse(Popup *p, const KmMouse *m) {
    unsigned button=m->release?RELEASED:m->button,held=m->last_button&BUTTONS; const Area a=p->now;
    if(p->drag!=STILL) { go_on(p,m,button); return; }
    if(m->x<a.x || m->y<a.y || m->x-a.x>=a.cols || m->y-a.y>=a.rows) return;
    bool left=m->x==a.x,right=m->x==a.x+a.cols-1,top=!left && !right && m->y==a.y,edge=left || right || top || m->y==a.y+a.rows-1;
    if(!bordered(p)) left=top=edge=false;
    if((button&(MODIFIERS|BUTTONS))==THIRD && (left || top)) return; /* nothing, not even a change of size */
    if((button&MODIFIERS)!=META && (!edge || m->last_button&MOVING)) { if(p->io) send_mouse(p,m); return; }
    if(!(button&MOVING)) return;
    if(held==FIRST) p->drag=MOVES; else if(held==THIRD) p->drag=SIZES;
    p->grip_x=m->last_x-a.x; p->grip_y=m->last_y-a.y;
}
/* A program that ends the popup itself must get Escape. */
static bool closes(const Popup *p, KmKey key) {
    if((!(p->flags&ANY_EXIT) || !p->io) && (key==27 || key==('c'|KM_KEY_CTRL))) return true;
    KmKey code=key&KM_KEY_CODE;
    return !p->io && p->flags&KM_POPUP_CLOSE_ON_KEY && code!=KM_KEY_PASTE_START && code!=KM_KEY_PASTE_END;
}
static bool on_key(KmClient *c, void *data, KmKey key, const KmMouse *m) {
    Popup *p=data; (void)c;
    if(km_key_is_mouse(key)) { if(m) on_mouse(p,m); return false; }
    if(closes(p,key)) return true;
    if(!p->io) return false;
    KmBuf out={0}; KmKeyTarget to={.mode=p->screen->mode,.extended_format=strcmp(km_options_choice(km_server.options,"extended-keys-format"),"csi-u")?1:2,
                                   .backspace=(KmKey)km_options_number(km_server.options,"backspace")};
    km_key_encode(&out,key,&to); if(km_buf_length(&out)) km_stream_write(p->io,km_buf_data(&out),km_buf_length(&out));
    km_buf_free(&out); return false;
}
/* The marks around it came as keys. */
static size_t on_paste(KmClient *c, void *data, const void *bytes, size_t n) {
    Popup *p=data; const char *text=bytes; size_t used=0;
    while(used<n && !closes(p,text[used]==3?'c'|KM_KEY_CTRL:(KmKey)(uint8_t)text[used])) ++used;
    bool ends=used<n; if(used && p->io) km_stream_write(p->io,text,used);
    if(ends) km_overlay_close(c);
    return ends?used+1:n;
}

/* ---- Drawing */
typedef struct { int32_t fg,bg,theme[KM_THEME_COLOURS]; bool bold_is_bright; const KmPalette *palette; } Look;
static int32_t shown(const Look *look, int32_t colour, bool bright) {
    for(int pass=0;pass<2;++pass) { /* an entry of the palette can name another one */
        int32_t found=km_palette_get(look->palette,bright && colour>=0 && colour<8?colour+90:colour); if(found!=KM_COLOUR_NONE) colour=found;
        if(colour>=0 && colour&KM_COLOUR_THEME && (colour&0xff)<KM_THEME_COLOURS) colour=look->theme[colour&0xff];
    }
    return colour;
}
static void colour(const Look *look, KmCell *c) {
    if(c->flags&KM_CELL_NOPALETTE) return;
    if(c->fg==KM_COLOUR_DEFAULT) c->fg=look->fg;
    if(c->bg==KM_COLOUR_DEFAULT) c->bg=look->bg;
    c->fg=shown(look,c->fg,look->bold_is_bright && c->attr&KM_ATTR_BRIGHT); c->bg=shown(look,c->bg,false); c->us=shown(look,c->us,false);
}
/* Where the blank end of a row starts. */
static unsigned blank_from(const KmScreen *s, unsigned row, unsigned cols) {
    KmCell cell;
    for(;cols;--cols) {
        km_grid_get(s->grid,cols-1,row,&cell);
        if(cell.bg!=KM_COLOUR_DEFAULT || cell.attr || cell.link || cell.flags&KM_CELL_PADDING || cell.size!=1 || *cell.text!=' ') break;
    }
    return cols;
}
/* The screen of the program, with its own colours, in the picture. ends_plain: the blank end of each row has no colour,
 * because tmux clears it together with a border that looks the same. */
static void copy_inside(Popup *p, KmScreen *to, const Look *look, bool ends_plain) {
    Area a=inside(p); unsigned x=a.x-p->now.x,y=a.y-p->now.y,first=km_grid_history(p->screen->grid),top=km_grid_history(to->grid); KmCell cell;
    for(unsigned j=0;j<a.rows;++j) for(unsigned i=0,plain=ends_plain?blank_from(p->screen,first+j,a.cols):a.cols;i<a.cols;++i) {
        km_grid_get(p->screen->grid,i,first+j,&cell); if(j>=p->screen->rows || i>=p->screen->cols) cell=KM_CELL_DEFAULT;
        colour(look,&cell);
        if(i>=plain) cell=KM_CELL_DEFAULT;
        if(cell.flags&KM_CELL_PADDING) km_grid_set_padding(to->grid,x+i,top+y+j,cell.bg); else km_grid_set(to->grid,x+i,top+y+j,&cell);
    }
    ++to->revision;
}
static void draw(KmClient *c, void *data, KmOverlayPicture *out) {
    Popup *p=data; const KmScope scope=km_scope(c,NULL,NULL,NULL); KmOptions *options=c->session->current->window->options;
    KmCell border=km_box_style(options,"popup-border-style",&scope,p->border_style),plain=km_box_style(options,"popup-style",&scope,p->style);
    border.attr=0;
    Look look={.fg=plain.fg==KM_COLOUR_DEFAULT?p->palette.fg:plain.fg,.bg=plain.bg==KM_COLOUR_DEFAULT?p->palette.bg:plain.bg,
               .bold_is_bright=!c->tty || !km_tty_has_capability(c->tty,"Nobr"),.palette=&p->palette};
    km_client_theme_colours(c,look.theme);
    km_screen_free(p->picture); KmScreen *s=p->picture=km_screen_new(p->now.cols,p->now.rows,0);
    km_links_free(s->links); s->links=km_links_ref(p->screen->links); /* so that the numbers in the cells stay right */
    Area a=inside(p);
    if(bordered(p) && a.cols && a.rows) km_box_draw(s,0,0,p->now.cols,p->now.rows,p->lines,&border,p->title);
    if(a.cols && a.rows) copy_inside(p,s,&look,p->lines==KM_BOX_PADDED && border.bg==KM_COLOUR_DEFAULT);
    *out=(KmOverlayPicture){.screen=s,.x=(int)p->now.x,.y=(int)p->now.y,.inside=p->screen,.inside_x=(int)a.x,.inside_y=(int)a.y};
}

/* ---- Opening, changing and closing */
static void popup_free(Popup *p) {
    if(p->io && !p->reaped) kill(p->pid,SIGTERM);
    km_server_reaped_cancel(p); km_stream_free(p->io); km_vt_free(p->vt); km_screen_free(p->screen); km_screen_free(p->picture); km_palette_free(&p->palette);
    km_free(p->title); km_free(p->style); km_free(p->border_style); km_client_unref(p->client); km_free(p);
}
static void on_release(KmClient *c, void *data) {
    Popup *p=data; KmItem *item=p->item; int status=p->status; (void)c;
    popup_free(p); if(!item) return;
    if(item->client && !item->client->session) item->client->exit_status=status;
    km_item_continue(item);
}
static const KmOverlayKind kind={.draw=draw,.key=on_key,.paste=on_paste,.resize=fit,.release=on_release};

static char *copy(const char *text) { return text?km_strdup(text):NULL; }
bool km_popup_open(KmClient *c, const KmPopupStart *how) {
    const KmOptions *options=how->session->current->window->options;
    int lines=how->lines==KM_BOX_DEFAULT?(int)km_options_number(options,"popup-border-lines"):how->lines; unsigned least=lines==KM_BOX_NONE?1:3;
    if(how->cols<least || how->rows<least || how->cols>c->cols || how->rows>c->rows) return false;
    Popup *p=km_alloc(sizeof(*p)); p->client=km_client_ref(c); p->item=how->item; p->flags=how->flags; p->lines=lines; p->status=128+SIGHUP;
    p->title=copy(how->title); p->style=copy(how->style); p->border_style=copy(how->border_style);
    p->now=p->wanted=(Area){how->x,how->y,how->cols,how->rows}; p->palette=KM_PALETTE_DEFAULT;
    Area a=inside(p); p->screen=km_screen_new(a.cols,a.rows,0); p->vt=km_vt_new(p->screen,&p->palette,&host,p); apply_options(p);
    if(!start(p,how)) { popup_free(p); return false; }
    km_overlay_open(c,&kind,p); return true;
}
bool km_popup_present(const KmClient *c) { return c->overlay && c->overlay->kind==&kind; }
static void replace(char **text, const char *with) { if(!with) return; km_free(*text); *text=km_strdup(with); }
void km_popup_change(KmClient *c, const char *title, const char *style, const char *border_style, int lines, int flags) {
    if(!km_popup_present(c)) return;
    Popup *p=c->overlay->data; replace(&p->title,title); replace(&p->style,style); replace(&p->border_style,border_style);
    if(lines!=KM_BOX_DEFAULT) { bool other=(lines==KM_BOX_NONE)!=(p->lines==KM_BOX_NONE); p->lines=lines; if(other) resize_program(p,true); }
    if(flags!=-1) p->flags=(unsigned)flags;
    km_client_redraw(c);
}
