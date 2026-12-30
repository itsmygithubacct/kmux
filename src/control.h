/* SPDX-License-Identifier: MIT */
#ifndef KMUX_CONTROL_H
#define KMUX_CONTROL_H
#include "model.h"
/* Control mode (-C): a program instead of a person reads our output, as lines of text. */
void km_control_start(KmClient *);
void km_control_stop(KmClient *);
void km_control_ready(KmClient *);                /* its first command is done; now read more */
void km_control_leaving(KmClient *);              /* takes no more commands, and gets answers but no more output */
void km_control_give_up(KmClient *);              /* it does not read: forget everything */
bool km_control_idle(const KmClient *);           /* nothing left to send */
void km_control_before_sleep(void);

void km_control_line(KmClient *, const char *, ...) KM_PRINTF(2,3);   /* an answer */
void km_control_notice(KmClient *, const char *, ...) KM_PRINTF(2,3); /* waits for the end of an answer */
void km_control_guard(KmClient *, const char *word /* begin, end or error */, int64_t time, uint64_t number, bool from_control);
void km_control_event(const char *event, KmSession *, KmWindow *, KmPane *, KmClient *);
void km_control_buffer(const char *event, const char *name); /* for km_buffers_on_change() */

/* refresh-client -A, -B and -C. They do nothing for a client that is not in control mode. */
typedef enum { KM_CONTROL_ON, KM_CONTROL_OFF, KM_CONTROL_CONTINUE, KM_CONTROL_PAUSE } KmControlPane;
void km_control_set_pane(KmClient *, KmPane *, KmControlPane);
void km_control_subscribe(KmClient *, const char *text); /* NAME:WHAT:FORMAT, or NAME to end it */
/* Set km_client.changed_size (for the whole client) or call this (for one window), then km_windows_fit(). */
void km_control_set_size(KmClient *, uint32_t window, unsigned cols, unsigned rows);
void km_control_unset_size(KmClient *, uint32_t window);
bool km_control_size(const KmClient *, uint32_t window, unsigned *cols, unsigned *rows); /* false if not set */

void km_control_forget_panes(KmClient *);         /* after a change of KM_CLIENT_NO_OUTPUT */
void km_control_forget_output(KmPane *);          /* respawn-pane: what it wrote before no longer counts */
#endif
