/* SPDX-License-Identifier: MIT */
#ifndef KMUX_VT_H
#define KMUX_VT_H
#include "screen.h"
#include "colour.h"

/* The terminal a pane's program talks to. Feeds bytes to a KmScreen and calls the host
 * for everything that is not cells. Input may be split anywhere. */
typedef struct KmVt KmVt;
typedef enum { KM_VT_BELL, KM_VT_TITLE, KM_VT_PATH, KM_VT_COLOURS, KM_VT_ALTERNATE,
               KM_VT_MODES, KM_VT_PROMPT, KM_VT_COMMAND_START, KM_VT_COMMAND_END, KM_VT_PROGRESS,
               KM_VT_SYNC_START, KM_VT_SYNC_END } KmVtEvent;
typedef struct {
    /* All may be NULL. None may free the KmVt or feed it again. */
    void (*reply)(void *data, const void *bytes, size_t);      /* answer for the program */
    void (*event)(void *data, KmVtEvent, int value);           /* value: exit status, new state... */
    void (*rename)(void *data, const char *name);              /* ESC k and OSC 2 window name */
    void (*clipboard)(void *data, const char *targets, const void *bytes, size_t); /* OSC 52 set */
    void (*clipboard_query)(void *data, const char *targets, bool bel);
    void (*passthrough)(void *data, const void *bytes, size_t); /* ESC P tmux; ... unwrapped */
    /* Answers that depend on the client: "fg", "bg", "cursor", "theme" or "palette". */
    bool (*query)(void *data, const char *what, unsigned index, bool bel);
    /* Kitty graphics and Sixel, whole sequences without the introducer. Later work. */
    void (*graphics)(void *data, char kind, const void *bytes, size_t);
} KmVtHost;
/* Options the host may change at any time. */
typedef struct { bool allow_rename,allow_title,allow_alternate,allow_passthrough,wrap_search;
                 bool extended_keys; unsigned buffer_limit; unsigned cell_width,cell_height; } KmVtOptions;

KmVt *km_vt_new(KmScreen *, KmPalette *, const KmVtHost *, void *data);
void km_vt_free(KmVt *);
KmVtOptions *km_vt_options(KmVt *);
void km_vt_feed(KmVt *, const void *, size_t);
void km_vt_reset(KmVt *, bool clear_screen);
/* The unfinished sequence, for capture-pane -P. */
const KmBuf *km_vt_pending(const KmVt *);
void km_vt_leave_alternate(KmVt *);
#endif
