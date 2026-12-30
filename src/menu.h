/* SPDX-License-Identifier: MIT */
#ifndef KMUX_MENU_H
#define KMUX_MENU_H
#include "box.h"
#include "compose.h"
#include "keys.h"
#include "model.h"

/* A list of choices over the panes of a window. As in tmux 3.8a a menu belongs to the window and not to a
 * client: every client that shows the window sees it, and all of them can use it. Its place is one in the
 * window too. A window has one menu at a time, KmWindow.menu.
 *
 * To show one: km_menu_new(), km_menu_add() for each line, then km_menu_open(). */
typedef struct KmMenu KmMenu;
KmMenu *km_menu_new(const char *title);            /* may have styles */
/* Name and command are formats, with the variables of the item (may be NULL) and the scope. A name that is NULL
 * or "" is a line between choices, one that starts with - cannot be chosen, and one that is empty once it is
 * expanded adds nothing. The key is shown if there is room; KM_KEY_NONE is none. command may be NULL if
 * whoever opens the menu gives a function. Names are cut to fit the client in the scope. */
void km_menu_add(KmMenu *, KmItem *, const KmScope *, const char *name, KmKey, const char *command);
size_t km_menu_count(const KmMenu *);
unsigned km_menu_cols(const KmMenu *);             /* with its border */
unsigned km_menu_rows(const KmMenu *);
void km_menu_free(KmMenu *);                       /* only one that was not opened */

enum { KM_MENU_NO_MOUSE=1,                         /* the mouse does nothing, but a button other than the first closes it */
       KM_MENU_TAB=2,                              /* Tab past the last choice and Backspace close it */
       KM_MENU_STAY_OPEN=4 };                      /* releasing the button does nothing, a click chooses */
/* What was chosen, by its place and its key. choice is -1 if the menu closed without one: then client is NULL
 * and nothing may be opened from here. Called exactly once. */
typedef void KmMenuChosen(void *data, KmClient *client, int choice, KmKey);
typedef struct {
    KmWindow *window;                              /* NULL: the one the client shows */
    unsigned flags; int choice;                    /* where it starts, -1 for nowhere. Only with NO_MOUSE */
    unsigned x,y;                                  /* in the window. It is moved to fit */
    int lines;                                     /* KM_BOX_* */
    const char *style,*selected_style,*border_style; /* NULL: only the options */
    const KmScope *scope;                          /* what the commands are about; NULL: found from the window */
    KmKey key; KmMouse mouse;                      /* what the commands see as their key; 0 is none */
    KmMenuChosen *chosen; void *data;              /* instead of the command of the choice */
} KmMenuStart;
void km_menu_open(KmMenu *, KmClient *, const KmMenuStart *); /* takes the menu; closes the one before. count must not be 0 */
void km_menu_close(KmWindow *);                    /* nothing if there is none */
void km_menu_drop(KmWindow *);                     /* the same for a window that is being freed */

/* For the server. */
bool km_menu_key(KmClient *, KmKey, const KmMouse *); /* a mouse event as it came from the terminal. False without a menu */
void km_menu_fit(KmWindow *);                      /* the window has another size */
/* As it is now. The screen is the menu's own and its cursor is on the choice, hidden. */
KmSceneScreen km_menu_draw(KmWindow *);
#endif
