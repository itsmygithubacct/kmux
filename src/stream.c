/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "stream.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

/* One pass takes at most this much, so a program that prints without end cannot
 * keep keys and other panes waiting. */
enum { READ_LIMIT=64*1024, WRITE_LIMIT=256*1024 };

struct KmStream {
    int in,out;
    KmIo *in_io,*out_io; /* the same watcher when in==out */
    KmStreamCallbacks callbacks; void *data;
    KmBuf input,output;
    uint64_t written;
    bool paused,broken /* nobody takes the output any more */,closed,freed; int busy;
};

static void update(KmStream *s) {
    short in=s->closed || s->paused?0:POLLIN,out=km_buf_length(&s->output)?POLLOUT:0;
    if(s->in_io && s->in_io==s->out_io) km_io_events(s->in_io,in|out);
    else {
        if(s->in_io) km_io_events(s->in_io,in);
        if(s->out_io) km_io_events(s->out_io,out);
    }
}
static void release(KmStream *s) {
    km_io_remove(s->in_io); if(s->out_io!=s->in_io) km_io_remove(s->out_io);
    s->in_io=s->out_io=NULL;
    if(s->in>=0) close(s->in);
    if(s->out>=0 && s->out!=s->in) close(s->out);
    s->in=s->out=-1;
}
static void destroy(KmStream *s) { km_buf_free(&s->input); km_buf_free(&s->output); km_free(s); }
static void finish(KmStream *s, int error) {
    if(s->closed) return;
    s->closed=true; km_buf_clear(&s->output); release(s);
    if(s->callbacks.closed) s->callbacks.closed(s->data,error);
}
/* Who was written to has gone, but what it wrote before may still be there to read. Reading finds the end. */
static void cannot_write(KmStream *s, int error) {
    if(s->in<0) { finish(s,error); return; }
    s->broken=true; km_buf_clear(&s->output);
    if(s->out!=s->in) { km_io_remove(s->out_io); s->out_io=NULL; close(s->out); s->out=-1; }
}
/* Other programs have the terminal of a client open as well, and each of them can make it block again. That must
 * not stop the server, so this looks before it reads or writes. */
static void keep_nonblocking(int fd) { int flags=fcntl(fd,F_GETFL); if(flags>=0 && !(flags&O_NONBLOCK)) fcntl(fd,F_SETFL,flags|O_NONBLOCK); }
static bool more_to_read(int fd) { struct pollfd in={fd,POLLIN,0}; return poll(&in,1,0)>0; }
static void do_write(KmStream *s) {
    size_t total=0; bool had=km_buf_length(&s->output)!=0;
    keep_nonblocking(s->out);
    while(km_buf_length(&s->output) && total<WRITE_LIMIT) {
        ssize_t n=write(s->out,km_buf_data(&s->output),km_buf_length(&s->output));
        if(n>0) { km_buf_consume(&s->output,(size_t)n); s->written+=(uint64_t)n; total+=(size_t)n; }
        else if(n<0 && errno==EINTR) continue;
        else if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK)) break;
        else { cannot_write(s,n<0?errno:EIO); return; }
    }
    if(had && !km_buf_length(&s->output) && s->callbacks.drained) s->callbacks.drained(s->data);
}
static void do_read(KmStream *s) {
    size_t total=0; int error=0; bool ended=false;
    while(total<READ_LIMIT) {
        ssize_t n=read(s->in,km_buf_reserve(&s->input,16384),16384);
        if(n>0) { s->input.end+=(size_t)n; total+=(size_t)n; if(!more_to_read(s->in)) break; continue; }
        if(n<0 && errno==EINTR) continue;
        if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK)) break;
        /* Linux reports EIO on a PTY once nothing has the other side open. */
        ended=true; error=n<0 && errno!=EIO?errno:0; break;
    }
    if(total && s->callbacks.read) s->callbacks.read(s->data,&s->input);
    if(ended && !s->freed) finish(s,error);
}
static void ready(void *data, int fd, short events) {
    KmStream *s=data;
    ++s->busy;
    if(events&(POLLOUT|POLLERR) && fd==s->out && km_buf_length(&s->output)) do_write(s);
    if(!s->freed && !s->closed && fd==s->in) {
        /* While paused, a hangup must not spin the loop: stop watching until resumed. */
        if(s->paused) { if(events&(POLLHUP|POLLERR)) {
            km_io_remove(s->in_io); if(s->out_io==s->in_io) s->out_io=NULL;
            s->in_io=NULL; } }
        else if(events&(POLLIN|POLLHUP|POLLERR|POLLNVAL)) do_read(s);
    } else if(!s->freed && !s->closed && !s->broken && events&(POLLERR|POLLHUP|POLLNVAL)) cannot_write(s,EPIPE);
    --s->busy;
    if(s->freed) { if(!s->busy) destroy(s); }
    else update(s);
}
KmStream *km_stream_new(int in, int out, const KmStreamCallbacks *callbacks, void *data) {
    KmStream *s=km_alloc(sizeof(*s));
    s->in=in; s->out=out; s->callbacks=*callbacks; s->data=data;
    if(in>=0) { km_nonblock(in); km_cloexec(in); s->in_io=km_io_add(in,POLLIN,ready,s); }
    if(out>=0 && out!=in) { km_nonblock(out); km_cloexec(out); s->out_io=km_io_add(out,0,ready,s); }
    else if(out>=0) s->out_io=s->in_io;
    return s;
}
void km_stream_free(KmStream *s) {
    if(!s || s->freed) return;
    s->freed=true; release(s);
    if(!s->busy) destroy(s);
}
void km_stream_write(KmStream *s, const void *data, size_t n) {
    if(s->closed || s->freed || s->broken || s->out<0 || !n) return;
    km_buf_add(&s->output,data,n); update(s);
}
size_t km_stream_pending(const KmStream *s) { return km_buf_length(&s->output); }
uint64_t km_stream_written(const KmStream *s) { return s->written; }
bool km_stream_flush(KmStream *s, unsigned most_ms) {
    uint64_t end=km_now_ms()+most_ms;
    if(s->out>=0) keep_nonblocking(s->out);
    while(!s->closed && !s->freed && km_buf_length(&s->output)) {
        ssize_t n=write(s->out,km_buf_data(&s->output),km_buf_length(&s->output));
        if(n>0) { km_buf_consume(&s->output,(size_t)n); s->written+=(uint64_t)n; continue; }
        if(n<0 && errno==EINTR) continue;
        uint64_t now=km_now_ms(); if(now>=end || (n<0 && errno!=EAGAIN && errno!=EWOULDBLOCK)) return false;
        struct pollfd wait={s->out,POLLOUT,0}; poll(&wait,1,(int)(end-now));
    }
    return !km_buf_length(&s->output);
}
void km_stream_discard(KmStream *s) { km_buf_clear(&s->output); update(s); }
void km_stream_pause(KmStream *s, bool paused) {
    if(s->paused==paused || s->closed) return;
    s->paused=paused;
    if(!paused && !s->in_io && s->in>=0) {
        s->in_io=km_io_add(s->in,POLLIN,ready,s);
        if(s->out==s->in) s->out_io=s->in_io;
    }
    update(s);
}
void km_stream_drain(KmStream *s) {
    if(s->closed || s->freed || s->busy) return;
    /* The callbacks may free the stream, but not before this is done with it. */
    ++s->busy; do_read(s); --s->busy;
    if(s->freed) destroy(s); else update(s);
}
bool km_stream_closed(const KmStream *s) { return s->closed; }
int km_stream_fd(const KmStream *s) { return s->in; }
