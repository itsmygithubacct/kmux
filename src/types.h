/* SPDX-License-Identifier: MIT */
#ifndef KMUX_TYPES_H
#define KMUX_TYPES_H
/* The objects a server holds. See model.h. Modules that only pass them on need no more
 * than these names. */
typedef struct KmClient KmClient;
typedef struct KmSession KmSession;
typedef struct KmWinlink KmWinlink; /* a window's place in one session */
typedef struct KmWindow KmWindow;
typedef struct KmPane KmPane;
typedef struct KmItem KmItem;       /* a command waiting or running, see queue.h */
typedef struct KmOptions KmOptions;
typedef struct KmEnviron KmEnviron;
/* What a format or a target refers to. Any of them may be NULL. */
typedef struct {
    KmClient *client; KmSession *session; KmWinlink *winlink; KmPane *pane;
    const struct KmBuffer *buffer; /* for buffer_name and so on; NULL is the newest one */
    KmClient *asker;               /* who ran the command that prints this; km_item_format() sets it */
} KmScope;
#endif
