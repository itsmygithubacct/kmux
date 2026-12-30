/* SPDX-License-Identifier: MIT */
#ifndef KMUX_EVENTS_H
#define KMUX_EVENTS_H
#include "format.h"
#include "model.h"

/* What happens in the server, for those who wait: hooks and wait-for -E. Events have the names of the
 * hooks, and users add their own that start with @. values has what the event is about, as hook_pane
 * and so on. km_notify() is the usual way to make one. */
typedef struct KmWatcher KmWatcher;
/* The callback may unwatch. */
KmWatcher *km_event_watch(const char *name, void (*)(void *data, const KmScope *, const KmFormat *values), void *data);
void km_event_unwatch(KmWatcher *);
/* Tells the watchers. */
void km_event_tell(const char *name, const KmScope *, KmFormat *values);
/* The same, and runs the hook, unless a hook made this happen. */
void km_event_fire(const char *name, const KmScope *, KmFormat *values);
/* Adds the values for these objects. Any can be NULL; index is added if it is not negative. */
void km_event_describe(KmFormat *values, const KmSession *, const KmWindow *, int index, const KmPane *, const KmClient *);

bool km_event_valid(const char *name);  /* a hook or @name */
void km_event_add_user(const char *name); /* set-hook made this @name an event */
bool km_event_is_user(const char *name);
#endif
