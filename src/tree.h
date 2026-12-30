/* SPDX-License-Identifier: MIT */
#ifndef KMUX_TREE_H
#define KMUX_TREE_H
#include "mode.h"
#include "prompt.h"
#include "sort.h"

/* The list that choose-tree, choose-client, choose-buffer and customize-mode share: lines that open and close,
 * tags, search, filter, sort orders, help, the preview below, and questions on the last line. A mode says what
 * is in it with a KmTreeKind.
 *
 * The list is made anew after every change. What the user did to an item (open, tagged, current) is kept by its
 * tag, a number that must stay the same for the same thing. */
typedef struct KmTree KmTree;
typedef struct KmTreeItem KmTreeItem;
typedef struct { const char *name; KmKey key; } KmTreeMenu; /* name "" is a line between, NULL the end */
typedef struct {
    /* Adds items with km_tree_add(). May set *current to the tag of the line to go to. */
    void (*build)(void *data, const KmSort *, uint64_t *current, const char *filter);
    void (*free_item)(void *item);                 /* what was given to km_tree_add() */
    void (*free_data)(void *data);                 /* the mode's own data, once nothing uses the tree */
    /* The rest may be NULL. */
    void (*draw)(void *data, void *item, KmScreen *, unsigned x, unsigned y, unsigned cols, unsigned rows);
    void (*draw_over)(void *data, KmScreen *);     /* after everything else */
    bool (*search)(void *data, void *item, const char *text, bool ignore_case); /* NULL looks at the name */
    unsigned (*preview_rows)(void *data, unsigned rows);
    KmKey (*key_of)(void *data, void *item, unsigned line); /* NULL: 0 to 9, then M-a to M-z */
    bool (*swap)(void *a, void *b, const KmSort *); /* S-Up and S-Down; true if they changed places */
    /* Keys the tree has not used, and those it passes on, such as Enter. x is where the mouse was. Returns
     * true to leave the mode. finished is what the tree thinks. */
    bool (*act)(void *data, KmClient *, KmKey, const KmMouse *, unsigned x, bool finished);
    bool (*takes_key)(void *data, KmKey, bool *finished); /* before the tree sees it: true if it is done with */
    const KmSortOrder *orders;                     /* ends with KM_SORT_NONE */
    const char *const *help; unsigned help_width; const char *item_word; /* one line each; %1 is item_word */
    const KmTreeMenu *menu;
} KmTreeKind;

/* For KmMode.open: makes the list and its screen in this pane. Fill data first; km_tree_start() then calls
 * build() and draw(). -N, -O, -r, -f and -Z come from args, which may be NULL. */
KmTree *km_tree_new(KmPane *, const KmTreeKind *, void *data, const KmArgs *);
void km_tree_start(KmTree *, const KmArgs *);
/* These go into the KmMode as they are. mode_data is the tree. */
void km_tree_close(KmPane *);
void km_tree_resize(KmPane *, unsigned cols, unsigned rows);
void km_tree_key(KmPane *, KmClient *, KmKey, const KmMouse *);
void km_tree_update(KmPane *);

void *km_tree_data(const KmTree *);
KmTree *km_tree_find(uint32_t id);                 /* NULL if it is closed. For callbacks that come later */
uint32_t km_tree_id(const KmTree *);
KmTree *km_tree_in(const KmPane *, const KmMode *); /* NULL if this mode is not on top */

/* text may be NULL. item belongs to the tree then. */
KmTreeItem *km_tree_add(KmTree *, KmTreeItem *parent, void *item, uint64_t tag, const char *name, const char *text, bool open);
void km_tree_remove(KmTree *, KmTreeItem *);       /* the last one added to its parent */
void km_tree_item_align(KmTreeItem *, int align);  /* of the name: -1 left, 1 right, 0 not */
void km_tree_item_no_tag(KmTreeItem *);
void km_tree_item_draw_parent(KmTreeItem *);       /* the preview is that of its parent */

void km_tree_build(KmTree *);
void km_tree_draw(KmTree *);                       /* and has the pane shown again */
void km_tree_view_name(KmTree *, const char *);    /* "(view: x)" above the preview; not copied */
void *km_tree_current(const KmTree *);             /* NULL if there is none */
const char *km_tree_current_name(const KmTree *);
uint64_t km_tree_current_tag(const KmTree *);
bool km_tree_go(KmTree *, uint64_t tag);           /* false if it is not shown */
void km_tree_open(KmTree *, uint64_t tag);
void km_tree_open_current(KmTree *);
void km_tree_close_current(KmTree *);
bool km_tree_down(KmTree *);                       /* false at the end */
void km_tree_up(KmTree *);
unsigned km_tree_tagged(const KmTree *);
/* Calls it for each tagged item, or for the current one if there is none and current is set. It may change
 * anything, even close the mode. */
void km_tree_each_tagged(KmTree *, void (*)(void *data, void *item, KmClient *, KmKey), KmClient *, KmKey, bool current);

/* Asks on the last line. entered and freed get data, and entered is not called once the mode is closed.
 * flags as in prompt.h. data NULL: the mode's own. */
void km_tree_prompt(KmTree *, KmClient *, const char *label, const char *input, KmPromptType, unsigned flags,
                    KmPromptInput *entered, void (*freed)(void *), void *data);

/* The command a choice stands for: puts name into template and runs it for the client. scope may be NULL. */
void km_choice_run(KmClient *, const KmScope *, const char *template, const char *name);

/* ---- tree_draw.c: pieces of a screen. style NULL is the default one. */
void km_tree_box(KmScreen *, unsigned x, unsigned y, unsigned cols, unsigned rows, const KmCell *style);
void km_tree_line_across(KmScreen *, unsigned x, unsigned y, unsigned cols, const KmCell *style);
void km_tree_line_down(KmScreen *, unsigned x, unsigned y, unsigned rows, const KmCell *style);
/* Part of another screen, with its cursor as a reversed cell, around which the part is chosen. */
void km_tree_preview(KmScreen *, unsigned x, unsigned y, unsigned cols, unsigned rows, const KmScreen *from);
void km_tree_copy(KmScreen *, unsigned x, unsigned y, unsigned cols, unsigned rows, const KmScreen *from, unsigned from_x, unsigned from_row);
/* Wraps text at spaces into a box, starting at the cursor, which moves on. more: the next text goes on in the
 * same line. False if the box is full. */
bool km_tree_text(KmScreen *, unsigned x, unsigned cols, unsigned rows, bool more, const KmCell *style, const char *text);
void km_tree_styled(KmScreen *, unsigned x, unsigned y, unsigned cols, const KmCell *style, const char *text, bool default_colours);
KmCell km_tree_style(KmOptions *, const char *option, KmFormat * /* may be NULL */);
void km_tree_waiting(KmScreen *, pid_t);           /* "WAITING FOR EDITOR"; -1 if the number is not known */
#endif
