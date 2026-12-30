/* SPDX-License-Identifier: MIT */
#ifndef KMUX_JOBS_H
#define KMUX_JOBS_H
#include "queue.h"

/* Shell commands the server runs in the background: run-shell, if-shell, copy-pipe and #(...). */
typedef struct KmJob KmJob;
enum { KM_JOB_NO_WAIT=1,       /* the server may exit while it runs */
       KM_JOB_KEEP_INPUT=2,    /* do not close its input once everything has been written */
       KM_JOB_DEFAULT_SHELL=4, /* the option, not /bin/sh */
       KM_JOB_ERRORS=8 };      /* read its stderr as well */
typedef struct {
    void (*output)(void *data, KmBuf *);           /* new bytes; may be NULL. Consume what was used. */
    /* It ended and closed its output. status is from waitpid(). The job is freed after this. */
    void (*done)(void *data, KmBuf *rest, int status);
} KmJobCallbacks;
/* NULL if it cannot start. extra may be NULL. */
KmJob *km_job_run(const char *command, const KmEnviron *extra, KmSession *, const char *folder,
                  unsigned flags, const KmJobCallbacks *, void *data);
void km_job_write(KmJob *, const void *, size_t);
void km_job_free(KmJob *);          /* stops it; done is not called */
void km_jobs_stop_all(void);        /* asks every job to end */
bool km_jobs_running(void);         /* any that the server waits for */
void km_jobs_print(KmItem *, bool blank); /* show-messages -J. blank: an empty line first, if there are any */

/* The environment of a program started for this session (NULL: none), with TERM and TMUX. */
KmEnviron *km_program_environ(const KmSession *, bool without_terminal);
/* In a child, before exec: that environment, the folder (or home, or /) and nothing else open. */
void km_child_prepare(KmEnviron *takes, const char *folder);
#endif
