/* SPDX-License-Identifier: MIT */
#ifndef KMUX_CUSTOMIZE_H
#define KMUX_CUSTOMIZE_H
#include "choose.h"
#include "bindings.h"
#include "cmd.h"
#include "environ.h"
/* The parts of customize-mode: customize.c lists options, hooks, environment variables and keys,
 * customize_show.c describes the current one, customize_change.c changes them. */
typedef enum { CUSTOM_OPTION, CUSTOM_ENVIRONMENT, CUSTOM_KEY } CustomKind;
typedef enum { CUSTOM_NOWHERE, CUSTOM_SERVER, CUSTOM_ALL_SESSIONS, CUSTOM_SESSION, CUSTOM_ALL_WINDOWS, CUSTOM_WINDOW, CUSTOM_PANE } CustomScope;
typedef enum { CUSTOM_WHOLE, CUSTOM_COMMAND, CUSTOM_NOTE, CUSTOM_REPEAT } CustomPart; /* of a key: the line itself or one below it */
typedef struct {
    KmPane *pane; KmTree *tree; KmScope from; char *format; bool hide_global,hide_default,resets; unsigned accept;
    uint32_t editor; struct CustomEdit *edit;
} Customize;
/* A line, also kept by questions and editors. The thing it names can be gone by the time it is used: options and
 * environ are only compared until custom_valid() has said yes. */
typedef struct {
    Customize *mode; CustomKind kind; CustomScope scope; bool hook;
    KmOptions *options; KmEnviron *environ; bool hidden;
    char *name,*key;                 /* key: of an item in an array, or NULL */
    char *table; KmKey bound; CustomPart part;
} CustomItem;

KmScope custom_place(const Customize *);
bool custom_valid(const CustomItem *, KmScope *place /* may be NULL */); /* not for keys */
KmOptions *custom_options(CustomScope, const KmScope *);
KmEnviron *custom_environ(CustomScope, const KmScope *);
KmBinding *custom_binding(const CustomItem *);   /* NULL if it is gone */
KmOptions *custom_owner(KmOptions *, const char *name); /* the set or parent that has the value, or NULL */
char *custom_scope_text(CustomScope, const KmScope *); /* "session x", "window 1", "pane 0" or "" */
bool custom_is_hook(const KmOption *);
CustomItem *custom_copy(const CustomItem *);
void custom_free(void *item);

void custom_draw(void *mode, void *item, KmScreen *, unsigned x, unsigned y, unsigned cols, unsigned rows);

bool custom_key(void *mode, KmClient *, KmKey, const KmMouse *, unsigned x, bool finished);
void custom_edit_cancel(Customize *);
#endif
