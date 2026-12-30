/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "jobs.h"
#include "cmd.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

/* A job is over when it has exited and nobody holds its output open. Either can come first. */
struct KmJob {
    char *command; pid_t pid; int status; unsigned flags; KmStream *io; KmBuf rest;
    bool exited,closed; KmTimer input_timer; KmJobCallbacks call; void *data;
};
static KmList jobs; /* newest last */
enum { OUTPUT_LIMIT=64*1024*1024 }; /* unread output of one job */

static void release(KmJob *job) {
    km_list_remove(&jobs,job);
    km_timer_stop(&job->input_timer);
    if(job->io) km_stream_free(job->io);
    km_buf_free(&job->rest); km_free(job->command); km_free(job);
}
static void finish(KmJob *job) {
    if(!job->exited || !job->closed) return;
    /* The callback may start or stop other jobs, but this one is out of the list and safe. */
    km_list_remove(&jobs,job);
    if(job->call.done) job->call.done(job->data,&job->rest,job->status);
    release(job);
}
static void on_read(void *data, KmBuf *input) {
    KmJob *job=data;
    km_buf_add(&job->rest,km_buf_data(input),km_buf_length(input)); km_buf_clear(input);
    /* Output without end must not take all memory: keep the newest part. */
    if(km_buf_length(&job->rest)>OUTPUT_LIMIT) km_buf_consume(&job->rest,km_buf_length(&job->rest)-OUTPUT_LIMIT);
    if(job->call.output) job->call.output(job->data,&job->rest);
}
static void on_drained(void *data) {
    KmJob *job=data;
    if(!(job->flags&KM_JOB_KEEP_INPUT) && !job->closed && !km_stream_pending(job->io)) shutdown(km_stream_fd(job->io),SHUT_WR);
}
static void on_closed(void *data, int error) { KmJob *job=data; (void)error; job->closed=true; finish(job); }
static void on_exit_status(void *data, int status) {
    KmJob *job=data;
    job->status=status; job->exited=true; job->pid=-1;
    finish(job);
}

KmEnviron *km_program_environ(const KmSession *session, bool without_terminal) {
    KmEnviron *environ=km_environ_new();
    km_environ_copy(km_server.environ,environ);
    if(session) km_environ_copy(session->environ,environ);
    if(!without_terminal) {
        km_environ_set(environ,"TERM",km_options_string(km_server.options,"default-terminal"),false);
        km_environ_set(environ,"TERM_PROGRAM","tmux",false); /* programs look for this name */
        km_environ_set(environ,"TERM_PROGRAM_VERSION",KMUX_TMUX_VERSION,false);
        km_environ_set(environ,"COLORTERM","truecolor",false);
    }
    static const char *const systemd[]={"LISTEN_PID","LISTEN_FDS","LISTEN_FDNAMES"};
    for(size_t i=0;i<KM_COUNT(systemd);++i) km_environ_clear(environ,systemd[i]);
    char *inside=km_printf("%s,%ld,%d",km_server.socket_path,(long)getpid(),session?(int)session->id:-1);
    km_environ_set(environ,"TMUX",inside,false); km_free(inside);
    return environ;
}
void km_child_prepare(KmEnviron *wanted, const char *folder) {
    if(folder) {
        const char *places[]={folder,km_home(),"/"}; size_t i=0;
        while(i<KM_COUNT(places) && chdir(places[i])) ++i;
        if(i==KM_COUNT(places)) _exit(1);
        km_environ_set(wanted,"PWD",places[i],false);
    }
    environ=km_environ_vector(wanted);
    closefrom(STDERR_FILENO+1);
}
static _Noreturn void child(int fd, const char *shell, const char *command, KmEnviron *environ, const char *folder, unsigned flags) {
    km_signals_reset();
    if(dup2(fd,STDIN_FILENO)<0 || dup2(fd,STDOUT_FILENO)<0) _exit(1);
    int errors=flags&KM_JOB_ERRORS?fd:open("/dev/null",O_RDWR);
    if(errors<0 || dup2(errors,STDERR_FILENO)<0) _exit(1);
    if(flags&KM_JOB_DEFAULT_SHELL) km_environ_set(environ,"SHELL",shell,false);
    km_child_prepare(environ,folder);
    const char *name=strrchr(shell,'/');
    execl(shell,name?name+1:shell,"-c",command,(char *)NULL);
    _exit(1);
}
KmJob *km_job_run(const char *command, const KmEnviron *extra, KmSession *session, const char *folder,
                  unsigned flags, const KmJobCallbacks *callbacks, void *data) {
    static const KmStreamCallbacks stream={.read=on_read,.drained=on_drained,.closed=on_closed};
    int ends[2];
    if(socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,ends)) return NULL;
    /* The configuration may want to see the TERM of the outside terminal. */
    KmEnviron *environ=km_program_environ(session,!km_server.config_done);
    if(extra) km_environ_copy(extra,environ);
    const char *shell=flags&KM_JOB_DEFAULT_SHELL?km_shell_for(session):"/bin/sh";
    pid_t pid=fork();
    if(!pid) child(ends[1],shell,command,environ,folder,flags);
    km_environ_free(environ); close(ends[1]);
    if(pid<0) { close(ends[0]); return NULL; }
    km_nonblock(ends[0]);
    KmJob *job=km_alloc(sizeof(*job));
    *job=(KmJob){.command=km_strdup(command),.pid=pid,.flags=flags,.call=*callbacks,.data=data};
    job->io=km_stream_new(ends[0],ends[0],&stream,job);
    /* A command that reads its input must see the end of it, even if nobody writes anything. */
    km_timer_start(&job->input_timer,0,on_drained,job);
    km_list_add(&jobs,job);
    km_server_reaped(pid,on_exit_status,job);
    km_log("run job %s, pid %ld",command,(long)pid);
    return job;
}
void km_job_write(KmJob *job, const void *bytes, size_t length) {
    if(length && !job->closed) km_stream_write(job->io,bytes,length);
}
void km_job_free(KmJob *job) {
    if(!job) return;
    km_server_reaped_cancel(job);
    if(job->pid>0) kill(job->pid,SIGTERM);
    release(job);
}
void km_jobs_stop_all(void) {
    for(size_t i=0;i<jobs.count;++i) { const KmJob *job=jobs.items[i]; if(job->pid>0) kill(job->pid,SIGTERM); }
}
bool km_jobs_running(void) {
    for(size_t i=0;i<jobs.count;++i) { const KmJob *job=jobs.items[i]; if(!(job->flags&KM_JOB_NO_WAIT) && !job->exited && !job->closed) return true; }
    return false;
}
void km_jobs_print(KmItem *item, bool blank) {
    if(blank && jobs.count) km_item_print(item,"%s","");
    for(size_t i=0;i<jobs.count;++i) {
        const KmJob *job=jobs.items[jobs.count-1-i];
        km_item_print(item,"Job %zu: %s [fd=%d, pid=%ld, status=%d]",i,job->command,job->closed?-1:km_stream_fd(job->io),(long)job->pid,job->status);
    }
}
