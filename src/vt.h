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
    /* value: exit status, 1 or 0 for the alternate screen, else 0. */
    void (*event)(void *data, KmVtEvent, int value);
    void (*rename)(void *data, const char *name);              /* ESC k; "" gives the name back */
    void (*clipboard)(void *data, const char *targets, const void *bytes, size_t); /* OSC 52 set */
    /* The host answers with km_vt_send_clipboard(), or km_vt_wait_clipboard() first. */
    void (*clipboard_query)(void *data, const char *targets, bool bel);
    void (*passthrough)(void *data, const void *bytes, size_t); /* ESC P tmux; ... unwrapped */
    /* Answers that depend on the client: "fg", "bg", "cursor", "theme" or "palette". The
     * host sends the answer itself, with the functions below or as a plain reply. It
     * returns false if there is none. Only what the KmVt cannot answer is asked: not a
     * cursor or palette colour that the program has set. */
    bool (*query)(void *data, const char *what, unsigned index, bool bel);
    /* Whole sequences without the introducer: 'G', what is after ESC _ G; or 'q', a Sixel image with its
     * parameters. Answers go through km_vt_answer(). */
    void (*graphics)(void *data, char kind, const void *bytes, size_t);
} KmVtHost;
/* Options the host may change at any time. */
typedef struct { bool allow_rename,allow_title,allow_alternate,allow_passthrough,wrap_search;
                 uint8_t extended_keys;        /* 0 off, 1 on, 2 always */
                 uint8_t cursor_style;         /* the cursor-style option, 0 to 6 */
                 bool scroll_on_clear;         /* erasing the screen puts it into history */
                 unsigned buffer_limit;        /* longest string sequence, 0 for 1 MiB */
                 unsigned cell_width,cell_height; } KmVtOptions;

KmVt *km_vt_new(KmScreen *, KmPalette *, const KmVtHost *, void *data);
void km_vt_free(KmVt *);
KmVtOptions *km_vt_options(KmVt *);
void km_vt_feed(KmVt *, const void *, size_t);
void km_vt_reset(KmVt *, bool clear_screen);
/* The unfinished sequence, for capture-pane -P. */
const KmBuf *km_vt_pending(const KmVt *);
void km_vt_leave_alternate(KmVt *);

/* Answers to queries. what is as in KmVtHost. Colours that are not known send nothing. */
void km_vt_send_colour(KmVt *, const char *what, unsigned index, int32_t colour, bool bel);
void km_vt_send_theme(KmVt *, bool light);
void km_vt_send_clipboard(KmVt *, char target, const void *, size_t, bool bel); /* target may be 0 */
/* When the host has to ask a client's terminal first, it calls one of these inside the
 * callback. Replies to later queries then wait for the answer, for at most half a second,
 * so that a program gets its answers in the order it asked. */
void km_vt_wait_palette(KmVt *, unsigned index, bool bel);
void km_vt_wait_clipboard(KmVt *, bool bel);
void km_vt_answer(KmVt *, const char *text);   /* any other, in its turn */
int32_t km_vt_background(const KmVt *);         /* of cells that become empty */
void km_vt_answer_palette(KmVt *, unsigned index, int32_t colour);
void km_vt_answer_clipboard(KmVt *, char target, const void *, size_t);
void km_vt_cancel_waiting(KmVt *);             /* the client has gone */
#endif
