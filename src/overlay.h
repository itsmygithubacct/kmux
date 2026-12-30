/* SPDX-License-Identifier: MIT */
#ifndef KMUX_OVERLAY_H
#define KMUX_OVERLAY_H
#include "box.h"
#include "model.h"

/* What one client shows on top of everything else: a popup. Other clients do not see it. A menu is not one
 * of these: as in tmux 3.8a it belongs to a window, and every client that shows the window sees it (menu.h).
 *
 * While there is an overlay
 *  - it gets every key, mouse event and pasted text of its client before prompts, menus, key tables and
 *    panes do. Only a message comes first, and a read-only client gives it nothing;
 *  - cursor and terminal modes come from its screen;
 *  - the client does not count as focused, so programs in panes hear that they lost the focus;
 *  - panes go on writing below it.
 * It closes when key() says so, when its owner calls km_overlay_close(), when the client opens a prompt,
 * and when the client goes. */
typedef struct {
    const KmScreen *screen;       /* all of it, with its border. Must live until the frame is drawn */
    int x,y;                      /* on the terminal */
    const KmScreen *inside;       /* whose cursor and modes count, and the place of its first cell */
    int inside_x,inside_y;
} KmOverlayPicture;
typedef struct {
    void (*draw)(KmClient *, void *data, KmOverlayPicture *);
    bool (*key)(KmClient *, void *data, KmKey, const KmMouse *); /* true closes it. The mouse is in client places */
    size_t (*paste)(KmClient *, void *data, const void *, size_t); /* how much it used. It may close itself; the rest is for others */
    void (*resize)(KmClient *, void *data);   /* the terminal has another size. NULL: it closes instead */
    void (*release)(KmClient *, void *data);  /* it has closed; frees data. May continue a waiting command */
} KmOverlayKind;
typedef struct KmOverlay { const KmOverlayKind *kind; void *data; } KmOverlay;

void km_overlay_open(KmClient *, const KmOverlayKind *, void *data); /* closes the one before */
void km_overlay_close(KmClient *);                                   /* nothing if there is none */
bool km_overlay_key(KmClient *, KmKey, const KmMouse *);             /* false if there is none */
size_t km_overlay_paste(KmClient *, const void *, size_t);           /* what was used, 0 if there is none */
void km_overlay_resize(KmClient *);

/* popup.c: a program in a box. It has a terminal of its own like a pane, but no window, number or options. */
typedef struct {
    int lines;                    /* KM_BOX_*, or -1 for the option popup-border-lines */
    unsigned flags;               /* KM_POPUP_* */
    unsigned x,y,cols,rows;       /* with the border */
    KmSession *session; const KmEnviron *environ; /* extra variables, may be NULL */
    const char *const *command; unsigned command_count; /* one word goes to the shell */
    const char *folder,*title,*style,*border_style; /* the styles may be NULL */
    KmItem *item;                 /* continued when it closes; may be NULL */
} KmPopupStart;
enum { KM_POPUP_CLOSE_ON_EXIT=1, KM_POPUP_CLOSE_ON_SUCCESS=2, KM_POPUP_CLOSE_ON_KEY=4 /* once it has ended */ };
bool km_popup_open(KmClient *, const KmPopupStart *); /* false if it does not fit or cannot start */
bool km_popup_present(const KmClient *);
/* Changes the one that is there. Strings that are NULL, lines -1 and flags -1 stay as they are. */
void km_popup_change(KmClient *, const char *title, const char *style, const char *border_style, int lines, int flags);
#endif
