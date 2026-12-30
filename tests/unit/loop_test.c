/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "stream.h"
#include "test.h"
#include <errno.h>
#include <fcntl.h>
#include <pty.h>
#include <signal.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

static char order[32]; static KmTimer a,b,c,again; static int repeats,signals_seen;
static void mark(void *data) { strcat(order,data); }
static void stop_b(void *data) { mark(data); km_timer_stop(&b); }
static void repeat(void *data) { (void)data; if(++repeats<5) km_timer_start(&again,0,repeat,NULL); else km_loop_stop(); }
static void on_signal(int sig) { CHECK_INT(sig,SIGUSR1); ++signals_seen; km_loop_stop(); }

typedef struct { KmStream *stream; size_t received; bool ordered; int closed,error,drained; bool free_on_read; } Peer;
static void received(void *data, KmBuf *in) {
    Peer *p=data;
    while(km_buf_length(in)) {
        if(*km_buf_data(in)!=(uint8_t)(p->received%251)) p->ordered=false;
        ++p->received; km_buf_consume(in,1);
    }
    if(p->free_on_read) { km_stream_free(p->stream); p->stream=NULL; km_loop_stop(); }
}
static void drained(void *data) { ++((Peer *)data)->drained; }
static void closed(void *data, int error) { Peer *p=data; ++p->closed; p->error=error; km_loop_stop(); }
static const KmStreamCallbacks callbacks={received,drained,closed};

int main(void) {
    alarm(20); /* a loop that never stops fails the test */
    signal(SIGPIPE,SIG_IGN);
    km_timer_start(&c,30,mark,"c"); km_timer_start(&a,10,stop_b,"a"); km_timer_start(&b,20,mark,"b");
    km_timer_start(&again,40,repeat,NULL);
    CHECK_INT(km_loop_run(),0); CHECK_TEXT(order,"ac"); CHECK_INT(repeats,5);
    CHECK(!km_timer_running(&a) && !km_timer_running(&again));
    /* Starting a running timer moves it. */
    order[0]=0; km_timer_start(&a,1,mark,"a"); km_timer_start(&b,15,mark,"b"); km_timer_start(&a,30,mark,"A");
    repeats=4; km_timer_start(&again,50,repeat,NULL); km_loop_run(); CHECK_TEXT(order,"bA");

    int usr1=SIGUSR1; CHECK_INT(km_signals_watch(&usr1,1,on_signal),0);
    raise(SIGUSR1); km_loop_run(); CHECK_INT(signals_seen,1);

    /* More data than a socket holds, so both sides have to wait for each other. */
    int fds[2]; CHECK_INT(socketpair(AF_UNIX,SOCK_STREAM,0,fds),0);
    Peer left={.ordered=true},right={.ordered=true};
    left.stream=km_stream_new(fds[0],fds[0],&callbacks,&left);
    right.stream=km_stream_new(fds[1],fds[1],&callbacks,&right);
    size_t total=3*1000*1000; uint8_t *bytes=km_alloc(total);
    for(size_t i=0;i<total;++i) bytes[i]=(uint8_t)(i%251);
    km_stream_write(left.stream,bytes,total);
    while(right.received<total) if(km_loop_step(1000)<0) break;
    CHECK_INT(right.received,total); CHECK(right.ordered); CHECK_INT(left.drained,1);
    CHECK_INT(km_stream_written(left.stream),total);
    /* Nothing is delivered while paused, and nothing is lost. */
    right.received=0; km_stream_pause(right.stream,true); km_stream_write(left.stream,bytes,1000);
    for(int i=0;i<5;++i) km_loop_step(5);
    CHECK_INT(right.received,0);
    km_stream_pause(right.stream,false);
    while(right.received<1000) if(km_loop_step(1000)<0) break;
    CHECK(right.ordered);
    /* The last bytes before a close still arrive, and close is reported once. */
    right.received=0; km_stream_write(left.stream,bytes,10); km_loop_step(5); km_stream_free(left.stream);
    km_loop_run(); CHECK_INT(right.received,10); CHECK_INT(right.closed,1); CHECK_INT(right.error,0);
    CHECK(km_stream_closed(right.stream)); km_stream_free(right.stream);
    /* Neither if there is something to write when the other side has gone, which fails. In a terminal, a socket and two pipes. */
    for(int kind=0;kind<3;++kind) {
        int back[2]; char line[]="\0\1\2\3\4"; Peer one={.ordered=true}; int to=-1; struct termios raw={0}; cfmakeraw(&raw); /* no echo */
        if(!kind) { CHECK_INT(openpty(&fds[0],&fds[1],NULL,&raw,NULL),0); to=fds[0]; }
        else if(kind==1) { CHECK_INT(socketpair(AF_UNIX,SOCK_STREAM,0,fds),0); to=fds[0]; }
        else { CHECK_INT(pipe(fds),0); CHECK_INT(pipe(back),0); to=back[1]; close(back[0]); }
        CHECK_INT(write(fds[1],line,5),5); one.stream=km_stream_new(fds[0],to,&callbacks,&one); close(fds[1]);
        km_stream_write(one.stream,"x",1); km_loop_run();
        CHECK_INT(one.received,5); CHECK(one.ordered); CHECK_INT(one.closed,1); CHECK_INT(one.error,0); CHECK_INT(km_stream_pending(one.stream),0);
        km_stream_write(one.stream,"x",1); CHECK_INT(km_stream_pending(one.stream),0); km_stream_free(one.stream);
    }
    /* A stream that only writes ends with the error. */
    CHECK_INT(pipe(fds),0); close(fds[0]); Peer giver={0}; giver.stream=km_stream_new(-1,fds[1],&callbacks,&giver); km_stream_write(giver.stream,"x",1);
    km_loop_run(); CHECK_INT(giver.closed,1); CHECK_INT(giver.error,EPIPE); km_stream_free(giver.stream);
    /* A stream may free itself from its own callback. */
    CHECK_INT(socketpair(AF_UNIX,SOCK_STREAM,0,fds),0);
    Peer self={.ordered=true,.free_on_read=true};
    self.stream=km_stream_new(fds[0],fds[0],&callbacks,&self);
    CHECK_INT(write(fds[1],"\0",1),1); km_loop_run(); CHECK(!self.stream);
    CHECK_INT(fcntl(fds[0],F_GETFD),-1); close(fds[1]); km_free(bytes);
    return test_result();
}
