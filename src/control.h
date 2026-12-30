/* SPDX-License-Identifier: MIT */
#ifndef KMUX_CONTROL_H
#define KMUX_CONTROL_H
#include "model.h"
/* Control mode (-C): a program instead of a person reads our output, as lines of text. */
void km_control_start(KmClient *);
void km_control_stop(KmClient *);
void km_control_ready(KmClient *);                /* its first command is done; now read more */
void km_control_line(KmClient *, const char *, ...) KM_PRINTF(2,3);   /* an answer */
void km_control_notice(KmClient *, const char *, ...) KM_PRINTF(2,3); /* waits for the end of an answer */
void km_control_event(const char *event, KmSession *, KmWindow *, KmPane *, KmClient *);
bool km_control_idle(const KmClient *);           /* nothing left to send */
#endif
