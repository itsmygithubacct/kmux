/* SPDX-License-Identifier: MIT */
#ifndef KMUX_QUEUE_H
#define KMUX_QUEUE_H
#include "command.h"
#include "format.h"
#include "model.h"

/* Commands wait in a queue and run one at a time: one queue for each client and one for
 * the server itself (configuration, hooks, timers). A command that has to wait returns
 * KM_WAIT, and its queue stands still until km_item_continue(). */
typedef struct KmQueue KmQueue;
typedef struct KmState KmState; /* shared by the commands of one binding, hook or line */

struct KmItem {
    KmClient *client;            /* who asked; NULL for the server */
    KmClient *target_client;     /* from -c or -t of commands that take a client */
    KmCommand *command;
    KmScope source,target;       /* from -s and -t, as the command's entry asks */
    KmMouse mouse; KmKey key;    /* what started it, if a key did */
    KmState *state; KmCommandList *list; unsigned group; bool waiting; void *data;
    KmResult (*callback)(struct KmItem *, void *); const char *name;
    struct KmQueue *queue; struct KmItem *next; uint64_t number; int64_t time; bool from_control;
    /* A command that waits for a prompt sets takes_keys: keys that were typed before the prompt was there wait
     * behind the command, and it needs them. offer is set for keys. It gives data to a prompt, once, and
     * returns true if that used it (and has freed it). */
    bool takes_keys; bool (*offer)(struct KmItem *, void *);
    bool fired,continued; struct KmItem *inserted; /* for queue.c */
};
typedef struct {                 /* where a list comes from; all may be zero */
    KmScope scope;               /* current target; empty: found from the client */
    KmKey key; KmMouse mouse; bool from_control,no_hooks; KmFormat *formats; /* copied from */
    bool repeat;                 /* a key with bind-key -r: the client stays in its key table */
} KmOrigin;
KmQueue *km_queue_new(KmClient *);
void km_queue_free(KmQueue *);
void km_queue_append(KmClient * /* NULL: the server */, KmCommandList *, const KmOrigin *);
void km_queue_append_callback(KmClient *, const char *name, KmResult (*)(KmItem *, void *), void *);
/* A key: see offer in KmItem. */
void km_queue_append_key(KmClient *, KmResult (*)(KmItem *, void *), bool (*offer)(KmItem *, void *), void *);
void km_queue_insert(KmItem *after, KmCommandList *, const KmOrigin *); /* NULL origin: the same state */
void km_queue_insert_callback(KmItem *after, const char *name, KmResult (*)(KmItem *, void *), void *);
void km_item_continue(KmItem *);
void km_queues_run(void);        /* called by the server before it sleeps */
KmItem *km_queue_running(KmClient *);
void km_queue_client_lost(KmClient *); /* what is left fails */
/* The hook of a command, with its arguments. Commands without KM_CMD_AFTER_HOOK call it themselves. */
void km_item_hook(KmItem *, const char *name, const KmScope *);
/* Ends what the client has in wait-for, or with NULL all of it. */
void km_waits_end(const KmClient *);
/* Runs a hook after an item, or in the server's queue. Adds to formats. */
void km_hook_run(KmItem *after, const char *name, const KmScope *, KmFormat *formats);
/* The same for a text of commands. name is only for the log. */
void km_hook_text(KmItem *after, const char *name, const char *text, const KmOrigin *);

/* Text for whoever asked: the client's stdout, a control reply, the message line or a pager in the
 * pane, whichever fits. error also makes the client exit with 1. */
void km_item_print(KmItem *, const char *, ...) KM_PRINTF(2,3);
void km_item_error(KmItem *, const char *, ...) KM_PRINTF(2,3);
KmFormat *km_item_format(KmItem *, const KmScope *);  /* with the variables of a hook or mouse event */
KmOrigin km_item_origin(const KmItem *, const KmScope *); /* the same key, mouse event and flags with this target, without formats */
KmScope km_item_current(KmItem *);    /* the default target, as the state has it; may be empty or gone */
void km_item_set_current(KmItem *, const KmScope *); /* for later commands with the same state */
bool km_item_repeat(const KmItem *);  /* from KmOrigin */
bool km_item_is_hook(const KmItem *);

/* target.c. Finds what -t means, following tmux's rules and with its error texts. text NULL means the
 * default. Reports the error itself, unless flags has KM_FIND_QUIET. */
bool km_target_find(KmItem *, const char *text, KmTargetType, unsigned flags, KmScope *out);
KmClient *km_target_client(KmItem *, const char *text, bool quiet);
/* The best session or client if there is no other hint. */
bool km_target_best(KmClient *, unsigned flags, KmScope *out);
/* The index in "session:7" for commands that make a window. *index is -1 if none was given. */
bool km_target_window_index(KmItem *, const char *text, KmScope *out, int *index);
/* All four parts are there and still belong together. Safe for a scope that is out of date. */
bool km_target_valid(const KmScope *);
/* The best session that shows it. False if there is none. */
bool km_target_from_window(KmWindow *, KmScope *out);
bool km_target_from_pane(KmPane *, KmScope *out);
/* What a mouse event was on. pane also needs one that may be used (not behind a modal pane). */
bool km_target_from_mouse(const KmMouse *, bool pane, KmScope *out);
KmClient *km_target_best_client(const KmSession *); /* used last */
/* -t ~ and swap-pane. False if nothing is marked, or it is gone. */
bool km_target_marked(KmScope *out);
#endif
