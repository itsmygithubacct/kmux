/* SPDX-License-Identifier: MIT */
#ifndef KMUX_MODE_H
#define KMUX_MODE_H
#include "model.h"
#include "queue.h"
/* Something shown in a pane instead of its program: copy mode, choose modes, the clock. A mode draws in its
 * own screen, pane->mode_screen. The program keeps running behind it. */
typedef struct KmMode {
    const char *name,*default_format; bool hides_border_status /* and scroll bars, while its pane is zoomed */,
         no_stack; /* another mode replaces it instead of lying on top */
    bool (*open)(KmPane *, KmItem *, const KmScope *, KmArgs *); /* sets mode_data and mode_screen */
    void (*close)(KmPane *);                      /* frees mode_data; the caller frees the screen */
    void (*resize)(KmPane *, unsigned cols, unsigned rows);
    void (*key)(KmPane *, KmClient *, KmKey, const KmMouse *);
    const char *(*key_table)(KmPane *);           /* NULL: keys go to key() */
    /* send-keys -X. The scope has the client, which may be NULL, and the session and place of the target. The
     * mouse event is NULL if there is none. repeat is send-keys -N, which counts for the next command. */
    void (*command)(KmPane *, const KmScope *, KmArgs *, const KmMouse *);
    void (*repeat)(KmPane *, unsigned count);
    void (*formats)(KmPane *, KmFormat *);
    void (*output)(KmPane *);                     /* the program wrote something */
    void (*style_changed)(KmPane *);              /* an option for the style of panes, or an @option */
    KmScreen *(*screen)(KmPane *);                /* for capture-pane -M: all of its text, not only what is shown */
    /* Only copy and view mode, for the scroll bar: lines above the view, and all of the history. */
    void (*history)(KmPane *, unsigned *offset, unsigned *lines);
    /* The images in the text it shows, and by how many cells their places on it differ. */
    const struct KmImages *(*images)(KmPane *, int *x, int *y);
    void (*update)(KmPane *);                     /* what it lists may have changed: before a client that shows
                                                   * the pane draws its status line again */
} KmMode;
bool km_mode_open(KmPane *, const KmMode *, KmItem *, const KmScope *, KmArgs *); /* false if it is open already */
void km_mode_close(KmPane *);                     /* back to the mode below, or the program */
void km_mode_close_all(KmPane *);
void km_mode_free_all(KmPane *);   /* the same without events, for a pane that is being freed */
const KmScreen *km_mode_screen_below(const KmPane *); /* what is under the top mode: another one, or the program */
size_t km_mode_depth(const KmPane *);
void km_modes_update(const KmClient *);           /* calls update() for the panes it shows */
#endif
