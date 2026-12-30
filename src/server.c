/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "access.h"
#include "bindings.h"
#include "buffers.h"
#include "config.h"
#include "jobs.h"
#include "mode.h"
#include "model.h"
#include "prompt.h"
#include "queue.h"
#include "utf8.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <paths.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

KmServer km_server; uint64_t km_activity_last;
static int listener=-1; static KmIo *listener_io; static KmTimer listener_timer;
static bool check_unattached; static int socket_shows_attached=-1;

/* Children. */
typedef struct { pid_t pid; void (*done)(void *, int); void *data; } Child;
static KmList children;
void km_server_reaped(pid_t pid, void (*done)(void *, int), void *data) {
    Child *c=km_alloc(sizeof(*c)); *c=(Child){pid,done,data}; km_list_add(&children,c);
}
void km_server_reaped_cancel(void *data) {
    for(size_t i=children.count;i-->0;) { Child *c=children.items[i]; if(c->data==data) { km_list_remove(&children,c); km_free(c); } }
}
static void reap(void) {
    int status; pid_t pid;
    while((pid=waitpid(-1,&status,WNOHANG|WUNTRACED))>0 || (pid<0 && errno==EINTR)) {
        if(pid<0) continue;
        if(WIFSTOPPED(status)) {
            /* Nobody could wake a program that stopped itself in a pane. */
            if(WSTOPSIG(status)!=SIGTTIN && WSTOPSIG(status)!=SIGTTOU && killpg(pid,SIGCONT)<0) kill(pid,SIGCONT);
            continue;
        }
        for(size_t i=0;i<children.count;++i) {
            Child *c=children.items[i]; if(c->pid!=pid) continue;
            Child copy=*c; km_list_remove(&children,c); km_free(c); copy.done(copy.data,status); break;
        }
    }
}

/* The socket. */
static void listen_again(void *unused) { (void)unused; if(listener_io) km_io_events(listener_io,POLLIN); }
static void accept_client(void *data, int fd, short events) {
    (void)data; (void)events;
    int client=accept4(fd,NULL,NULL,SOCK_CLOEXEC|SOCK_NONBLOCK);
    if(client<0) {
        if(errno==EMFILE || errno==ENFILE) { /* try again when something may have been closed */
            km_io_events(listener_io,0);
            km_timer_start(&listener_timer,1000,listen_again,NULL);
        }
        return;
    }
    if(km_server.exiting) { close(client); return; }
    KmClient *c=km_client_new(client);
    if(!km_access_join(c)) km_client_exit(c,1,"access not allowed");
}

static void listen_on(int fd) {
    if(listener_io) km_io_remove(listener_io);
    if(listener>=0) close(listener);
    listener=fd; listener_io=km_io_add(fd,POLLIN,accept_client,NULL); socket_shows_attached=-1;
}
/* The socket is executable while a session is attached, which other programs look at. */
static void mark_socket(void) {
    int any=0; struct stat st;
    for(size_t i=0;i<km_server.sessions.count;++i) any=any || ((KmSession *)km_server.sessions.items[i])->attached;
    if(any==socket_shows_attached || stat(km_server.socket_path,&st)<0) return;
    socket_shows_attached=any; mode_t mode=st.st_mode&ACCESSPERMS;
    if(any) mode|=(mode&(S_IRUSR|S_IRGRP|S_IROTH))>>2; else mode&=~(mode_t)(S_IXUSR|S_IXGRP|S_IXOTH);
    chmod(km_server.socket_path,mode);
}
KmScope km_scope(KmClient *c, KmSession *s, KmWinlink *l, KmPane *p) {
    if(l && !s) s=l->session;
    if(!s && p && c && c->session && km_window_place_in(p->window,c->session)) s=c->session;
    if(!s && p && p->window->places.count) { l=p->window->places.items[0]; s=l->session; }
    if(!s && c) s=c->session;
    if(!l && p && s) l=km_window_place_in(p->window,s);
    if(!l && s) l=s->current;
    if(!p && l) p=l->window->active;
    return (KmScope){.client=c,.session=s,.winlink=l,.pane=p};
}
void km_server_add_message(const char *format, ...) {
    va_list ap; va_start(ap,format); char *text=km_vprintf(format,ap); va_end(ap);
    km_log("%s",text); km_strings_take(&km_server.messages,km_printf("%lld %s",(long long)km_time(),text)); km_free(text);
    size_t limit=(size_t)km_options_number(km_server.options,"message-limit"); KmStrings *m=&km_server.messages;
    if(m->count<=limit) return;
    size_t extra=m->count-limit;
    for(size_t i=0;i<extra;++i) km_free(m->items[i]);
    memmove(m->items,m->items+extra,(limit+1)*sizeof(*m->items)); m->count=limit;
}

/* The codepoint-widths option: "U+1F600=2", "U+3B1-U+3B3=2" or "x=1". What makes no sense is skipped, as in tmux. */
static bool read_codepoint(const char **text, uint32_t *out) {
    if(strncmp(*text,"U+",2) || !isxdigit((unsigned char)(*text)[2])) return false;
    char *end; errno=0; unsigned long long n=strtoull(*text+2,&end,16); if(errno || !n || n>INT32_MAX) return false;
    *text=end; *out=(uint32_t)n; return true;
}
static void read_widths(void) {
    const KmOption *o=km_options_get(km_server.options,"codepoint-widths"); km_utf8_set_width(0,0,-1);
    for(const char *key=o?km_option_next(o,NULL):NULL;key;key=km_option_next(o,key)) {
        const char *text=km_option_item(o,key),*equals=strchr(text,'='); uint32_t first,last; int64_t width;
        if(!equals || !km_number(equals+1,0,2,&width,NULL)) continue;
        if(!strncmp(text,"U+",2)) {
            if(!read_codepoint(&text,&first)) continue;
            last=first; if(*text=='-') { ++text; if(!read_codepoint(&text,&last)) continue; }
            if(text!=equals || last<first) continue;
        } else {
            size_t n=(size_t)(equals-text); int used=km_utf8_decode(text,n,&first); if(used<=0 || (size_t)used!=n) continue;
            last=first;
        }
        km_utf8_set_width(first,last,(int)width);
    }
}

/* Options that change more than what a format or a command reads. */
void km_server_option_changed(KmOptions *options, const char *name) {
    static const struct { const char *start; unsigned what; } effects[]={
        {"status",1},{"window-size",1},{"aggressive-resize",1},{"default-size",1},{"pane-border",2},{"pane-scrollbars",2},
        {"pane-colours",4},{"allow-",4},{"alternate-screen",4},{"extended-keys",4},{"scroll-on-clear",4},{"cursor-style",4},{"input-buffer-size",4},
        {"terminal-",8},{"default-terminal",8},{"escape-time",8},{"assume-paste-time",8},{"clear-on-attach",8},{"user-keys",8},{"monitor-silence",16},
        {"automatic-rename",32},{"window-style",64},{"window-active-style",64},{"@",64},{"pane-colours",64}};
    unsigned what=0; (void)options;
    for(size_t i=0;i<KM_COUNT(effects);++i) if(!strncmp(name,effects[i].start,strlen(effects[i].start))) what|=effects[i].what;
    if(!strcmp(name,"buffer-limit")) km_buffers_set_limit((unsigned)km_options_number(km_server.options,name));
    if(!strcmp(name,"codepoint-widths")) read_widths();
    if(!strcmp(name,"variation-selector-always-wide")) km_utf8_set_selector_wide(km_options_number(km_server.options,name)!=0);
    if(!strcmp(name,"key-table")) for(size_t i=0;i<km_server.clients.count;++i) km_client_set_table(km_server.clients.items[i],NULL);
    for(size_t i=0;i<km_server.windows.count;++i) {
        KmWindow *w=km_server.windows.items[i];
        if(what&2) km_window_apply_layout(w);
        if(what&16) km_window_watch_silence(w);
        if(what&32) km_window_check_name(w);
        for(size_t n=0;what&64 && n<w->panes.count;++n) {
            KmPane *p=w->panes.items[n]; p->style_changed=true;
            if(p->mode && p->mode->style_changed) p->mode->style_changed(p);
        }
        if(what&4) for(size_t n=0;n<w->panes.count;++n) km_pane_options(w->panes.items[n]);
    }
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i];
        if(what&1) km_status_start(c);
        if(what&8) km_client_terminal_options(c);
        km_client_redraw(c);
    }
    if(what&1) km_windows_fit();
}

/* The end. */
void km_server_check_unattached(void) { check_unattached=true; }
static void end_unattached(void) {
    if(!check_unattached) return;
    check_unattached=false; KmList all={0};
    for(size_t i=0;i<km_server.sessions.count;++i) km_list_add(&all,km_session_ref(km_server.sessions.items[i]));
    for(size_t i=0;i<all.count;++i) {
        KmSession *s=all.items[i]; const char *when=km_options_choice(s->options,"destroy-unattached"); size_t group=s->group?s->group->sessions.count:0;
        bool end=!s->destroyed && !s->attached && strcmp(when,"off") && !(!strcmp(when,"keep-last") && group<=1) &&
                 !(!strcmp(when,"keep-group") && group==1);
        if(end) km_session_end(s);
        km_session_unref(s);
    }
    km_list_free(&all);
}
void km_server_kill(void) {
    if(km_server.exiting) return;
    km_server.exiting=true; km_waits_end(NULL);
    for(size_t i=km_server.clients.count;i-->0;) {
        KmClient *c=km_server.clients.items[i];
        if(c->flags&KM_CLIENT_SUSPENDED) km_client_lost(c);
        /* A command that asked for this has its own result. */
        else if(c->attached && !c->control) km_client_exit(c,1,"server exited");
        else if(c->control || km_queue_running(c)==NULL) km_client_exit(c,c->exit_status,NULL);
    }
    while(km_server.sessions.count) km_session_destroy(km_list_last(&km_server.sessions),true);
}
/* Nothing is left to do, but clients can still be on their way out. */
static bool nothing_left(void) {
    if(!km_server.config_done && !km_server.exiting) return false;
    if(!km_server.exiting) {
        if(!km_options_number(km_server.options,"exit-empty")) return false;
        if(!km_options_number(km_server.options,"exit-unattached") && km_server.sessions.count) return false;
    }
    for(size_t i=0;i<km_server.clients.count;++i) if(((KmClient *)km_server.clients.items[i])->session) return false;
    return true;
}
/* As in tmux, what run-shell and the like started may finish first. */
void km_server_check_exit(void) { if(nothing_left() && !km_server.clients.count && !km_jobs_running()) km_loop_stop(); }
static void before_sleep(void) {
    km_queues_run(); end_unattached(); km_queues_run();
    if(nothing_left()) { km_waits_end(NULL); km_queues_run(); } /* nobody else can continue them */
    km_clients_before_sleep(); mark_socket(); km_server_check_exit();
}
static void on_signal(int signal) {
    if(signal==SIGCHLD) reap();
    else if(signal==SIGTERM || signal==SIGINT) km_server_kill();
    else if(signal==SIGUSR1) { int fd=km_socket_listen(km_server.socket_path); if(fd>=0) listen_on(fd); }
    else if(signal==SIGUSR2) km_log_open("server",km_log_level()?0:1);
}

static bool usable_shell(const char *path) {
    const char *base=path?strrchr(path,'/'):NULL; return path && *path=='/' && !access(path,X_OK) && strcmp(base+1,"kmux");
}
static void initial_options(void) {
    km_server.options=km_options_new(NULL); km_options_defaults(km_server.options,KM_SCOPE_SERVER);
    km_server.session_options=km_options_new(NULL); km_options_defaults(km_server.session_options,KM_SCOPE_SESSION);
    km_server.window_options=km_options_new(NULL); km_options_defaults(km_server.window_options,KM_SCOPE_WINDOW|KM_SCOPE_PANE);
    const char *shell=getenv("SHELL"); struct passwd *pw=NULL; char *error=NULL;
    if(!usable_shell(shell) && (pw=getpwuid(getuid()))) shell=pw->pw_shell;
    km_options_set(km_server.session_options,"default-shell",usable_shell(shell)?shell:_PATH_BSHELL,false,&error); km_free(error); error=NULL;
    /* The user's editor says which keys their fingers know. */
    const char *editor=getenv("VISUAL"); if(!editor) editor=getenv("EDITOR");
    if(editor) {
        km_options_set(km_server.options,"editor",editor,false,&error); km_free(error); error=NULL;
        const char *base=strrchr(editor,'/'); const char *keys=strstr(base?base+1:editor,"vi")?"vi":"emacs";
        km_options_set(km_server.session_options,"status-keys",keys,false,&error); km_free(error); error=NULL;
        km_options_set(km_server.window_options,"mode-keys",keys,false,&error); km_free(error);
    }
}
static void become_daemon(void) {
    /* A second fork, so that no terminal can become ours. The first process returns to the client. */
    if(setsid()<0) _exit(1);
    pid_t pid=fork(); if(pid) _exit(pid<0);
    int null=open(_PATH_DEVNULL,O_RDWR); if(null<0) return;
    dup2(null,0); dup2(null,1); dup2(null,2); if(null>2) close(null);
}
_Noreturn void km_server_run(int fd, char *path, bool foreground) {
    if(!foreground) become_daemon();
    km_server.socket_path=path; km_server.started=km_time(); km_log_open("server",km_server.log_level);
    km_server.environ=km_environ_new();
    extern char **environ; for(char **p=environ;*p;++p) km_environ_put(km_server.environ,*p,false);
    char *here=getcwd(NULL,0); if(here) km_environ_set(km_server.environ,"PWD",here,false);
    free(here); km_environ_remove(km_server.environ,"TMUX"); km_environ_remove(km_server.environ,"TMUX_PANE");
    initial_options(); km_options_on_change(km_server_option_changed); km_bindings_init(); km_commands_init();
    if(foreground) km_options_set_number(km_server.options,"exit-empty",0);
    static const int watched[]={SIGCHLD,SIGTERM,SIGINT,SIGUSR1,SIGUSR2};
    static const int ignored[]={SIGPIPE,SIGHUP,SIGTSTP,SIGTTIN,SIGTTOU,SIGQUIT};
    for(size_t i=0;i<KM_COUNT(ignored);++i) signal(ignored[i],SIG_IGN);
    km_signals_watch(watched,KM_COUNT(watched),on_signal);
    listen_on(fd); km_loop_before_sleep(before_sleep);
    int result=km_loop_run(); if(result<0) km_log("poll failed: %s",strerror(errno));
    km_jobs_stop_all(); km_prompt_history_save();
    /* The socket stays, as with tmux: "no server running" instead of a missing file. */
    exit(result<0);
}
