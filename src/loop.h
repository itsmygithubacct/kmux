/* SPDX-License-Identifier: MIT */
#ifndef KMUX_LOOP_H
#define KMUX_LOOP_H
#include "base.h"
#include <poll.h>

/* The event loop: one poll() that sleeps until a descriptor is ready, the next
 * timer is due or a signal arrives. There is one loop per process. Callbacks may
 * add, change or remove any watcher, including the one that is running. */

typedef struct KmIo KmIo;
typedef void (*KmIoCallback)(void *data, int fd, short events);
/* events is a mask of POLLIN and POLLOUT. POLLHUP and POLLERR are always reported.
 * The caller still owns the descriptor and must remove the watcher before closing. */
KmIo *km_io_add(int fd, short events, KmIoCallback, void *data);
void km_io_events(KmIo *, short events);
void km_io_remove(KmIo *);

/* Embed a timer in its owner. A zeroed timer is valid and idle. Starting a running
 * timer moves it. It fires once; start it again for a repeating one. */
typedef struct KmTimer {
    uint64_t due;
    void (*callback)(void *);
    void *data;
    size_t slot; /* heap position + 1, 0 when idle */
} KmTimer;
void km_timer_start(KmTimer *, uint64_t delay_ms, void (*callback)(void *), void *data);
void km_timer_stop(KmTimer *);
static inline bool km_timer_running(const KmTimer *t) { return t->slot!=0; }

/* Signals arrive as ordinary callbacks, never inside a handler. The set replaces the
 * previous one. Blocks the signals, so a child must call km_signals_reset(). */
typedef void (*KmSignalCallback)(int signal);
int km_signals_watch(const int *signals, size_t count, KmSignalCallback);
void km_signals_reset(void); /* in a child, before exec: default handlers, empty mask */

/* Runs once before each sleep, after all callbacks. Used to redraw clients once for
 * any number of changes. */
void km_loop_before_sleep(void (*callback)(void));
int km_loop_run(void);       /* until km_loop_stop(); -1 with errno if poll() fails */
int km_loop_step(int timeout_ms); /* one pass, -1 waits as long as needed */
void km_loop_stop(void);
void km_loop_after_fork(void); /* in a child that keeps running: drop all watchers and timers */
#endif
