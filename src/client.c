/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "model.h"
#include "config.h"
#include "control.h"
#include "events.h"
#include "files.h"
#include "mode.h"
#include "overlay.h"
#include "prompt.h"
#include "queue.h"
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <paths.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

static uint32_t next_client;
enum { EXIT_WAIT_MS=10000, MOST_TAKEN=32<<20 };
enum { GONE=KM_CLIENT_DEAD|KM_CLIENT_SUSPENDED|KM_CLIENT_EXITING };

KmClient *km_client_ref(KmClient *c) { ++c->references; return c; }
static void terminal_close(KmClient *); static void stop_timers(KmClient *);
void km_client_unref(KmClient *c) {
    if(!c || --c->references) return;
    km_log("free client %p (0 references)",(void *)c);
    stop_timers(c); km_client_forget_questions(c); km_timer_stop(&c->exit_timer); terminal_close(c); km_queue_free(c->queue); km_environ_free(c->environ);
    if(c->in_fd>=0) close(c->in_fd);
    if(c->out_fd>=0) close(c->out_fd);
    for(size_t i=0;i<KM_COUNT(c->status);++i) { km_screen_free(c->status[i]); km_free(c->status_text[i]); km_free(c->status_ranges[i].items); }
    km_strings_free(&c->capabilities); km_strings_free(&c->arguments); km_list_free(&c->files);
    km_buf_free(&c->part); km_buf_free(&c->out); km_frame_free(c->frame); km_composer_free(&c->composer); km_client_drawn_free(c);
    km_free(c->name); km_free(c->term); km_free(c->ttyname); km_free(c->cwd); km_free(c->features); km_free(c->termios);
    km_free(c->key_table); km_free(c->message); km_free(c->exit_message); km_free(c);
}
KmClient *km_client_find(const char *name) {
    size_t n=strlen(name); if(n && name[n-1]==':') --n;
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i]; const char *tty=c->ttyname;
        if(!c->session) continue;
        if(strlen(c->name)==n && !strncmp(c->name,name,n)) return c;
        if(!tty || !*tty) continue;
        if(strlen(tty)==n && !strncmp(tty,name,n)) return c;
        if(!strncmp(tty,_PATH_DEV,sizeof(_PATH_DEV)-1)) { tty+=sizeof(_PATH_DEV)-1; if(strlen(tty)==n && !strncmp(tty,name,n)) return c; }
    }
    return NULL;
}

/* The terminal. */
static void read_size(KmClient *c) {
    struct winsize size={0}; int fd=c->io?km_stream_fd(c->io):c->in_fd;
    if(fd<0 || ioctl(fd,TIOCGWINSZ,&size)<0) return;
    c->cols=size.ws_col?size.ws_col:80; c->rows=size.ws_row?size.ws_row:24;
    /* Not all terminals fill in the pixels; those that do not are asked with a sequence. */
    if(size.ws_col && size.ws_xpixel) c->cell_width=size.ws_xpixel/size.ws_col;
    if(size.ws_row && size.ws_ypixel) c->cell_height=size.ws_ypixel/size.ws_row;
    c->ask_size=!size.ws_xpixel || !size.ws_ypixel;
}
static void on_key(void *data, KmKey key, const KmMouse *m) { km_client_key(data,key,m); }
static void on_paste(void *data, const void *bytes, size_t n) { km_client_paste(data,bytes,n); }
static void on_size(void *data, unsigned width, unsigned height) {
    KmClient *c=data; if(width==c->cell_width && height==c->cell_height) return;
    c->cell_width=width; c->cell_height=height; km_windows_fit(); km_client_redraw(c);
}
static void on_colours(void *data, int32_t fg, int32_t bg) {
    KmClient *c=data;
    if(fg!=KM_COLOUR_NONE) c->fg=fg;
    if(bg!=KM_COLOUR_NONE) c->bg=bg;
    km_client_redraw(c); km_session_style_changed(c->session);
}
static void on_theme(void *data, bool dark) {
    KmClient *c=data; bool same=c->theme==(dark?KM_THEME_DARK:KM_THEME_LIGHT);
    c->theme=dark?KM_THEME_DARK:KM_THEME_LIGHT; if(!same) km_client_redraw(c);
    km_notify(dark?"client-dark-theme":"client-light-theme",c->session,NULL,NULL,c);
    km_tty_ask_colours(c->tty,true); /* programs hear of the theme when the new colours are known */
}
static void on_clipboard(void *data, char target, const void *bytes, size_t n) { km_client_clipboard(data,target,bytes,n); }
static void on_palette(void *data, unsigned index, int32_t colour) { km_client_palette(data,index,colour); }
static void take_utf8(KmClient *c) { if(c->tty && km_tty_utf8(c->tty)) c->flags|=KM_CLIENT_UTF8; } /* the utf8 feature may say so, and not the client */
static void on_features(void *data) { take_utf8(data); km_client_redraw(data); }
static const KmTtyHost tty_host={.key=on_key,.paste=on_paste,.size=on_size,.colours=on_colours,.theme=on_theme,
                                 .clipboard=on_clipboard,.palette=on_palette,.features=on_features};
static void on_input(void *data, KmBuf *input) {
    KmClient *c=data;
    if(c->tty && !(c->flags&GONE)) { km_client_ref(c); km_tty_input(c->tty,km_buf_data(input),km_buf_length(input)); km_client_flush(c); km_client_unref(c); }
    km_buf_clear(input);
}
static void on_closed(void *data, int error) { KmClient *c=data; (void)error; km_client_exit(c,1,"lost tty"); }
static const KmStreamCallbacks io_callbacks={.read=on_input,.closed=on_closed};

void km_client_flush(KmClient *c) {
    size_t n=km_buf_length(&c->out);
    if(c->io && n) { km_stream_write(c->io,km_buf_data(&c->out),n); c->written+=n; }
    km_buf_clear(&c->out);
}
/* "xterm*:RGB:setab=...": what the user says about terminals whose name matches. */
static void each_terminal_option(KmClient *c, const char *option, bool features) {
    const KmOption *o=km_options_get(km_server.options,option);
    for(const char *i=o?km_option_next(o,NULL):NULL;i;i=km_option_next(o,i)) {
        KmBuf word={0}; bool first=true,matches=true;
        for(const char *p=km_option_item(o,i);matches;++p) {
            if(*p && !(*p==':' && p[1]!=':')) { if(*p==':') ++p; km_buf_add_byte(&word,(uint8_t)*p); continue; }
            const char *text=km_buf_string(&word);
            if(first) {
                matches=!fnmatch(text,c->term,0); first=false;
                if(matches && features && *p) { /* all at once: nothing after an unknown name counts */
                    char *list=km_strdup(p+1); for(char *at=list;*at;++at) if(*at==':') *at=',';
                    km_tty_add_features(c->tty,list); km_free(list); matches=false;
                }
            } else km_tty_apply(c->tty,text);
            km_buf_clear(&word);
            if(!*p) break;
        }
        km_buf_free(&word);
    }
}
void km_client_terminal_options(KmClient *c) {
    if(!c->tty) return;
    KmTtyOptions *now=km_tty_options(c->tty); const KmOptions *o=c->session?c->session->options:km_server.session_options;
    const char *inside=km_options_string(km_server.options,"default-terminal"); cc_t erase=c->termios?c->termios->c_cc[VERASE]:0;
    now->escape_time_ms=(unsigned)km_options_number(km_server.options,"escape-time");
    now->assume_paste_ms=(unsigned)km_options_number(o,"assume-paste-time");
    now->erase=erase==_POSIX_VDISABLE?0:erase;
    now->clear_on_attach=km_options_number(km_server.options,"clear-on-attach")!=0;
    now->standout_italics=!strcmp(inside,"screen") || !strncmp(inside,"screen-",7);
    each_terminal_option(c,"terminal-features",true); each_terminal_option(c,"terminal-overrides",false);
    const KmOption *keys=km_options_get(km_server.options,"user-keys");
    for(unsigned i=0;i<KM_USER_KEYS;++i) if(c->user_keys&(1ull<<(i%64)) || !i) km_tty_user_key(c->tty,i,NULL);
    for(const char *key=keys?km_option_next(keys,NULL):NULL;key;key=km_option_next(keys,key)) {
        int64_t i; if(!km_number(key,0,KM_USER_KEYS,&i,NULL)) continue;
        c->user_keys|=1ull<<(i%64); km_tty_user_key(c->tty,(unsigned)i,km_option_item(keys,key));
    }
}
static void terminal_start(KmClient *c) {
    int fd=km_stream_fd(c->io); struct termios raw=*c->termios;
    raw.c_iflag&=~(tcflag_t)(IXON|IXOFF|ICRNL|INLCR|IGNCR|IMAXBEL|ISTRIP); raw.c_iflag|=IGNBRK;
    raw.c_oflag&=~(tcflag_t)(OPOST|ONLCR|OCRNL|ONLRET);
    raw.c_lflag&=~(tcflag_t)(IEXTEN|ICANON|ECHO|ECHOE|ECHONL|ECHOCTL|ECHOPRT|ECHOKE|ISIG);
    raw.c_cc[VMIN]=1; raw.c_cc[VTIME]=0;
    km_nonblock(fd); if(!tcsetattr(fd,TCSANOW,&raw)) tcflush(fd,TCOFLUSH);
    km_stream_pause(c->io,false);
    read_size(c); km_tty_resize(c->tty,c->cols,c->rows); km_tty_start(c->tty); if(c->ask_size) km_tty_ask_size(c->tty);
    km_client_flush(c); c->started=true; km_client_redraw(c);
}
static void terminal_stop(KmClient *c) {
    if(!c->started) return;
    c->started=false; int fd=km_stream_fd(c->io); if(fd<0) return;
    /* What is typed now is for the lock command or the shell. */
    km_stream_pause(c->io,true);
    km_buf_clear(&c->out); km_tty_stop(c->tty); km_client_flush(c);
    /* The client's shell writes next. A terminal that does not read is given up on. */
    if(!km_stream_flush(c->io,250)) km_stream_discard(c->io);
    tcsetattr(fd,TCSANOW,c->termios);
    /* The setting is shared with the shell, which expects it as it was. */
    fcntl(fd,F_SETFL,c->old_status_flags);
}
bool km_client_open(KmClient *c, char **error) {
    if(c->tty || c->flags&KM_CLIENT_CONTROL) return true;
    if(c->ttyname && !strcmp(c->ttyname,_PATH_TTY)) { *error=km_printf("can't use %s",c->ttyname); return false; }
    if(!(c->flags&KM_CLIENT_TERMINAL)) { *error=km_strdup("not a terminal"); return false; }
    KmTtyConfig config={.term=c->term,.capabilities=(const char *const *)c->capabilities.items,.features=c->features,
        .colorterm=km_environ_get(c->environ,"COLORTERM"),.utf8=(c->flags&KM_CLIENT_UTF8)!=0,.escape_time_ms=(unsigned)km_options_number(km_server.options,"escape-time")};
    static const char *const none[]={NULL};
    if(!config.capabilities) config.capabilities=none;
    c->tty=km_tty_new(&config,&tty_host,c,&c->out,error); if(!c->tty) return false;
    take_utf8(c);
    c->old_status_flags=fcntl(c->in_fd,F_GETFL); c->io=km_stream_new(c->in_fd,c->in_fd,&io_callbacks,c); c->in_fd=-1;
    km_client_terminal_options(c); terminal_start(c);
    return true;
}
static void terminal_close(KmClient *c) {
    if(!c->tty) return;
    terminal_stop(c); km_tty_free(c->tty); c->tty=NULL; km_stream_free(c->io); c->io=NULL;
}
void km_client_suspend(KmClient *c) {
    if(!c->session || c->flags&GONE || !c->tty) return;
    terminal_stop(c); c->flags|=KM_CLIENT_SUSPENDED; km_peer_send(c->peer,KM_MSG_SUSPEND,0,0,"",0);
}
void km_client_lock(KmClient *c) {
    if(!c->session || c->flags&GONE || !c->tty) return;
    const char *command=km_options_string(c->session->options,"lock-command"); if(!*command) return;
    terminal_stop(c); c->flags|=KM_CLIENT_SUSPENDED; km_peer_send(c->peer,KM_MSG_LOCK,0,0,command,strlen(command)+1);
}
void km_client_resume(KmClient *c) {
    if(!(c->flags&KM_CLIENT_SUSPENDED) || c->flags&(KM_CLIENT_DEAD|KM_CLIENT_EXITING)) return;
    c->flags&=~(unsigned)KM_CLIENT_SUSPENDED; terminal_start(c); km_windows_fit();
    if(c->session) km_session_touch(c->session);
}

/* Attaching and leaving. */
bool km_client_attach(KmClient *c, KmSession *s, char **error) {
    if(!km_client_open(c,error)) return false;
    c->attached=true; km_peer_send(c->peer,KM_MSG_ATTACHED,0,0,"",0);
    km_client_set_session(c,s);
    km_notify("client-attached",s,NULL,NULL,c);
    return true;
}
void km_client_set_session(KmClient *c, KmSession *s) {
    KmSession *old=c->session;
    if(old && old!=s) c->last_session=old;
    c->session=s; c->flags|=KM_CLIENT_FOCUSED;
    if(old && old->current) km_pane_focus(old->current->window->active);
    KmWindow *w=s->current->window; w->latest=c; km_windows_fit(); km_pane_focus(w->active);
    km_session_touch(s); s->attached_time=km_time(); s->current->alerts=0;
    km_client_terminal_options(c);
    if(old!=s) {
        KmFormat *sessions=km_event_details(); km_event_session(sessions,"new_session",s); km_event_session(sessions,"old_session",old);
        km_notify_with("client-session-changed",s,NULL,NULL,c,sessions);
    }
    km_session_style_changed(s); km_status_start(c); km_client_redraw(c); km_config_show_errors(s); km_server_check_unattached();
}
static void stop_timers(KmClient *c) {
    KmTimer *all[]={&c->status_timer,&c->repeat_timer,&c->message_timer,&c->click_timer,&c->cycle_timer,&c->output_timer};
    for(size_t i=0;i<KM_COUNT(all);++i) km_timer_stop(all[i]);
}
static void left_session(KmClient *c) {
    KmSession *s=c->session; stop_timers(c); km_client_forget_questions(c); if(!s) return;
    c->session=NULL;
    if(s->current) km_pane_focus(s->current->window->active);
    for(size_t i=0;i<km_server.windows.count;++i) { KmWindow *w=km_server.windows.items[i]; if(w->latest==c) w->latest=NULL; }
    km_notify("client-detached",s,NULL,NULL,c); km_windows_fit(); km_server_check_unattached();
}
void km_client_exit(KmClient *c, int status, const char *message) {
    if(c->flags&(KM_CLIENT_EXITING|KM_CLIENT_DEAD)) return;
    c->exit_status=status; c->flags|=KM_CLIENT_EXITING;
    char *text=km_strdup(message?message:""); km_free(c->exit_message); c->exit_message=text;
    if(c->control) km_control_leaving(c);
    left_session(c);
}
/* It does not take what we still have for it. */
static void give_up(void *data) {
    KmClient *c=data;
    if(c->flags&(KM_CLIENT_DEAD|KM_CLIENT_SUSPENDED)) return;
    if(c->exit_sent) { km_client_lost(c); return; }
    c->gave_up=true; if(c->control) km_control_give_up(c);
}
/* Sends the last message once everything before it is on its way. */
static void finish_exit(KmClient *c) {
    if(c->exit_sent) return;
    if(!c->gave_up && ((c->control && !km_control_idle(c)) || !km_files_idle(c))) {
        if(!km_timer_running(&c->exit_timer)) km_timer_start(&c->exit_timer,EXIT_WAIT_MS,give_up,c);
        return;
    }
    c->exit_sent=true; terminal_close(c); km_timer_start(&c->exit_timer,EXIT_WAIT_MS,give_up,c);
    km_peer_send(c->peer,KM_MSG_EXIT,c->exit_status,c->flags&KM_CLIENT_WAIT_EXIT,c->exit_message,strlen(c->exit_message));
}
void km_client_detach(KmClient *c, bool hangup, const char *command) {
    if(!c->session || c->flags&(KM_CLIENT_EXITING|KM_CLIENT_DEAD)) return;
    if(hangup) km_peer_send(c->peer,KM_MSG_HANGUP,0,0,"",0);
    if(command && *command) { km_client_exec(c,command); return; }
    if(c->control) { km_client_exit(c,0,""); return; } /* only %exit, as in tmux */
    char *text=km_printf("detached%s (from session %s)",hangup?" and SIGHUP":"",c->session->name);
    km_client_exit(c,0,text); km_free(text);
}
void km_client_exec(KmClient *c, const char *command) {
    const char *shell=km_options_string(c->session?c->session->options:km_server.session_options,"default-shell");
    char *text=km_printf("%s\n%s",*shell=='/' && !access(shell,X_OK)?shell:_PATH_BSHELL,command);
    c->flags|=KM_CLIENT_EXITING; c->exit_sent=true; left_session(c); terminal_close(c);
    km_peer_send(c->peer,KM_MSG_EXEC,0,0,text,strlen(text)); km_free(text);
}
/* The client process is gone. */
void km_client_lost(KmClient *c) {
    if(c->flags&KM_CLIENT_DEAD) return;
    bool known=c->name && c->flags&(KM_CLIENT_CONTROL|KM_CLIENT_TERMINAL);
    c->flags|=KM_CLIENT_DEAD; km_timer_stop(&c->exit_timer); km_list_remove(&km_server.clients,c);
    km_overlay_close(c); km_client_clear_prompt(c); km_files_lost(c); km_waits_end(c); km_queue_client_lost(c); left_session(c);
    if(known) km_notify("client-closed",NULL,NULL,NULL,c);
    if(c->control) km_control_stop(c);
    km_peer_free(c->peer); c->peer=NULL; terminal_close(c); km_client_unref(c);
}

/* Output that belongs to the command that was run, not to a terminal we draw on. */
void km_client_output(KmClient *c, int stream, const void *bytes, size_t n) {
    if(c->peer && !(c->flags&KM_CLIENT_DEAD)) km_peer_send(c->peer,KM_MSG_OUTPUT,stream,0,bytes,n);
}
const char *km_client_folder(const KmClient *c, const KmSession *s) {
    if(!km_server.config_done && km_server.clients.count && ((KmClient *)km_server.clients.items[0])->cwd)
        return ((KmClient *)km_server.clients.items[0])->cwd;
    if(c && !c->session && c->cwd) return c->cwd;
    if(s && s->cwd) return s->cwd;
    if(c && c->session && c->session->cwd) return c->session->cwd;
    const char *home=getenv("HOME"); return home && *home?home:"/";
}
void km_client_redraw(KmClient *c) { c->redraw=c->redraw_status=true; }
void km_client_redraw_status(KmClient *c) { c->redraw_status=true; }
void km_client_redraw_output(KmClient *c, bool more) { c->redraw_output=true; c->more_output=more; }
/* A program that writes a lot is not drawn after each read, but so often that nobody sees the difference. */
static void no_longer(void *data) { ((KmClient *)data)->more_output=false; }
static bool can_wait(KmClient *c) {
    enum { BETWEEN_MS=10 };
    if(c->redraw || c->redraw_status || !c->more_output) return false;
    uint64_t since=km_now_ms()-c->drawn_time; if(since>=BETWEEN_MS) return false;
    if(!km_timer_running(&c->output_timer)) km_timer_start(&c->output_timer,BETWEEN_MS-since,no_longer,c);
    return true;
}

/* Its first messages say who it is and what it wants. */
static KmResult command_done(KmItem *i, void *data) {
    KmClient *c=i->client; (void)data;
    if(!c->attached) km_client_exit(c,c->exit_status,NULL);
    else if(c->control) km_control_ready(c);
    return KM_DONE;
}
static KmResult parse_failed(KmItem *i, void *data) { km_item_error(i,"%s",(char *)data); km_free(data); return KM_DONE; }
static KmResult read_only(KmItem *i, void *data) { (void)data; km_item_error(i,"client is read-only"); return KM_DONE; }
static bool all_have(const KmCommandList *list, unsigned flag) {
    for(size_t i=0;i<km_commands_count(list);++i) if(!(km_commands_at(list,i)->entry->flags&flag)) return false;
    return true;
}
static KmResult default_command(KmItem *i, void *data) {
    (void)data; KmCommandList *list=km_options_command(km_server.options,"default-client-command");
    if(i->client->flags&KM_CLIENT_READONLY && !all_have(list,KM_CMD_READONLY)) return read_only(i,NULL);
    km_queue_insert(i,list,NULL); return KM_DONE;
}
static void run_arguments(KmClient *c) {
    if(!c->arguments.count) km_queue_append_callback(c,"default command",default_command,NULL);
    else {
        size_t n=c->arguments.count; KmArg *values=km_alloc(n*sizeof(*values)); char *error=NULL;
        for(size_t i=0;i<n;++i) values[i].string=c->arguments.items[i];
        KmConfigLoad how={.client=c}; KmParseInput input=km_config_parse_input(&how,NULL);
        KmCommandList *list=km_parse_arguments(values,(unsigned)n,&input,&error); km_free(values);
        if(!list) km_queue_append_callback(c,"parse error",parse_failed,error);
        else {
            if(c->flags&KM_CLIENT_READONLY && !all_have(list,KM_CMD_READONLY)) km_queue_append_callback(c,"read-only",read_only,NULL);
            else km_queue_append(c,list,NULL);
            km_commands_free(list);
        }
    }
    km_queue_append_callback(c,"command done",command_done,NULL);
}
static void identified(KmClient *c) {
    c->identified=true;
    if(!c->term || !*c->term) { km_free(c->term); c->term=km_strdup("unknown"); }
    c->name=c->ttyname && *c->ttyname?km_strdup(c->ttyname):km_printf("client-%ld",(long)c->pid);
    if(c->flags&KM_CLIENT_CONTROL) km_control_start(c);
    else if(c->in_fd>=0 && isatty(c->in_fd)) {
        c->termios=km_alloc(sizeof(*c->termios));
        if(!tcgetattr(c->in_fd,c->termios)) { c->flags|=KM_CLIENT_TERMINAL; read_size(c); }
    }
    if(c->flags&(KM_CLIENT_CONTROL|KM_CLIENT_TERMINAL)) km_notify("client-created",NULL,NULL,NULL,c);
    /* Later clients do not wait for the configuration: it may have started them. */
    if(!km_server.config_done && c==km_server.clients.items[0]) km_config_start(c);
    if(!(c->flags&KM_CLIENT_EXITING)) run_arguments(c);
}
static void hello(KmClient *c, KmMessage *m) {
    KmHello h; memset(&h,0,sizeof(h)); memcpy(&h,m->data,m->length<sizeof(h)?m->length:sizeof(h));
    for(unsigned i=0;i<m->fd_count;++i) { int *to=i?&c->out_fd:&c->in_fd; if(*to<0) *to=m->fds[i]; else close(m->fds[i]); }
    if(h.version!=KM_WIRE_VERSION) {
        char *text=km_printf("protocol version mismatch (client %u, server %u)",h.version,(unsigned)KM_WIRE_VERSION);
        km_client_exit(c,1,text); km_free(text); return;
    }
    enum { FROM_CLIENT=KM_CLIENT_CONTROL|KM_CLIENT_CONTROL_QUIET|KM_CLIENT_UTF8|KM_CLIENT_LOGIN|KM_CLIENT_NO_START|
                       KM_CLIENT_START_SERVER|KM_CLIENT_NO_FORK|KM_CLIENT_DEFAULT_SOCKET };
    c->pid=h.pid; c->flags|=h.flags&FROM_CLIENT; km_log("client %p IDENTIFY_CLIENTPID %ld",(void *)c,(long)c->pid);
}
static void take_part(KmClient *c, const KmMessage *m) {
    /* Linux allows a command line and its environment 6 MiB. */
    c->taken+=m->length+64; if(c->taken>MOST_TAKEN) { km_client_exit(c,1,"too much from the client"); return; }
    km_buf_add(&c->part,m->data,m->length); if(m->more) return;
    char *text=km_buf_take(&c->part); char **to=NULL;
    switch(m->type) {
    case KM_MSG_TERM: to=&c->term; break;
    case KM_MSG_TTYNAME: to=&c->ttyname; break;
    case KM_MSG_FEATURES: to=&c->features; break;
    case KM_MSG_CWD:
        if(access(text,X_OK)<0) { const char *home=getenv("HOME"); km_free(text); text=km_strdup(home && *home?home:"/"); }
        to=&c->cwd; break;
    case KM_MSG_ENVIRON: km_environ_put(c->environ,text,false); break;
    case KM_MSG_TERMINFO: km_strings_add(&c->capabilities,text); break;
    case KM_MSG_ARGUMENT: km_strings_add(&c->arguments,text); break;
    }
    if(to) { km_free(*to); *to=text; } else km_free(text);
}
static void received(void *data, KmMessage *m) {
    KmClient *c=data;
    if(!m) { km_client_lost(c); return; }
    if(m->type!=KM_MSG_HELLO || c->identified || c->flags&KM_CLIENT_EXITING) for(unsigned i=0;i<m->fd_count;++i) close(m->fds[i]);
    if(c->flags&KM_CLIENT_EXITING && m->type!=KM_MSG_FILE_DATA && m->type!=KM_MSG_FILE_END) return;
    if(m->type<=KM_MSG_RUN) {
        if(c->identified) return;
        if(m->type==KM_MSG_HELLO) hello(c,m); else if(m->type==KM_MSG_RUN) identified(c); else take_part(c,m);
        return;
    }
    if(!c->identified) return;
    switch(m->type) {
    case KM_MSG_RESIZE:
        if(c->flags&KM_CLIENT_CONTROL || !c->tty) break;
        { unsigned cols=c->cols,rows=c->rows; read_size(c);
          if(c->started) { km_tty_resize(c->tty,c->cols,c->rows); if(c->ask_size) km_tty_ask_size(c->tty); km_client_flush(c); }
          if(c->session && c->session->current) c->session->current->window->latest=c;
          km_overlay_resize(c); km_windows_fit(); km_client_redraw(c);
          if(c->session && (cols!=c->cols || rows!=c->rows)) km_notify_with("client-resized",c->session,NULL,NULL,c,km_event_sizes(c->cols,c->rows,cols,rows)); }
        break;
    case KM_MSG_WAKEUP: case KM_MSG_UNLOCK: km_client_resume(c); break;
    case KM_MSG_FILE_DATA: case KM_MSG_FILE_END: km_files_received(c,m); break;
    case KM_MSG_LEAVING: { char *why=km_strndup((char *)m->data,m->length); km_client_exit(c,m->value,why); km_free(why); break; }
    default: break;
    }
}
KmClient *km_client_new(int fd) {
    KmClient *c=km_alloc(sizeof(*c));
    c->id=next_client++; c->references=1; c->in_fd=c->out_fd=-1; c->user=km_socket_user(fd); c->group=km_socket_group(fd);
    c->created=c->activity_time=km_time(); c->activity_point=km_activity_next(); c->environ=km_environ_new();
    c->queue=km_queue_new(c); c->fg=c->bg=KM_COLOUR_NONE; c->last_key=KM_KEY_NONE; c->cols=80; c->rows=24;
    c->peer=km_peer_new(fd,received,c); km_list_add(&km_server.clients,c);
    return c;
}
/* Everything that waits for the end of a pass. */
void km_clients_before_sleep(void) {
    km_panes_tell_theme();
    km_control_before_sleep();
    KmList all={0};
    for(size_t i=0;i<km_server.clients.count;++i) km_list_add(&all,km_client_ref(km_server.clients.items[i]));
    /* Before any is drawn, because a mode can be shown by several of them. */
    for(size_t i=0;i<all.count;++i) {
        KmClient *c=all.items[i]; if(c->redraw_status && c->started && !(c->flags&GONE) && !km_stream_pending(c->io)) km_modes_update(c);
    }
    for(size_t i=0;i<all.count;++i) {
        KmClient *c=all.items[i];
        if(c->flags&KM_CLIENT_EXITING) finish_exit(c);
        else if(c->session && c->started && !km_stream_pending(c->io) && km_tty_send(c->tty)) c->redraw_output=true; /* all of an image is there */
        if(!(c->flags&KM_CLIENT_EXITING) && c->session && c->started && (c->redraw || c->redraw_status || c->redraw_output)) {
            /* A terminal that has not taken the last frame gets no new one: it would only fall
             * further behind. drained() is not needed; its write wakes the loop. */
            if(!km_stream_pending(c->io) && !can_wait(c)) {
                km_timer_stop(&c->output_timer); km_client_draw(c); c->drawn_time=km_now_ms(); c->more_output=false;
                c->redraw=c->redraw_status=c->redraw_output=false; }
        }
        km_client_flush(c); km_client_unref(c);
    }
    km_list_free(&all);
}

void km_client_theme_colours(KmClient *c, int32_t colours[KM_THEME_COLOURS]) {
    const char *choice=km_options_choice(km_server.options,"theme");
    bool light=!strcmp(choice,"light");
    if(!light && strcmp(choice,"dark")) light=c->theme==KM_THEME_UNKNOWN?km_colour_is_light(c->bg)==1:c->theme==KM_THEME_LIGHT;
    if(!strcmp(choice,"terminal")) { for(unsigned i=0;i<KM_THEME_COLOURS;++i) colours[i]=km_colour_theme_terminal(i); return; }
    KmScope scope=km_scope(c,NULL,NULL,NULL); KmFormat *f=km_format_new(&scope); km_format_no_jobs(f);
    for(unsigned i=0;i<KM_THEME_COLOURS;++i) {
        const char *name=km_colour_theme_option(i,light),*value=name?km_options_string(km_server.options,name):NULL;
        char *text=km_format_expand(f,value?value:""); int32_t colour=km_colour_parse(text); km_free(text);
        colours[i]=colour==KM_COLOUR_NONE || colour&KM_COLOUR_THEME?KM_COLOUR_DEFAULT:colour;
    }
    km_format_free(f);
}
