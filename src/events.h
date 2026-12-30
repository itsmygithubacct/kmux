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

/* What else an event tells, on top of its objects: km_event_details() with km_format_add("hook_...") and these,
 * which add hook_NAME and, for sessions and windows, hook_NAME_name. NULL objects are skipped. */
KmFormat *km_event_details(void);
void km_event_session(KmFormat *, const char *name, const KmSession *);
void km_event_window(KmFormat *, const char *name, const KmWindow *);
void km_event_pane(KmFormat *, const char *name, const KmPane *);
KmFormat *km_event_sizes(unsigned cols, unsigned rows, unsigned old_cols, unsigned old_rows); /* hook_width and so on */
/* km_notify() with details, which it frees. */
void km_notify_with(const char *event, KmSession *, KmWindow *, KmPane *, KmClient *, KmFormat *details);

bool km_event_valid(const char *name);  /* a hook or @name */
void km_event_add_user(const char *name); /* set-hook made this @name an event */
bool km_event_is_user(const char *name);
#endif
