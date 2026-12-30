/* SPDX-License-Identifier: MIT */
#ifndef KMUX_EDITOR_H
#define KMUX_EDITOR_H
#include "model.h"
/* The user's editor (the option editor) on a text, in a modal pane over the client's window. */
/* text is NULL if the editor failed or was killed, or the file is empty. */
typedef void KmEditorDone(void *data, const char *text, size_t);
uint32_t km_editor_open(KmClient *, const void *text, size_t, KmEditorDone *, void *data); /* a number, or 0 if it did not start */
void km_editor_cancel(uint32_t);           /* it goes on, but done() is not called */
pid_t km_editor_pid(uint32_t);             /* -1 if it has ended */
/* For every pane: when its program has ended, and from km_pane_free(). The second can come first. */
void km_editor_exited(const KmPane *, int status);
void km_editor_pane_gone(const KmPane *);
#endif
