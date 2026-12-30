/* SPDX-License-Identifier: MIT */
#ifndef KMUX_MONITOR_H
#define KMUX_MONITOR_H
#include "model.h"
/* Formats that are expanded each second, with a call when one gives something new. For the
 * subscriptions of control clients (refresh-client -B) and for set-hook -B. */
typedef enum { KM_MONITOR_SESSION, KM_MONITOR_PANE, KM_MONITOR_PANES, KM_MONITOR_WINDOW, KM_MONITOR_WINDOWS } KmMonitorKind;
typedef struct {
    const char *name,*value,*before; /* before: NULL the first time */
    KmClient *client; KmSession *session;
    KmWinlink *place; KmPane *pane;  /* NULL if the kind has none */
} KmMonitorChange;
enum { KM_MONITOR_FIRST=1,           /* call for the first value too */
       KM_MONITOR_TRUE=2 };          /* only for values that are true */
typedef struct KmMonitor KmMonitor;
/* Looks at the client's session, or at this one, or with neither at the first. */
KmMonitor *km_monitor_new(KmClient *, KmSession *, void (*changed)(void *, const KmMonitorChange *), void *data);
void km_monitor_free(KmMonitor *);
/* "NAME:WHAT:FORMAT", where WHAT is empty, %N, %*, @N or @*. False if it is not that. */
bool km_monitor_parse(const char *text, char **name, KmMonitorKind *, uint32_t *id, char **format);
void km_monitor_add(KmMonitor *, const char *name, KmMonitorKind, uint32_t id, const char *format, unsigned flags);
void km_monitor_remove(KmMonitor *, const char *name);
bool km_monitor_fired(const KmMonitor *, const char *name, unsigned *count, int64_t *time);
#endif
