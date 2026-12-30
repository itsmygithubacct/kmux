/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "front.h"
#include "command.h"
#include "model.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

typedef struct { int stream,fd,error; bool reading; KmIo *io; } File;
static KmPeer *peer; static unsigned front_flags;
static bool attached,hangup,suspended,exiting; static int status=1; static KmBuf reason,exec_text,path_text;
static File files[64];

static void leave_with(int value, const char *why) { status=value; km_buf_clear(&reason); km_buf_add_string(&reason,why); }
static void leave(int value, const char *why) { leave_with(value,why); km_loop_stop(); }
static void write_all(int fd, const void *data, size_t n) {
    const char *p=data;
    while(n) {
        ssize_t done=write(fd,p,n);
        if(done>0) { p+=done; n-=(size_t)done; }
        else if(done<0 && errno==EINTR) continue;
        /* The terminal was made non-blocking by someone else who shares it. */
        else if(done<0 && (errno==EAGAIN || errno==EWOULDBLOCK)) { struct pollfd w={fd,POLLOUT,0}; poll(&w,1,-1); }
        else return;
    }
}
static File *file_find(int stream) {
    for(size_t i=0;i<KM_COUNT(files);++i) if(files[i].fd>=0 && files[i].stream==stream) return &files[i];
    return NULL;
}
static void file_close(File *f, int error, bool answer) {
    km_io_remove(f->io); f->io=NULL;
    if(f->fd>2) close(f->fd);
    f->fd=-1;
    if(answer) km_peer_send(peer,KM_MSG_FILE_END,f->stream,(uint32_t)error,"",0);
}
static void file_ready(void *data, int fd, short events) {
    File *f=data; char bytes[KM_WIRE_DATA]; (void)events;
    /* Do not read faster than the server takes it. */
    if(km_peer_pending(peer)>1024*1024) { if(!km_peer_flush(peer)) return; }
    ssize_t n=read(fd,bytes,sizeof(bytes));
    if(n>0) km_peer_send(peer,KM_MSG_FILE_DATA,f->stream,0,bytes,(size_t)n);
    else if(n==0 || (errno!=EINTR && errno!=EAGAIN)) file_close(f,n?errno:0,true);
}
static void file_open(const KmMessage *m, bool reading) {
    File *f=NULL; const char *path=km_buf_string(&path_text);
    for(size_t i=0;i<KM_COUNT(files) && !f;++i) if(files[i].fd<0) f=&files[i];
    int error=EMFILE,fd=-1;
    if(f) {
        if(!strcmp(path,"-")) { fd=dup(reading?0:1); error=errno; }
        else {
            fd=reading?open(path,O_RDONLY|O_CLOEXEC):
                open(path,O_WRONLY|O_CREAT|O_CLOEXEC|(m->flags&(O_APPEND|O_TRUNC)),0644);
            error=errno;
        }
    }
    if(fd<0) { km_peer_send(peer,KM_MSG_FILE_END,m->value,(uint32_t)error,"",0); return; }
    *f=(File){.stream=m->value,.fd=fd,.reading=reading};
    if(!reading) return;
    struct stat st;
    /* poll() says nothing useful about plain files, and epoll refuses them. Reading in
     * steps through the loop works for both. */
    if(fstat(fd,&st)==0 && S_ISDIR(st.st_mode)) { file_close(f,EISDIR,true); return; }
    f->io=km_io_add(fd,POLLIN,file_ready,f);
}
static void run_lock(const char *command) {
    int ignored=system(command); (void)ignored;
    km_peer_send(peer,KM_MSG_UNLOCK,0,0,"",0);
}
static void received(void *data, KmMessage *m) {
    (void)data;
    if(!m) { leave(1,"server exited unexpectedly"); return; }
    for(unsigned i=0;i<m->fd_count;++i) close(m->fds[i]);
    File *f;
    switch(m->type) {
    case KM_MSG_ATTACHED: attached=true; break;
    case KM_MSG_OUTPUT: write_all(m->value==2?2:1,m->data,m->length); break;
    case KM_MSG_EXIT:
        if(!exiting) { exiting=true; km_buf_clear(&reason); }
        km_buf_add(&reason,m->data,m->length);
        front_flags|=m->flags&KM_CLIENT_WAIT_EXIT;
        if(!m->more) { status=m->value; km_loop_stop(); }
        break;
    case KM_MSG_HANGUP: hangup=true; break;
    case KM_MSG_SUSPEND:
        /* SIGTSTP is not watched, so this stops here. SIGCONT is, and answers with WAKEUP. */
        suspended=true; signal(SIGTSTP,SIG_DFL); kill(getpid(),SIGTSTP);
        break;
    case KM_MSG_LOCK: run_lock((char *)m->data); break;
    case KM_MSG_EXEC: km_buf_add(&exec_text,m->data,m->length); if(!m->more) km_loop_stop(); break;
    case KM_MSG_FILE_READ: case KM_MSG_FILE_OPEN:
        km_buf_add(&path_text,m->data,m->length);
        if(m->more) break;
        file_open(m,m->type==KM_MSG_FILE_READ); km_buf_clear(&path_text); break;
    case KM_MSG_FILE_CANCEL: if((f=file_find(m->value))) file_close(f,0,false); break;
    case KM_MSG_FILE_WRITE:
        if((f=file_find(m->value)) && !f->error) {
            const uint8_t *p=m->data; size_t left=m->length;
            while(left) {
                ssize_t n=write(f->fd,p,left);
                if(n>0) { p+=n; left-=(size_t)n; }
                else if(n<0 && errno==EINTR) continue;
                else { f->error=n<0?errno:EIO; break; }
            }
        }
        break;
    case KM_MSG_FILE_CLOSE: if((f=file_find(m->value))) file_close(f,f->error,true); break;
    default: break; /* a newer server */
    }
}
static const int watched[]={SIGWINCH,SIGTERM,SIGHUP,SIGINT,SIGQUIT,SIGCONT};
static void no_answer(void *data) { (void)data; km_loop_stop(); }
/* The server gives the terminal back before the reason is printed there. */
static void ask_to_leave(const char *why) {
    static KmTimer wait; static bool asked;
    leave_with(1,why); if(asked) { km_loop_stop(); return; }
    asked=true; km_timer_start(&wait,3000,no_answer,NULL); km_peer_send(peer,KM_MSG_LEAVING,1,0,why,strlen(why));
}
static void on_signal(int sig) {
    if(sig==SIGWINCH) km_peer_send(peer,KM_MSG_RESIZE,0,0,"",0);
    else if(sig==SIGCONT) { if(suspended) { suspended=false; km_peer_send(peer,KM_MSG_WAKEUP,0,0,"",0); } }
    /* Only a client that shows something on a terminal says why it ends. */
    else if((!attached || front_flags&(KM_CLIENT_CONTROL|KM_CLIENT_CONTROL_QUIET)) && (sig==SIGHUP || sig==SIGTERM)) leave(0,"");
    else if(sig==SIGHUP || sig==SIGTERM) ask_to_leave(suspended?"":sig==SIGHUP?"lost tty":"terminated");
    else if(!attached) { signal(sig,SIG_DFL); sigset_t set; sigemptyset(&set); sigaddset(&set,sig);
        sigprocmask(SIG_UNBLOCK,&set,NULL); kill(getpid(),sig); }
}

/* Starts a server if nobody else is doing it. Returns a connection or -1 after printing why. */
static int start_server(char *path, unsigned flags) {
    char *lock_path=km_printf("%s.lock",path);
    int lock=open(lock_path,O_WRONLY|O_CREAT|O_CLOEXEC,0600); km_free(lock_path);
    if(lock>=0) while(flock(lock,LOCK_EX)<0 && errno==EINTR);
    /* Someone may have started it while we waited for the lock. */
    int fd=km_socket_connect(path);
    if(fd>=0) { if(lock>=0) close(lock); return fd; }
    int listener=km_socket_listen(path);
    if(listener<0) {
        fprintf(stderr,"error creating %s (%s)\n",path,strerror(errno));
        if(lock>=0) close(lock);
        return -1;
    }
    if(flags&KM_CLIENT_NO_FORK) { if(lock>=0) close(lock); km_server_run(listener,path,true); }
    pid_t pid=fork();
    if(!pid) {
        if(lock>=0) close(lock);
        km_loop_after_fork(); km_server_run(listener,path,false);
    }
    if(pid<0) { fprintf(stderr,"fork failed: %s\n",strerror(errno)); close(listener); if(lock>=0) close(lock); return -1; }
    /* The socket already listens, so this cannot come too early. */
    fd=km_socket_connect(path); int saved=errno;
    close(listener); if(lock>=0) close(lock);
    /* The server detaches with a second fork. */
    while(waitpid(pid,NULL,0)<0 && errno==EINTR);
    if(fd<0) fprintf(stderr,"error connecting to %s (%s)\n",path,strerror(saved));
    return fd;
}
static bool wants_server(int argc, char **argv) {
    if(!argc) return true;
    KmArg *values=km_alloc((size_t)argc*sizeof(*values)); char *error=NULL; bool wants=false;
    for(int i=0;i<argc;++i) values[i].string=km_strdup(argv[i]);
    KmParseInput input={.flags=KM_PARSE_ONLY};
    KmCommandList *list=km_parse_arguments(values,(unsigned)argc,&input,&error);
    for(int i=0;i<argc;++i) km_free(values[i].string);
    km_free(values); km_free(error); /* the server reports errors, if there is one */
    if(!list) return false;
    for(size_t i=0;i<km_commands_count(list);++i) if(km_commands_at(list,i)->entry->flags&KM_CMD_START_SERVER) wants=true;
    km_commands_free(list);
    return wants;
}
static void send_text(KmMessageType type, const char *text) { if(text) km_peer_send(peer,type,0,0,text,strlen(text)); }
static void hello(int argc, char **argv, const char *features) {
    KmHello h={.version=KM_WIRE_VERSION,.flags=front_flags,.pid=getpid(),.utf8=(front_flags&KM_CLIENT_UTF8)!=0};
    int fds[2]={0,1}; unsigned count=fcntl(0,F_GETFD)<0 || fcntl(1,F_GETFD)<0?0:2;
    km_peer_send_fds(peer,KM_MSG_HELLO,&h,sizeof(h),fds,count);
    const char *term=getenv("TERM"),*pwd=getenv("PWD"); send_text(KM_MSG_TERM,term?term:"");
    if(isatty(0)) {
        send_text(KM_MSG_TTYNAME,ttyname(0));
        KmStrings entries={0}; char *error=NULL;
        if(term && !km_terminfo_read(term,&entries,&error))
            for(size_t i=0;i<entries.count;++i) send_text(KM_MSG_TERMINFO,entries.items[i]);
        km_strings_free(&entries); km_free(error);
    }
    /* PWD keeps the path the user sees through symbolic links. */
    char here[PATH_MAX],real[PATH_MAX];
    if(!getcwd(here,sizeof(here))) { const char *home=getenv("HOME"); snprintf(here,sizeof(here),"%s",home?home:"/"); }
    send_text(KM_MSG_CWD,pwd && *pwd=='/' && realpath(pwd,real) && !strcmp(real,here)?pwd:here);
    send_text(KM_MSG_FEATURES,features);
    extern char **environ;
    for(char **p=environ;*p;++p) send_text(KM_MSG_ENVIRON,*p);
    for(int i=0;i<argc;++i) send_text(KM_MSG_ARGUMENT,argv[i]);
    km_peer_send(peer,KM_MSG_RUN,0,0,"",0);
}
/* The program around us may still be reading; it says with an empty line that it is done. */
static void wait_empty_line(void) {
    bool start=true; char c;
    for(;;) {
        ssize_t n=read(0,&c,1); if(n<0 && errno==EINTR) continue;
        if(n<=0 || (c=='\n' && start)) return;
        start=c=='\n';
    }
}
int km_front_run(int argc, char **argv, unsigned flags, const char *features, char *path) {
    for(size_t i=0;i<KM_COUNT(files);++i) files[i].fd=-1;
    if(wants_server(argc,argv)) flags|=KM_CLIENT_START_SERVER;
    int fd=km_socket_connect(path);
    if(fd<0 && (errno==ECONNREFUSED || errno==ENOENT) && flags&KM_CLIENT_START_SERVER && !(flags&KM_CLIENT_NO_START)) {
        if((fd=start_server(path,flags))<0) return 1;
    } else if(fd<0) {
        if(errno==ECONNREFUSED) fprintf(stderr,"no server running on %s\n",path);
        else fprintf(stderr,"error connecting to %s (%s)\n",path,strerror(errno));
        return 1;
    }
    if(km_socket_user(fd)!=geteuid() && km_socket_user(fd)!=0) {
        fprintf(stderr,"error connecting to %s (%s)\n",path,strerror(EACCES)); return 1;
    }
    front_flags=flags; peer=km_peer_new(fd,received,NULL);
    struct termios saved; bool restore=false;
    if(flags&KM_CLIENT_CONTROL_QUIET) {
        if(tcgetattr(0,&saved)<0) { fprintf(stderr,"tcgetattr failed: %s\n",strerror(errno)); return 1; }
        struct termios raw=saved; cfmakeraw(&raw); raw.c_iflag=ICRNL|IXANY; raw.c_oflag=OPOST|ONLCR;
        raw.c_lflag=0; raw.c_cflag=CREAD|CS8|HUPCL; raw.c_cc[VMIN]=1; raw.c_cc[VTIME]=0;
        cfsetispeed(&raw,cfgetispeed(&saved)); cfsetospeed(&raw,cfgetospeed(&saved));
        tcsetattr(0,TCSANOW,&raw); restore=true;
    }
    km_signals_watch(watched,KM_COUNT(watched),on_signal); signal(SIGPIPE,SIG_IGN);
    hello(argc,argv,features);
    if(km_loop_run()<0) leave(1,"poll failed");
    km_peer_flush(peer);
    const char *why=km_buf_string(&reason);
    if(km_buf_length(&exec_text)) {
        char *command=km_buf_string(&exec_text),*shell=command; command+=strcspn(command,"\n");
        if(*command) *command++=0;
        km_peer_free(peer); km_signals_reset();
        const char *name=strrchr(shell,'/'); setenv("SHELL",shell,1);
        execl(shell,name?name+1:shell,"-c",command,(char *)NULL);
        fprintf(stderr,"exec failed: %s\n",strerror(errno)); return 1;
    }
    if(flags&(KM_CLIENT_CONTROL|KM_CLIENT_CONTROL_QUIET)) {
        /* The server made them non-blocking. A terminal that no longer reads must not hold us up. */
        struct pollfd room={.fd=1,.events=POLLOUT}; if(poll(&room,1,1000)>0) { km_block(0); km_block(1); }
        if(*why) printf("%%exit %s\n",why); else printf("%%exit\n");
        fflush(stdout); if(front_flags&KM_CLIENT_WAIT_EXIT) wait_empty_line();
        if(flags&KM_CLIENT_CONTROL_QUIET) printf("\033\\");
        fflush(stdout);
    } else if(attached) { if(*why) { printf("[%s]\n",why); fflush(stdout); } }
    else if(*why) fprintf(stderr,"%s\n",why);
    if(restore) tcsetattr(0,TCSAFLUSH,&saved);
    if(hangup) { pid_t parent=getppid(); if(parent>1) kill(parent,SIGHUP); }
    return status;
}
