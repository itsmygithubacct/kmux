/* SPDX-License-Identifier: ISC */
/* Panes: starting, feeding and ending programs, following spawn.c and window.c of tmux 3.8a.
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
#define _GNU_SOURCE
#include "control.h"
#include "editor.h"
#include "events.h"
#include "graphics.h"
#include "mode.h"
#include "model.h"
#include "prompt.h"
#include "queue.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <paths.h>
#include <pty.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

static uint32_t next_pane;
static KmList all_panes; /* by number */

KmPane *km_pane_by_id(uint32_t id) {
    size_t low=0,high=all_panes.count;
    while(low<high) {
        size_t middle=(low+high)/2; KmPane *p=all_panes.items[middle];
        if(p->id==id) return p;
        if(p->id<id) low=middle+1; else high=middle;
    }
    return NULL;
}
KmScreen *km_pane_shown(const KmPane *p) { return p->mode_screen?p->mode_screen:p->screen; }
void km_pane_redraw(KmPane *p) { if(p->window) km_window_redraw(p->window); }

/* What the program's terminal reports. */
static void on_reply(void *data, const void *bytes, size_t n) { KmPane *p=data; if(p->io) km_stream_write(p->io,bytes,n); }
static void command_event(KmPane *p, const char *event) {
    KmFormat *f=km_event_details(); int64_t end=p->command_running?km_time():p->command_end; KmScope at;
    if(p->command_status!=-1) km_format_add(f,"hook_command_status","%d",p->command_status);
    if(p->command_start) {
        km_format_add_time(f,"hook_command_start_time",p->command_start);
        km_format_add(f,"hook_command_duration","%lld",(long long)(end>p->command_start?end-p->command_start:0));
    }
    if(p->command_end) km_format_add_time(f,"hook_command_end_time",p->command_end);
    km_notify_with(event,km_target_from_pane(p,&at)?at.session:NULL,p->window,p,NULL,f);
}
static void on_event(void *data, KmVtEvent event, int value) {
    KmPane *p=data; KmWindow *w=p->window;
    switch(event) {
    case KM_VT_BELL: km_notify("pane-bell",NULL,w,p,NULL); km_window_alert(w,KM_ALERT_BELL); break;
    case KM_VT_TITLE: {
        KmFormat *f=km_event_details(); km_format_add(f,"hook_new_title","%s",p->screen->title?p->screen->title:"");
        km_notify_with("pane-title-changed",NULL,w,p,NULL,f); km_window_redraw_status(w); break; }
    case KM_VT_PATH: km_window_redraw_status(w); break;
    case KM_VT_SYNC_START:
        p->synchronising=true; break; /* the parser ends it after a second if the program does not */
    case KM_VT_SYNC_END:
        p->synchronising=false; km_pane_redraw(p);
        for(size_t i=0;i<km_server.clients.count;++i) {
            KmClient *c=km_server.clients.items[i]; if(c->session && c->session->current && c->session->current->window==w) c->together=true;
        }
        break;
    case KM_VT_ALTERNATE: /* a pane on the alternate screen has no scroll bar, so its size changes */
        if(!strcmp(km_options_choice(w->options,"pane-scrollbars"),"on")) km_window_apply_layout(w);
        break;
    /* Shells with OSC 133 say where a prompt is and when a command starts and ends. */
    case KM_VT_PROMPT: p->prompt_time=km_time(); km_notify("pane-shell-prompt",NULL,w,p,NULL); break;
    case KM_VT_COMMAND_START:
        p->command_start=km_time(); p->command_end=0; p->command_running=true; p->command_status=-1;
        command_event(p,"pane-command-started"); break;
    case KM_VT_COMMAND_END:
        p->command_end=km_time(); p->command_running=false; p->command_status=value; command_event(p,"pane-command-finished"); break;
    case KM_VT_MODES: {
        bool wanted=(p->screen->mode&KM_MODE_THEME_UPDATES)!=0;
        if(wanted && !p->theme_updates) { p->theme=km_pane_theme(p); p->style_changed=false; }
        p->theme_updates=wanted; break; }
    case KM_VT_COLOURS: p->style_changed=true; break;
    case KM_VT_PROGRESS: break;
    }
}
static void on_rename(void *data, const char *name) {
    KmPane *p=data;
    if(*name) { km_window_set_name(p->window,name,true); return; }
    /* An empty name gives the window back to automatic-rename. */
    char *error=NULL; km_options_unset(p->window->options,"automatic-rename",&error); km_free(error);
    p->window->fixed_name=false; km_window_check_name(p->window);
}
static void on_clipboard(void *data, const char *targets, const void *bytes, size_t n) {
    km_pane_clipboard(data,targets,bytes,n);
}
static void on_passthrough(void *data, const void *bytes, size_t n) {
    KmPane *p=data; bool all=!strcmp(km_options_choice(p->options,"allow-passthrough"),"all");
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i];
        if(!c->tty || !c->session) continue;
        bool seen=c->session->current && c->session->current->window==p->window;
        if(seen || (all && km_window_place_in(p->window,c->session))) km_tty_raw(c->tty,bytes,n);
    }
}
static void on_clipboard_query(void *data, const char *targets, bool bel) { km_pane_clipboard_query(data,targets,bel); }
static bool on_query(void *data, const char *what, unsigned index, bool bel) { return km_pane_answer(data,what,index,bel); }
static void on_graphics(void *data, char kind, const void *bytes, size_t n) { km_pane_graphics(data,kind,bytes,n); }
static const KmVtHost host={.reply=on_reply,.graphics=on_graphics,.event=on_event,.rename=on_rename,.clipboard=on_clipboard,
                            .passthrough=on_passthrough,.query=on_query,.clipboard_query=on_clipboard_query};

/* Colours and theme. window-active-style gives what it has, window-style the rest, then the program's own colours. */
KmPaneStyle km_pane_style(const KmPane *p) {
    const KmScope alone={.pane=(KmPane *)p}; KmStyle style; km_options_style(p->options,"window-style",&alone,&style);
    KmPaneStyle s={style.cell.fg,style.cell.bg,style.dim};
    if(s.fg==KM_COLOUR_DEFAULT) s.fg=p->palette.fg;
    if(s.bg==KM_COLOUR_DEFAULT) s.bg=p->palette.bg;
    if(p->window->active!=p) return s;
    km_options_style(p->options,"window-active-style",&alone,&style); s.dim=style.dim;
    if(style.cell.fg!=KM_COLOUR_DEFAULT) s.fg=style.cell.fg; else if(p->palette.fg!=KM_COLOUR_DEFAULT) s.fg=p->palette.fg;
    if(style.cell.bg!=KM_COLOUR_DEFAULT) s.bg=style.cell.bg; else if(p->palette.bg!=KM_COLOUR_DEFAULT) s.bg=p->palette.bg;
    return s;
}
/* A control client can say what it is, then the style of the pane, then a terminal that shows it. */
int32_t km_pane_background(const KmPane *p) {
    int32_t bg=p->control_bg; if(bg!=KM_COLOUR_NONE) return bg;
    bg=km_pane_style(p).bg; if(!km_colour_is_default(bg)) return bg;
    for(size_t i=0;i<km_server.clients.count;++i) {
        const KmClient *c=km_server.clients.items[i]; if(!c->session || c->bg==KM_COLOUR_NONE || !km_window_place_in(p->window,c->session)) continue;
        return c->bg;
    }
    return KM_COLOUR_NONE;
}
int km_pane_theme(const KmPane *p) {
    bool light=false,dark=false;
    for(size_t i=0;i<km_server.clients.count;++i) {
        const KmClient *c=km_server.clients.items[i]; if(!c->session || !km_window_place_in(p->window,c->session)) continue;
        light=light || c->theme==KM_THEME_LIGHT; dark=dark || c->theme==KM_THEME_DARK;
    }
    if(light!=dark) return light?KM_THEME_LIGHT:KM_THEME_DARK;
    int guess=km_colour_is_light(km_pane_background(p));
    return guess<0?KM_THEME_UNKNOWN:guess?KM_THEME_LIGHT:KM_THEME_DARK;
}
void km_panes_tell_theme(void) {
    for(size_t i=0;i<km_server.windows.count;++i) {
        const KmList *panes=&((KmWindow *)km_server.windows.items[i])->panes;
        for(size_t n=0;n<panes->count;++n) {
            KmPane *p=panes->items[n]; if(!p->style_changed) continue;
            p->style_changed=false; if(!(p->screen->mode&KM_MODE_THEME_UPDATES) || p->closed || p->dead) continue;
            int theme=km_pane_theme(p); if(theme==p->theme) continue;
            p->theme=theme; if(theme!=KM_THEME_UNKNOWN) km_vt_send_theme(p->vt,theme==KM_THEME_LIGHT);
        }
    }
}

/* Clients with a message or prompt that freezes the panes see it later. */
static void redraw_output(KmPane *p) {
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i];
        if(c->session && c->session->current && c->session->current->window==p->window && !km_client_frozen(c)) km_client_redraw(c);
    }
}
static void feed(void *data, KmBuf *input) {
    KmPane *p=data; size_t n=km_buf_length(input); const uint8_t *bytes=km_buf_data(input);
    if(!n) return;
    if(p->pipe && p->pipe_out) km_stream_write(p->pipe,bytes,n);
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i]; if(c->control && c->session) km_control_output(c,p,bytes,n);
    }
    p->output_bytes+=n; p->activity_time=km_time(); if(p->mode) p->unseen=true;
    km_notify("pane-activity",NULL,p->window,p,NULL);
    km_vt_feed(p->vt,bytes,n); km_buf_consume(input,n);
    if(p->mode && p->mode->output) p->mode->output(p);
    km_window_alert(p->window,KM_ALERT_ACTIVITY); km_window_check_name(p->window);
    if(!p->synchronising) redraw_output(p);
}
static void finish_if_ended(KmPane *p) {
    if(p->dead || !p->closed) return;
    if(p->waiter && !p->reaped) return;
    if(p->pipe && km_stream_pending(p->pipe)) return;
    km_pane_close(p);
}
/* pipe-pane. */
static void pipe_read(void *data, KmBuf *input) {
    KmPane *p=data;
    if(p->io) km_stream_write(p->io,km_buf_data(input),km_buf_length(input));
    km_buf_consume(input,km_buf_length(input));
}
static void pipe_ignore(void *data, KmBuf *input) { (void)data; km_buf_consume(input,km_buf_length(input)); }
static void pipe_drained(void *data) { finish_if_ended(data); }
static void pipe_closed(void *data, int error) { (void)error; km_pane_set_pipe(data,-1,false,false); }
bool km_pane_set_pipe(KmPane *p, int fd, bool in, bool out) {
    static const KmStreamCallbacks takes={.read=pipe_read,.drained=pipe_drained,.closed=pipe_closed},
                                   only_gives={.read=pipe_ignore,.drained=pipe_drained,.closed=pipe_closed};
    uint32_t id=p->id;
    km_stream_free(p->pipe); p->pipe=NULL; p->pipe_out=out;
    if(fd>=0) { p->pipe=km_stream_new(fd,fd,in?&takes:&only_gives,p); return true; }
    finish_if_ended(p);
    return km_pane_by_id(id)==p;
}
static void hung_up(void *data, int error) { KmPane *p=data; (void)error; p->closed=true; finish_if_ended(p); }
static const KmStreamCallbacks stream_callbacks={.read=feed,.closed=hung_up};
static void reaped(void *data, int status) {
    KmPane *p=data; km_editor_exited(p,status);
    /* Background programs can hold the PTY open, but the pane belongs to the first one. */
    if(p->io) { uint32_t id=p->id; km_stream_drain(p->io); if(km_pane_by_id(id)!=p) return; }
    km_pane_exited(p,status);
}
void km_pane_exited(KmPane *p, int status) {
    uint32_t id=p->id;
    p->exit_status=status; p->reaped=true; p->closed=true; p->pid=0;
    if(p->waiter) {
        KmItem *item=p->waiter; p->waiter=NULL;
        if(item->client && !item->client->session) item->client->exit_status=WIFEXITED(status)?WEXITSTATUS(status):128+WTERMSIG(status);
        km_item_continue(item);
    }
    if(km_pane_by_id(id)==p) finish_if_ended(p);
}
static void draw_ended(KmPane *p) {
    const char *format=km_options_string(p->options,"remain-on-exit-format");
    p->screen->mode&=~(uint32_t)KM_MODE_CURSOR;
    if(!*format) return;
    KmScope scope=km_scope(NULL,NULL,NULL,p); char *text=km_format_text(&scope,format); KmCell cell=KM_CELL_DEFAULT;
    p->screen->top=0; p->screen->bottom=p->screen->rows-1;
    km_screen_scroll(p->screen,1,KM_COLOUR_DEFAULT); km_screen_move(p->screen,0,(int)p->screen->rows-1);
    km_styled_draw(p->screen,&cell,p->screen->cols,text,NULL,false); km_free(text);
}
static void ended(KmPane *p, const char *event) {
    KmFormat *f=km_event_details(); int status=p->exit_status;
    if(WIFEXITED(status)) km_format_add(f,"hook_exit_status","%d",WEXITSTATUS(status));
    else if(WIFSIGNALED(status)) km_format_add(f,"hook_exit_signal","%d",WTERMSIG(status));
    km_format_add(f,"hook_exit_success","%d",status==0);
    km_notify_with(event,NULL,p->window,p,NULL,f);
}
void km_pane_close(KmPane *p) {
    km_stream_free(p->io); p->io=NULL;
    km_stream_free(p->pipe); p->pipe=NULL;
    if(!p->reaped) { p->closed=true; return; } /* the exit status comes soon, or the program lives on without its terminal */
    const char *keep=km_options_choice(p->options,"remain-on-exit");
    bool failed=!WIFEXITED(p->exit_status) || WEXITSTATUS(p->exit_status);
    if(strcmp(keep,"off") && (failed || !strstr(keep,"failed"))) {
        if(p->dead) return;
        p->dead=true; p->dead_time=km_time();
        ended(p,"pane-died"); draw_ended(p); km_pane_redraw(p);
        return;
    }
    ended(p,"pane-exited");
    km_window_remove_pane(p->window,p);
}
void km_pane_free(KmPane *p) {
    if(!p) return;
    if(km_server.marked==p) { km_server.marked=NULL; km_server.marked_place=NULL; }
    if(p->waiter) {
        KmItem *item=p->waiter; p->waiter=NULL;
        if(item->client && !item->client->session) item->client->exit_status=128+SIGHUP;
        km_item_continue(item);
    }
    km_prompt_free(p->prompt); p->prompt=NULL;
    km_editor_pane_gone(p);
    km_mode_close_all(p); km_server_reaped_cancel(p); km_timer_stop(&p->bar.timer);
    km_style_ranges_free(&p->border_ranges);
    /* Closing the PTY sends SIGHUP to its foreground programs. */
    km_stream_free(p->io); km_stream_free(p->pipe); km_vt_free(p->vt); km_screen_free(p->screen);
    km_palette_free(&p->palette); km_options_free(p->options); km_strings_free(&p->command);
    km_list_remove(&all_panes,p);
    km_free(p->shell); km_free(p->start_path); km_free(p->search); km_free(p);
}

/* Making one. */
void km_pane_options(KmPane *p) {
    KmVtOptions *o=km_vt_options(p->vt);
    o->allow_rename=km_options_number(p->options,"allow-rename")!=0;
    o->allow_title=km_options_number(p->options,"allow-set-title")!=0;
    o->allow_alternate=km_options_number(p->options,"alternate-screen")!=0;
    o->allow_passthrough=strcmp(km_options_choice(p->options,"allow-passthrough"),"off")!=0;
    const char *extended=km_options_choice(km_server.options,"extended-keys");
    o->extended_keys=!strcmp(extended,"off")?0:!strcmp(extended,"always")?2:1;
    o->scroll_on_clear=km_options_number(p->options,"scroll-on-clear")!=0;
    o->cursor_style=(uint8_t)km_options_number(p->options,"cursor-style");
    o->buffer_limit=(unsigned)km_options_number(km_server.options,"input-buffer-size");
    o->cell_width=p->window->cell_width; o->cell_height=p->window->cell_height;
    const KmOption *colours=km_options_get(p->options,"pane-colours"); int32_t table[256]; bool any=false;
    for(size_t i=0;i<KM_COUNT(table);++i) table[i]=KM_COLOUR_NONE;
    for(const char *key=colours?km_option_next(colours,NULL):NULL;key;key=km_option_next(colours,key)) {
        int64_t i; if(km_number(key,0,255,&i,NULL)) { table[i]=(int32_t)km_option_item_number(colours,key,KM_COLOUR_NONE); any=true; }
    }
    km_palette_set_defaults(&p->palette,any?table:NULL);
    p->style_changed=true;
}
static KmPane *pane_new(KmWindow *w, unsigned cols, unsigned rows, unsigned history) {
    KmPane *p=km_alloc(sizeof(*p));
    p->id=next_pane++; p->window=w; p->options=km_options_new(w->options); p->cols=cols; p->rows=rows;
    p->screen=km_screen_new(cols,rows,history); p->palette=KM_PALETTE_DEFAULT;
    p->vt=km_vt_new(p->screen,&p->palette,&host,p); p->control_fg=p->control_bg=KM_COLOUR_NONE;
    p->activity_time=km_time(); km_list_add(&all_panes,p); km_pane_options(p);
    char name[HOST_NAME_MAX+1]=""; gethostname(name,sizeof(name)-1); km_screen_set_title(p->screen,name);
    return p;
}
static void tell_size(KmPane *p) {
    if(!p->io) return;
    KmWindow *w=p->window;
    struct winsize size={.ws_row=(unsigned short)p->rows,.ws_col=(unsigned short)p->cols,
                         .ws_xpixel=(unsigned short)(p->cols*w->cell_width),.ws_ypixel=(unsigned short)(p->rows*w->cell_height)};
    int fd=km_stream_fd(p->io); if(fd>=0) ioctl(fd,TIOCSWINSZ,&size);
}
void km_pane_place(KmPane *p, int x, int y, unsigned cols, unsigned rows, bool floating) {
    p->x=x; p->y=y; p->floating=floating;
    if(!cols) cols=1;
    if(!rows) rows=1;
    if(cols==p->cols && rows==p->rows) return;
    unsigned old_cols=p->cols,old_rows=p->rows; p->cols=cols; p->rows=rows;
    /* Only the main screen wraps its lines again; a full-screen program redraws itself. */
    km_screen_resize(p->screen,cols,rows,p->screen->saved_grid==NULL);
    if(p->mode && p->mode->resize) p->mode->resize(p,cols,rows);
    tell_size(p);
    km_notify_with("pane-resized",NULL,p->window,p,NULL,km_event_sizes(cols,rows,old_cols,old_rows));
}
KmEnviron *km_environ_for_programs(const KmSession *s) {
    KmEnviron *e=km_environ_new(); km_environ_copy(km_server.environ,e);
    if(s) km_environ_copy(s->environ,e);
    km_environ_set(e,"TERM",km_options_string(km_server.options,"default-terminal"),false);
    /* Programs look for these to know what the terminal can do, and kmux can do the same. */
    km_environ_set(e,"TERM_PROGRAM","tmux",false); km_environ_set(e,"TERM_PROGRAM_VERSION",KMUX_TMUX_VERSION,false);
    km_environ_set(e,"COLORTERM","truecolor",false);
    km_environ_clear(e,"LISTEN_PID"); km_environ_clear(e,"LISTEN_FDS"); km_environ_clear(e,"LISTEN_FDNAMES");
    char *here=km_printf("%s,%ld,%d",km_server.socket_path,(long)getpid(),s?(int)s->id:-1);
    km_environ_set(e,"TMUX",here,false); km_free(here);
    return e;
}
static const char *home_folder(void) {
    const char *home=getenv("HOME"); if(home && *home) return home;
    struct passwd *pw=getpwuid(getuid()); return pw?pw->pw_dir:NULL;
}
static bool usable_shell(const char *path) {
    const char *base=strrchr(path,'/');
    /* kmux as its own shell would start itself for ever. */
    return *path=='/' && access(path,X_OK)==0 && strcmp(base+1,"kmux");
}
static _Noreturn void run_program(KmPane *p, const KmSession *s, KmEnviron *environ, const char *folder) {
    struct termios now;
    if(folder) km_environ_set(environ,"PWD",folder,false);
    if(tcgetattr(0,&now)<0) _exit(1);
    if(s->termios) memcpy(now.c_cc,s->termios->c_cc,sizeof(now.c_cc));
    KmKey erase=(KmKey)km_options_number(km_server.options,"backspace");
    now.c_cc[VERASE]=erase>=0x7f?0177:(cc_t)erase; now.c_iflag|=IUTF8;
    if(tcsetattr(0,TCSANOW,&now)<0) _exit(1);
    km_signals_reset(); closefrom(3);
    char **vector=km_environ_vector(environ);
    clearenv(); for(char **v=vector;*v;++v) putenv(*v);
    if(p->command.count>1) { execvp(p->command.items[0],p->command.items); _exit(1); }
    const char *base=strrchr(p->shell,'/'); base=base && base[1]?base+1:p->shell;
    if(p->command.count) execl(p->shell,base,"-c",p->command.items[0],(char *)NULL);
    else { char *login=km_printf("-%s",base); execl(p->shell,login,(char *)NULL); }
    _exit(1);
}
/* Starts the program in a pane that has a place and a size. */
static bool start(KmPane *p, const KmSpawn *how, bool again, char **error) {
    KmSession *s=how->session; KmClient *c=how->asked;
    if(how->command_count) {
        KmStrings words={0};
        for(unsigned i=0;i<how->command_count;++i) km_strings_add(&words,how->command[i]);
        km_strings_free(&p->command); p->command=words;
    } else if(!again) {
        const char *command=km_options_string(s->options,"default-command");
        if(*command) km_strings_add(&p->command,command);
    }
    if(how->cwd) {
        char *full=*how->cwd=='/'?km_strdup(how->cwd):
            km_printf("%s%s%s",km_client_folder(c,s),*how->cwd?"/":"",how->cwd);
        km_free(p->start_path); p->start_path=full;
    } else if(!again || !p->start_path) { km_free(p->start_path); p->start_path=km_strdup(km_client_folder(c,s)); }
    KmEnviron *e=km_environ_for_programs(s);
    if(how->environ) km_environ_copy(how->environ,e);
    char number[16]; snprintf(number,sizeof(number),"%%%u",p->id); km_environ_set(e,"TMUX_PANE",number,false);
    /* "kmux new program" finds the program where the caller would. */
    if(c && !c->session && km_environ_get(c->environ,"PATH")) km_environ_set(e,"PATH",km_environ_get(c->environ,"PATH"),false);
    if(!km_environ_find(e,"PATH",NULL,NULL)) km_environ_set(e,"PATH",_PATH_DEFPATH,false);
    if(!again || !p->shell) {
        const char *shell=km_options_string(s->options,"default-shell");
        km_free(p->shell); p->shell=km_strdup(usable_shell(shell)?shell:_PATH_BSHELL);
    }
    km_environ_set(e,"SHELL",p->shell,false);
    p->empty=how->empty; p->dead=p->closed=p->reaped=false; p->exit_status=0;
    if(how->empty) { *p->tty=0; p->screen->mode&=~(uint32_t)KM_MODE_CURSOR; p->screen->mode|=KM_MODE_CRLF; km_environ_free(e); return true; }

    int back=open(".",O_PATH|O_DIRECTORY|O_CLOEXEC); const char *folder=NULL,*home=home_folder();
    const char *places[]={p->start_path,home,"/"};
    for(size_t i=0;i<KM_COUNT(places) && !folder;++i) if(places[i] && !chdir(places[i])) folder=places[i];
    struct winsize size={.ws_row=(unsigned short)p->rows,.ws_col=(unsigned short)p->cols,
        .ws_xpixel=(unsigned short)(p->cols*p->window->cell_width),.ws_ypixel=(unsigned short)(p->rows*p->window->cell_height)};
    sigset_t all,old; sigfillset(&all); sigprocmask(SIG_BLOCK,&all,&old);
    int fd=-1; pid_t pid=forkpty(&fd,p->tty,NULL,&size);
    if(!pid) run_program(p,s,e,folder);
    int saved=errno; sigprocmask(SIG_SETMASK,&old,NULL);
    if(back>=0) { if(fchdir(back)<0 && chdir("/")<0) km_log("cannot go back to the first folder"); close(back); }
    km_environ_free(e);
    if(pid<0) { *error=km_printf("fork failed: %s",strerror(saved)); return false; }
    p->pid=pid; p->io=km_stream_new(fd,fd,&stream_callbacks,p);
    km_server_reaped(pid,reaped,p);
    return true;
}
static void created(KmPane *p, const KmSpawn *how, KmSession *s, bool again) {
    KmFormat *f=km_event_details(); KmBuf line={0};
    for(size_t i=0;i<p->command.count;++i) { if(i) km_buf_add_string(&line," "); km_buf_add_string(&line,p->command.items[i]); }
    km_format_add(f,"hook_pane_command","%s",km_buf_length(&line)?km_buf_string(&line):p->shell?p->shell:""); km_buf_free(&line);
    if(p->start_path) km_format_add(f,"hook_pane_current_path","%s",p->start_path);
    km_format_add(f,"hook_created_empty","%d",how->empty); km_format_add(f,"hook_created_respawn","%d",again);
    km_notify_with("pane-created",s,p->window,p,NULL,f);
}
KmWinlink *km_spawn_window(const KmSpawn *how, char **error) {
    KmSession *s=how->session; int index=how->index; bool detached=how->detached; KmWinlink *replaced=NULL;
    if(index>=0 && (replaced=km_session_place(s,index)) && !how->kill) { *error=km_printf("index %d in use",index); return NULL; }
    unsigned cols,rows,cell_w,cell_h; km_window_default_size(how->client,s,&cols,&rows,&cell_w,&cell_h);
    if(how->cols) { cols=how->cols; rows=how->rows; }
    KmWindow *w=km_window_new(cols,rows); if(cell_w && cell_h) { w->cell_width=cell_w; w->cell_height=cell_h; }
    w->latest=how->client;
    KmPane *p=pane_new(w,cols,rows,(unsigned)km_options_number(s->options,"history-limit"));
    km_list_add(&w->panes,p); w->layout=km_layout_new(cols,rows,p->id); km_window_apply_layout(w);
    if(!start(p,how,false,error)) { km_window_unref(w); return NULL; }
    if(how->name) { km_free(w->name); w->name=km_strdup(how->name); w->fixed_name=true; km_options_set_number(w->options,"automatic-rename",0); }
    else {
        KmBuf line={0};
        for(size_t i=0;i<p->command.count;++i) { if(i) km_buf_add_string(&line," "); km_buf_add_string(&line,p->command.items[i]); }
        km_free(w->name); w->name=km_window_name_from(p->command.count?km_buf_string(&line):p->shell); km_buf_free(&line);
    }
    /* The one that is replaced goes only now, so the session never becomes empty. */
    KmWinlink *place;
    if(replaced) {
        if(s->current==replaced) detached=false;
        replaced->index=-1; place=km_session_link(s,w,index,error);
        if(place && s->current==replaced) s->current=NULL;
        KmWindow *old=km_window_ref(replaced->window); km_list_remove(&s->last,replaced);
        km_session_unlink(s,replaced); km_window_unref(old);
    } else place=km_session_link(s,w,index,error);
    km_window_select_pane(w,p); km_window_unref(w); /* the place holds it now */
    if(!place) return NULL;
    if(!s->current) { s->current=place; detached=false; }
    if(!detached) km_session_select(s,place);
    created(p,how,s,false); km_notify("window-created",NULL,w,NULL,NULL); km_notify("window-linked",s,w,NULL,NULL);
    km_group_synchronise(s); km_session_redraw(s);
    return place;
}
KmPane *km_spawn_pane(const KmSpawn *how, char **error) {
    KmWindow *w=how->place->window; KmPane *beside=how->beside?how->beside:w->active;
    bool zoomed=km_window_unzoom(w); unsigned id=next_pane;
    if(how->floating && !how->cols) {
        if(!km_layout_split_floating(w->layout,beside->id,id,how->split,how->split_flags,how->borderless,w->modal?w->modal->id:KM_PANE_NONE)) {
            *error=km_strdup("no space for a new pane");
            if(zoomed) km_window_zoom(w,w->active);
            return NULL;
        }
    } else if(how->floating) {
        KmPlace place={id,how->x,how->y,how->cols,how->rows,true};
        km_layout_add_floating(w->layout,beside->id,&place,how->split_flags,w->modal?w->modal->id:KM_PANE_NONE);
    } else if(!km_layout_split(w->layout,beside->id,id,how->split,how->size,how->split_flags)) {
        *error=km_strdup(beside->floating?"can't split a floating pane":"no space for a new pane");
        if(zoomed) km_window_zoom(w,w->active);
        return NULL;
    }
    KmPane *p=pane_new(w,w->cols,w->rows,(unsigned)km_options_number(how->session->options,"history-limit"));
    km_list_add(&w->panes,p); p->over_zoom=how->over_zoom; km_window_apply_layout(w); /* which puts it in order */
    if(!start(p,how,false,error)) { km_window_remove_pane(w,p); return NULL; }
    if(how->modal) { w->modal=NULL; km_window_focus_pane(w,p); w->modal=p; }
    else if(!how->detached && !w->modal) km_window_select_pane(w,p);
    if(how->zoom || (zoomed && how->floating && how->over_zoom)) km_window_zoom(w,how->floating && w->last.count?w->last.items[0]:p);
    created(p,how,how->session,false); km_window_redraw(w); km_notify("window-layout-changed",NULL,w,NULL,NULL);
    return p;
}
bool km_pane_respawn(KmPane *p, const KmSpawn *how, bool kill, char **error) {
    if(p->io && !kill) {
        *error=km_printf("pane %s:%d.%d still active",how->session->name,how->place->index,km_window_pane_index(p->window,p));
        return false;
    }
    km_server_reaped_cancel(p); km_stream_free(p->io); p->io=NULL; p->pid=0;
    km_mode_close_all(p); km_screen_reset(p->screen); km_grid_clear_history(p->screen->grid); km_vt_reset(p->vt,true);
    p->output_bytes=0; km_control_forget_output(p);
    if(!start(p,how,true,error)) return false;
    created(p,how,how->session,true); km_pane_redraw(p); return true;
}

/* Input. */
static bool send_key(KmPane *p, KmKey key, const KmMouse *m) {
    KmBuf out={0}; bool known=true; const KmScreen *s=p->screen;
    if(km_key_is_mouse(key)) {
        if(m && m->valid) {
            int x=(int)m->x+(int)m->offset_x-p->x,y=(int)m->y+(int)m->offset_y-p->y;
            if(m->status_at==0) y-=(int)m->status_lines;
            if(x>=0 && y>=0 && x<(int)p->cols && y<(int)p->rows) km_mouse_encode(&out,m,(unsigned)x,(unsigned)y,s->mode);
        }
    } else {
        KmKeyTarget to={.mode=s->mode,.extended_format=strcmp(km_options_choice(km_server.options,"extended-keys-format"),"csi-u")?1:2,
                        .backspace=(KmKey)km_options_number(km_server.options,"backspace")};
        known=km_key_encode(&out,key,&to);
    }
    if(km_buf_length(&out)) km_stream_write(p->io,km_buf_data(&out),km_buf_length(&out));
    km_buf_free(&out); return known;
}
static bool takes_input(const KmPane *p) { return p->io && !p->input_off; }
static bool copies_input(const KmPane *from, const KmPane *to) {
    return to!=from && !to->mode && takes_input(to) && km_options_number(to->options,"synchronize-panes") &&
           to->visible;
}
bool km_pane_key(KmPane *p, KmClient *c, KmKey key, const KmMouse *m) {
    if(p->mode) {
        if(km_key_is_mouse(key) && (key&KM_KEY_CODE)>=KM_KEY_MOUSE_BASE && ((key&KM_KEY_CODE)-KM_KEY_MOUSE_BASE)>>12==KM_MOUSE_MOVE) return true;
        if(p->mode->key && c) p->mode->key(p,c,key&~KM_KEY_FLAGS,m);
        return true;
    }
    if(!takes_input(p)) return true;
    if(!send_key(p,key,m)) return false;
    if(km_key_is_mouse(key) || !km_options_number(p->options,"synchronize-panes")) return true;
    for(size_t i=0;i<p->window->panes.count;++i) { KmPane *o=p->window->panes.items[i]; if(copies_input(p,o)) send_key(o,key,NULL); }
    return true;
}
void km_pane_write(KmPane *p, const void *bytes, size_t n) {
    if(p->mode || !takes_input(p)) return;
    km_stream_write(p->io,bytes,n);
    if(!km_options_number(p->options,"synchronize-panes")) return;
    for(size_t i=0;i<p->window->panes.count;++i) { KmPane *o=p->window->panes.items[i]; if(copies_input(p,o)) km_stream_write(o->io,bytes,n); }
}
void km_pane_focus(KmPane *p) {
    if(!p || p->closed) return;
    bool focused=false;
    if(p==p->window->active) for(size_t i=0;i<km_server.clients.count && !focused;++i) {
        const KmClient *c=km_server.clients.items[i];
        focused=c->session && c->flags&KM_CLIENT_FOCUSED && !c->overlay && c->session->current && c->session->current->window==p->window;
    }
    if(focused==p->focused) return;
    p->focused=focused;
    if(p->screen->mode&KM_MODE_FOCUSON && p->io) km_stream_write(p->io,focused?"\033[I":"\033[O",3);
    km_notify(focused?"pane-focus-in":"pane-focus-out",NULL,p->window,p,NULL);
}

/* The program in front, from /proc. */
static char *read_link(pid_t pid, const char *what) {
    char path[64],target[PATH_MAX+1]; snprintf(path,sizeof(path),"/proc/%ld/%s",(long)pid,what);
    ssize_t n=readlink(path,target,PATH_MAX); if(n<=0) return NULL;
    target[n]=0; return km_strdup(target);
}
char *km_pane_current_command(const KmPane *p) {
    int fd=p->io?km_stream_fd(p->io):-1; pid_t group=fd<0?-1:tcgetpgrp(fd); if(group<=0) return NULL;
    char path[64],text[4096]; snprintf(path,sizeof(path),"/proc/%ld/cmdline",(long)group);
    int file=open(path,O_RDONLY|O_CLOEXEC); if(file<0) return NULL;
    ssize_t n=read(file,text,sizeof(text)-1); close(file); if(n<=0) return NULL;
    text[n]=0; return km_strdup(text);
}
char *km_pane_current_path(const KmPane *p) {
    int fd=p->io?km_stream_fd(p->io):-1; pid_t group=fd<0?-1:tcgetpgrp(fd),leader; if(group<=0) return NULL;
    char *path=read_link(group,"cwd");
    return path || ioctl(fd,TIOCGSID,&leader)<0?path:read_link(leader,"cwd");
}
