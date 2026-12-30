/* SPDX-License-Identifier: MIT */
#ifndef KMUX_PROMPT_H
#define KMUX_PROMPT_H
#include "keys.h"
#include "model.h"

/* One line that asks for text: a label and an editor with the keys of vi or emacs, history and completion.
 * It does not know where it is shown. Whoever shows it passes on keys and draws it: the status line of a
 * client, a pane (command-prompt -P) or a mode such as choose-tree, which keeps a KmPrompt of its own. */
typedef struct KmPrompt KmPrompt;

/* Each type has a history of its own. Only commands are completed. */
typedef enum { KM_PROMPT_COMMAND, KM_PROMPT_SEARCH, KM_PROMPT_TYPES, KM_PROMPT_INVALID=0xff } KmPromptType;
KmPromptType km_prompt_type(const char *name);     /* KM_PROMPT_INVALID if there is no such type */
const char *km_prompt_type_name(KmPromptType);

enum { KM_PROMPT_SINGLE=1,         /* one key press, as a character, is the answer */
       KM_PROMPT_NUMERIC=2,        /* the first key that is not a digit ends it, and still has its own meaning */
       KM_PROMPT_INCREMENTAL=4,    /* the callback runs after each change. Starts empty; C-r and C-s bring input */
       KM_PROMPT_NO_FORMAT=8,      /* input is plain text, not a format */
       KM_PROMPT_KEY=0x10,         /* the answer is the name of the next key */
       KM_PROMPT_ACCEPT=0x20,      /* with SINGLE: whoever shows it types y at once, from the command queue */
       KM_PROMPT_BACKSPACE_EXIT=0x80, /* Backspace closes it when it is empty */
       KM_PROMPT_NO_FREEZE=0x100,  /* the panes below go on changing */
       KM_PROMPT_IN_PANE=0x400,KM_PROMPT_IN_MODE=0x800, /* only for #{prompt_flags} */
       KM_PROMPT_EDIT_ARROWS=0x1000 /* with INCREMENTAL: Left and Right move in the text, see KM_PROMPT_MOVED */ };

/* What a key did. */
typedef enum { KM_PROMPT_IGNORED,  /* it is not for the prompt: treat it as if there were none */
               KM_PROMPT_USED,
               KM_PROMPT_CLOSED,   /* it ended the prompt */
               KM_PROMPT_MOVED     /* INCREMENTAL only: Up, Down, PageUp, PageDown, Left or Right. The callback
                                    * has seen it, and the key may do something else as well */ } KmPromptKey;
/* The answer. Returns true if the prompt is done, false to keep it open (after km_prompt_update() for the
 * next question, for example). client pressed the key and may be NULL.
 * how CLOSED: text is the answer, or NULL if the user gave up.
 * how USED: INCREMENTAL, after a change. The text has = in front, or - after C-r and + after C-s.
 * how MOVED: see there; the text has nothing in front.
 * It may free the prompt, also by closing the pane or mode that shows it. */
typedef bool KmPromptInput(void *data, KmClient *client, const char *text, KmPromptKey how);

/* Everything is copied except data. Zero and NULL are fine unless it says otherwise. */
typedef struct {
    KmOptions *options;            /* of the session, or km_server.session_options. Never NULL */
    const KmScope *scope;          /* for formats in label, input and message-format */
    const char *label;             /* a format, shown before the text. Never NULL */
    const char *input;             /* the text at the start */
    KmPromptType type; unsigned flags;
    KmPromptInput *entered;        /* never NULL */
    void (*freed)(void *data);     /* runs once, when the prompt is freed */
    void *data;
} KmPromptStart;
KmPrompt *km_prompt_new(const KmPromptStart *);
void km_prompt_free(KmPrompt *);                   /* NULL is fine */
/* INCREMENTAL: call this after km_prompt_new() so that the callback runs for the empty text. False if the
 * prompt is gone after it. */
bool km_prompt_begin(KmPrompt *, KmClient *);
void km_prompt_update(KmPrompt *, const char *label, const char *input); /* asks something else */
unsigned km_prompt_flags(const KmPrompt *);
KmPromptType km_prompt_kind(const KmPrompt *);
char *km_prompt_text(const KmPrompt *);            /* what is typed so far; caller frees */

typedef struct {
    KmPromptKey key; bool redraw;
    bool closed;                   /* free it now. Also possible if key is not CLOSED */
    bool gone;                     /* the callback has freed it: do not touch it again */
} KmPromptResult;
KmPromptResult km_prompt_key(KmPrompt *, KmClient *, KmKey);
/* A press of button 1 at column x of the line it is drawn on. area and width are those of km_prompt_draw(). */
KmPromptResult km_prompt_mouse(KmPrompt *, KmClient *, unsigned x, unsigned area, unsigned width);
static inline bool km_prompt_is_click(const KmMouse *m) { return !m->release && !(m->button&(195|32)); } /* 32: moving */
/* Draws into width columns from area on in line y. Cells it does not need stay as they are. Leaves the cursor
 * of the screen, its style and its colour as the terminal should have them. */
void km_prompt_draw(KmPrompt *, KmScreen *, unsigned area, unsigned width, unsigned y);

/* ---- In the status line of a client. options may be NULL here, and for a pane. */
void km_client_prompt(KmClient *, const KmPromptStart *); /* closes a message, an overlay or an older prompt */
void km_client_clear_prompt(KmClient *);
/* One line for the whole width, with the cursor in it. NULL if there is no prompt; caller frees. */
KmScreen *km_status_prompt(KmClient *, unsigned *row);
/* A prompt or message is open that stops the panes on the terminal. New output of programs is not shown then,
 * unless something else has the whole window drawn again. */
bool km_client_frozen(const KmClient *);
KmPromptKey km_client_prompt_key(KmClient *, KmKey, const KmMouse *); /* a mouse event as it came from the terminal */

/* ---- Over the last line of a pane, or the first if the status line is at the top. */
void km_pane_prompt(KmPane *, KmClient *, const KmPromptStart *);
void km_pane_update_prompt(KmPane *, const char *label, const char *input);
void km_pane_clear_prompt(KmPane *);
KmPromptKey km_pane_prompt_key(KmPane *, KmClient *, KmKey, const KmMouse *); /* the pane may be gone after it */
KmScreen *km_pane_prompt_screen(KmPane *);         /* one line, as wide as the pane; NULL if none; caller frees */

/* ---- History, in prompt_history.c. Lines are counted from 0, the oldest. */
size_t km_prompt_history_count(KmPromptType);
const char *km_prompt_history_line(KmPromptType, size_t);
void km_prompt_history_add(KmPromptType, const char *line); /* unless it is the same as the last one */
void km_prompt_history_clear(KmPromptType);
void km_prompt_history_load(void);                 /* from history-file, after the configuration */
void km_prompt_history_save(void);                 /* when the server stops */
#endif
