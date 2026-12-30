/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "loop.h"
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <string.h>
#include <sys/signalfd.h>
#include <unistd.h>

struct KmIo { int fd; short events; KmIoCallback callback; void *data; bool removed; };

static KmIo **ios; static size_t io_count,io_capacity;
static struct pollfd *polled; static size_t polled_capacity;
static KmTimer **heap; static size_t heap_count,heap_capacity;
static bool stopping,removed_any;
static int depth;
static void (*before_sleep)(void);
static int signal_fd=-1; static KmIo *signal_io; static KmSignalCallback signal_callback;

KmIo *km_io_add(int fd, short events, KmIoCallback callback, void *data) {
    if(io_count==io_capacity) {
        io_capacity=io_capacity?io_capacity*2:16;
        ios=km_realloc(ios,io_capacity,sizeof(*ios));
    }
    KmIo *io=km_alloc(sizeof(*io));
    *io=(KmIo){.fd=fd,.events=events,.callback=callback,.data=data};
    return ios[io_count++]=io;
}
void km_io_events(KmIo *io, short events) { io->events=events; }
static void sweep(void) {
    size_t kept=0;
    for(size_t i=0;i<io_count;++i) if(ios[i]->removed) km_free(ios[i]); else ios[kept++]=ios[i];
    io_count=kept; removed_any=false;
}
void km_io_remove(KmIo *io) {
    if(!io) return;
    /* The running pass may still hold this pointer. Free it when the pass is over. */
    io->removed=true; removed_any=true;
    if(!depth) sweep();
}

static bool earlier(size_t a, size_t b) { return heap[a]->due<heap[b]->due; }
static void place(size_t at, KmTimer *t) { heap[at]=t; t->slot=at+1; }
static void exchange(size_t a, size_t b) { KmTimer *t=heap[a]; place(a,heap[b]); place(b,t); }
static void sift(size_t at) {
    while(at && earlier(at,(at-1)/2)) { exchange(at,(at-1)/2); at=(at-1)/2; }
    for(;;) {
        size_t least=at,left=2*at+1;
        if(left<heap_count && earlier(left,least)) least=left;
        if(left+1<heap_count && earlier(left+1,least)) least=left+1;
        if(least==at) return;
        exchange(at,least); at=least;
    }
}
void km_timer_stop(KmTimer *t) {
    if(!t->slot) return;
    size_t at=t->slot-1; t->slot=0;
    KmTimer *last=heap[--heap_count];
    if(last!=t) { place(at,last); sift(at); }
}
void km_timer_start(KmTimer *t, uint64_t delay, void (*callback)(void *), void *data) {
    km_timer_stop(t);
    uint64_t now=km_now_ms();
    t->due=delay>UINT64_MAX-now?UINT64_MAX:now+delay; t->callback=callback; t->data=data;
    if(heap_count==heap_capacity) {
        heap_capacity=heap_capacity?heap_capacity*2:16;
        heap=km_realloc(heap,heap_capacity,sizeof(*heap));
    }
    place(heap_count++,t); sift(heap_count-1);
}

static void signals_ready(void *data, int fd, short events) {
    (void)data; (void)events;
    struct signalfd_siginfo info;
    while(read(fd,&info,sizeof(info))==(ssize_t)sizeof(info)) signal_callback((int)info.ssi_signo);
}
int km_signals_watch(const int *signals, size_t count, KmSignalCallback callback) {
    sigset_t set; sigemptyset(&set);
    for(size_t i=0;i<count;++i) sigaddset(&set,signals[i]);
    if(sigprocmask(SIG_BLOCK,&set,NULL)<0) return -1;
    int fd=signalfd(signal_fd,&set,SFD_NONBLOCK|SFD_CLOEXEC);
    if(fd<0) return -1;
    signal_callback=callback;
    if(signal_fd<0) { signal_fd=fd; signal_io=km_io_add(fd,POLLIN,signals_ready,NULL); }
    return 0;
}
void km_signals_reset(void) {
    for(int sig=1;sig<NSIG;++sig) signal(sig,SIG_DFL);
    sigset_t none; sigemptyset(&none); sigprocmask(SIG_SETMASK,&none,NULL);
}
void km_loop_after_fork(void) {
    for(size_t i=0;i<io_count;++i) km_free(ios[i]);
    io_count=0; removed_any=false;
    for(size_t i=0;i<heap_count;++i) heap[i]->slot=0;
    heap_count=0; before_sleep=NULL; stopping=false; depth=0;
    if(signal_fd>=0) close(signal_fd);
    signal_fd=-1; signal_io=NULL;
}

void km_loop_before_sleep(void (*callback)(void)) { before_sleep=callback; }
void km_loop_stop(void) { stopping=true; }

static int next_timeout(int limit) {
    if(!heap_count) return limit;
    uint64_t now=km_now_ms(),left=heap[0]->due>now?heap[0]->due-now:0;
    int wait=left>INT_MAX?INT_MAX:(int)left;
    return limit>=0 && limit<wait?limit:wait;
}
int km_loop_step(int limit) {
    if(before_sleep) before_sleep();
    if(polled_capacity<io_count) {
        polled_capacity=io_capacity;
        polled=km_realloc(polled,polled_capacity,sizeof(*polled));
    }
    size_t watched=io_count;
    /* A watcher without events still hears about hangups. */
    for(size_t i=0;i<watched;++i) polled[i]=(struct pollfd){ios[i]->fd,ios[i]->events,0};
    int ready=poll(polled,(nfds_t)watched,stopping?0:next_timeout(limit));
    if(ready<0 && errno!=EINTR) return -1;
    ++depth;
    for(size_t i=0;ready>0 && i<watched;++i) if(polled[i].revents) {
        --ready;
        if(!ios[i]->removed) ios[i]->callback(ios[i]->data,ios[i]->fd,polled[i].revents);
    }
    /* Only timers due now: one that restarts itself with no delay must not block I/O. */
    uint64_t now=km_now_ms();
    for(size_t left=heap_count;left && heap_count && heap[0]->due<=now;--left) {
        KmTimer *t=heap[0];
        km_timer_stop(t);
        t->callback(t->data);
    }
    if(!--depth && removed_any) sweep();
    return 0;
}
int km_loop_run(void) {
    stopping=false;
    while(!stopping) if(km_loop_step(-1)<0) return -1;
    return 0;
}
