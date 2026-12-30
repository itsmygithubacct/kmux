/* SPDX-License-Identifier: MIT */
#ifndef KMUX_MODEL_H
#define KMUX_MODEL_H
#include "command.h"
#include "compose.h"
#include "environ.h"
#include "format.h"
#include "keys.h"
#include "layout.h"
#include "options.h"
#include "screen.h"
#include "stream.h"
#include "tty.h"
#include "types.h"
#include "vt.h"
#include "wire.h"

/* What a server holds. A session has places (winlinks) for windows; one window can have places in
 * several sessions; a window has panes; a pane runs one program. Everything is changed on one
 * thread, by the functions below, which also tell clients to redraw and run the hooks.
 *
 * Lifetime: windows and sessions are counted, because a hook or a waiting command may still use one that
 * was removed. *_ref and *_unref do that. Panes belong to their window. Look a pane up again
 * by number after anything that can run other commands. */

struct KmPane {
    uint32_t id; KmWindow *window; KmOptions *options;
    unsigned cols,rows; int x,y; bool floating,visible; /* place in the window, from its layout */
    KmScreen *screen;            /* what the program draws */
    KmScreen *mode_screen;       /* copy mode and the like, shown instead when not NULL */
    const struct KmMode *mode; void *mode_data; /* top mode, see mode.h */
    struct KmModeSaved *mode_below; bool mode_kills; /* opened with -k: the pane goes when the mode ends */
    struct KmPrompt *prompt;     /* over its last line, from command-prompt -P; prompt.h */
    KmVt *vt; KmPalette palette;
    KmStream *io;                /* the PTY; NULL before the start and after the end */
    pid_t pid; char tty[64];
    KmStrings command;           /* the words it was started with; empty for the default shell */
    char *shell,*start_path;
    bool dead;                   /* ended, and kept by remain-on-exit */
    bool closed,reaped;          /* the PTY hung up; waitpid() gave exit_status. Both: it has ended */
    bool empty,input_off,focused; int exit_status;
    bool style_changed;          /* see if programs have to hear of another theme */
    bool theme_updates; int theme; /* mode 2031 is on; the KM_THEME_ it knows of */
    int64_t dead_time,activity_time;
    uint64_t output_bytes;       /* all output so far; control clients count from it */
    KmStream *pipe; pid_t pipe_pid; bool pipe_out; /* pipe-pane; out: it gets what the program writes */
    uint64_t active_point;       /* larger means active more recently */
    /* new-pane: stays visible over a zoomed pane; and for a modal pane, gets every key, closes on
     * a click outside it, closes on Escape. */
    bool over_zoom,capture_keys,close_on_click,close_on_cancel;
    /* For formats. Times are wall clock seconds, 0 for never; the marks come from OSC 133. */
    int64_t output_time,prompt_time,command_start,command_end;
    int command_status;          /* exit status of the last command, -1 if unknown */
    unsigned command_count;      /* commands that have started and ended */
    bool command_running,unseen; /* unseen: output arrived while a mode hid it */
    uint64_t output_count;       /* reads that brought output */
    KmItem *waiter;              /* split-window -W: continue it when the program ends */
    bool synchronising;       /* no redraw between DECSET 2026 on and off */
    int32_t control_fg,control_bg;
    char *search; bool search_regex;
    /* Its scroll bar. draw.c works out all but shown for each frame. on: this pane has one; over: it lies on the
     * pane and hides by itself (pane-scrollbars auto-hide), so only shown says if it is there now. y and rows are
     * of the slider, from the top of the pane. */
    struct { bool on,over,shown,hover; unsigned width,pad,y,rows; KmTimer timer; } bar;
    KmStyleRanges border_ranges;  /* of pane-border-format, set by draw.c; counted from the third cell of the border */
};
struct KmWindow {
    uint32_t id; unsigned references; char *name; KmOptions *options;
    KmList panes;                /* KmPane, in index order, which is the layout's */
    KmPane *active; KmList last; /* earlier active panes, latest first */
    KmLayout *layout; int layout_index; char *old_layout; /* places, zoom, order and depth of the panes; for select-layout -o */
    unsigned cols,rows,manual_cols,manual_rows; unsigned cell_width,cell_height; /* pixels, 0 if unknown */
    KmList places;               /* KmWinlink */
    int64_t created,activity_time; uint64_t activity_point; /* as in KmSession */
    unsigned alerting; /* KM_ALERT_* not seen yet */
    KmTimer silence_timer,name_timer;
    bool fixed_name;             /* set by the user, so automatic-rename leaves it alone */
    KmPane *modal;               /* new-pane -O: no other pane can be active */
    KmClient *latest;            /* who used it last, for window-size latest; cleared when that client goes */
    struct KmMenu *menu;         /* over its panes, for every client; menu.h */
    unsigned menu_x,menu_y;      /* where the last one was */
};
enum { KM_ALERT_BELL=1, KM_ALERT_ACTIVITY=2, KM_ALERT_SILENCE=4 };
struct KmWinlink { int index; KmSession *session; KmWindow *window; unsigned alerts; bool visited; };
typedef struct KmGroup { char *name; KmList sessions; } KmGroup;
struct KmSession {
    uint32_t id; unsigned references; char *name,*cwd; KmOptions *options; KmEnviron *environ;
    KmList places;               /* KmWinlink, by index */
    KmWinlink *current; KmList last;  /* earlier current windows, latest first */
    int64_t created,activity_time,attached_time; unsigned attached; /* clients showing it */
    uint64_t activity_point;     /* from km_activity_next() with each activity_time: a second is too coarse */
    KmGroup *group; bool destroyed; KmTimer lock_timer;
    struct termios *termios;     /* of the client that made it, for new panes */
};

enum { KM_CLIENT_CONTROL=1, KM_CLIENT_CONTROL_QUIET=2, /* -CC: no echo */
       KM_CLIENT_TERMINAL=4, KM_CLIENT_UTF8=8, KM_CLIENT_READONLY=0x10, KM_CLIENT_IGNORE_SIZE=0x20,
       KM_CLIENT_ACTIVE_PANE=0x40, KM_CLIENT_NO_DETACH=0x80, KM_CLIENT_FOCUSED=0x100,
       KM_CLIENT_SUSPENDED=0x200, KM_CLIENT_LOGIN=0x400, KM_CLIENT_NO_START=0x800,
       KM_CLIENT_START_SERVER=0x1000, KM_CLIENT_NO_FORK=0x2000, KM_CLIENT_EXITING=0x4000,
       KM_CLIENT_DEAD=0x8000, KM_CLIENT_DEFAULT_SOCKET=0x10000,
       /* Control mode, from attach-session -f and refresh-client -f. */
       KM_CLIENT_NO_OUTPUT=0x20000, KM_CLIENT_WAIT_EXIT=0x40000, KM_CLIENT_NEW_LAYOUTS=0x80000,
       KM_CLIENT_PAUSE_AFTER=0x100000 };
/* A question of a program that this client's terminal has not answered yet. */
typedef struct { uint32_t pane; bool clipboard; unsigned index; } KmAsked;
struct KmClient {
    KmAsked *asked; size_t asked_count;
    uint32_t id; unsigned references; char *name; unsigned flags; KmPeer *peer; pid_t pid; uid_t user; gid_t group;
    char *term,*ttyname,*cwd,*features; KmStrings capabilities; KmEnviron *environ; KmStrings arguments;
    int in_fd,out_fd;            /* the client's own stdin and stdout, until the terminal takes them */
    int old_status_flags; KmBuf part; size_t taken; bool identified; /* of the start; part: a text that comes in pieces; taken: bytes so far */
    KmSession *session,*last_session;
    int64_t created,activity_time; uint64_t activity_point; /* as in KmSession */
    unsigned cols,rows,cell_width,cell_height; /* of its terminal */
    KmTty *tty; KmStream *io; KmBuf out; KmFrame *frame; KmComposer composer; struct termios *termios;
    bool window_sizes;           /* control mode: has asked for the size of a window at least once */
    struct KmDrawn *drawn;       /* what draw.c keeps from one frame to the next */
    bool redraw,redraw_status,redraw_output /* only what programs wrote */,more_output /* and more seems to follow: it can wait a little */,force_status /* run its jobs again */,ask_size /* the kernel does not know the pixels */,
         together /* a program ended a synchronized update */,changed_size,pasting; uint64_t written,discarded;
    int32_t fg,bg;               /* the terminal's own colours, KM_COLOUR_NONE if unknown */
    KmScreen *status[5]; char *status_text[5]; KmStyleRanges status_ranges[5]; KmCell status_base; KmTimer status_timer,cycle_timer,output_timer; uint64_t drawn_time;
    char *key_table; bool repeating; KmTimer repeat_timer; KmKey last_key; /* key_table NULL: the default one */
    uint64_t table_time;         /* when it was chosen, for prefix-timeout */
    char *message; bool message_ignore_keys,message_ignore_styles,message_no_freeze; KmTimer message_timer;
    struct KmPrompt *prompt;     /* prompt.h */
    struct KmOverlay *overlay;   /* popup, overlay.h */
    struct KmControl *control;   /* control mode, control.h */
    KmMouse mouse;
    struct { KmMouse event; unsigned count,button; int where; uint32_t pane; } click; KmTimer click_timer; /* presses in a row */
    /* A command that follows the mouse until the button is released: mouse.c calls it for every drag instead
     * of making a key. It clears itself to stop. drag_x and drag_y are where the drag began, in the window. */
    void (*drag)(KmClient *, const KmMouse *); uint32_t drag_pane; unsigned drag_x,drag_y; bool dragging;
    void (*drag_end)(KmClient *, const KmMouse *); /* the button was released; may be NULL */
    uint32_t mouse_pane;         /* number+1 of the pane where the drag began, 0 for none */
    bool drag_on_status,drag_slider; int slider_at; /* row in the slider where it was taken, -1 if not */
    unsigned view_x,view_y;      /* offset into a window larger than the terminal */
    KmWindow *view_window;       /* refresh-client -L and so on chose the offset for this one; else it follows the cursor */
    unsigned pause_after;        /* seconds, with KM_CLIENT_PAUSE_AFTER */
    enum { KM_THEME_UNKNOWN, KM_THEME_DARK, KM_THEME_LIGHT } theme;
    unsigned source_depth;       /* nested source-file commands */
    int exit_status; char *exit_message; bool attached; /* has shown a session */
    KmTimer exit_timer; bool gave_up;
    bool started,exit_sent;      /* the terminal is ours now; the last message is sent */
    uint64_t user_keys;
    KmList files;                /* reads and writes the client does for the server, file.h */
    struct KmQueue *queue;
};

/* The one server. */
typedef struct {
    char *socket_path; int64_t started; bool exiting;
    KmOptions *options,*session_options,*window_options; KmEnviron *environ; /* the global ones */
    KmList sessions;             /* KmSession, by name */
    KmList clients;              /* KmClient, oldest first */
    KmList windows;              /* KmWindow, by number */
    KmList groups;
    KmPane *marked; KmWinlink *marked_place;
    uint32_t next_session;       /* number of the next new session */
    KmStrings config_files; bool config_required,config_done; KmStrings config_errors; int log_level;
    KmStrings messages;          /* for show-messages, "SECONDS text", oldest first */
} KmServer;
extern KmServer km_server;
static inline uint64_t km_activity_next(void) { extern uint64_t km_activity_last; return ++km_activity_last; }

/* session.c */
KmSession *km_session_new(const char *name /* NULL picks a number */, const char *cwd, KmEnviron *takes,
                          const char *prefix /* of a picked name, or NULL */);
void km_session_destroy(KmSession *, bool notify);
KmSession *km_session_ref(KmSession *);
void km_session_unref(KmSession *);
bool km_session_alive(const KmSession *);
KmSession *km_session_find(const char *name);      /* exact */
KmSession *km_session_by_id(const char *);         /* "$3" */
char *km_session_clean_name(const char *);         /* : and . become _; NULL if nothing is left */
void km_session_rename(KmSession *, const char *clean);
KmWinlink *km_session_place(const KmSession *, int index);
KmWinlink *km_session_link(KmSession *, KmWindow *, int index /* -1 for the next free one */, char **error);
bool km_session_unlink(KmSession *, KmWinlink *);  /* true if the session was destroyed */
void km_session_end(KmSession *);                  /* moves or detaches its clients, then destroys it */
bool km_session_select(KmSession *, KmWinlink *);  /* false if it was current already */
KmWinlink *km_session_next(KmSession *, KmWinlink *from, int step, bool with_alert);
KmWinlink *km_session_last(const KmSession *);
void km_session_renumber(KmSession *);
KmGroup *km_group_find(const char *name);
KmGroup *km_group_new(const char *name);
void km_group_add(KmGroup *, KmSession *);
void km_group_synchronise(KmSession *from);        /* the others get the same windows */
void km_group_follow(KmSession *);                 /* the other way: this one gets the group's windows */
void km_session_touch(KmSession *);                /* activity now */
void km_session_style_changed(KmSession *);        /* its panes may have another theme */

/* window.c */
KmWindow *km_window_new(unsigned cols, unsigned rows);
KmWindow *km_window_ref(KmWindow *);
void km_window_unref(KmWindow *);
KmWindow *km_window_by_id(uint32_t);
void km_window_set_name(KmWindow *, const char *, bool fixed);
void km_window_resize(KmWindow *, unsigned cols, unsigned rows);
void km_window_apply_layout(KmWindow *);           /* after a layout change: moves and resizes panes */
bool km_window_select_pane(KmWindow *, KmPane *);  /* false if it was active already */
bool km_window_focus_pane(KmWindow *, KmPane *);   /* the same, but a floating pane also comes to the front */
KmPane *km_window_pane_at(const KmWindow *, int x, int y);
int km_window_pane_index(const KmWindow *, const KmPane *);
KmPane *km_window_neighbour(const KmWindow *, const KmPane *, int dx, int dy);
void km_window_remove_pane(KmWindow *, KmPane *);  /* the window goes when the last pane does */
/* A pane leaves without ending, for join-pane and break-pane. The layouts are the caller's business; adopt
 * expects the pane in the new window's layout already, and applies it. */
void km_window_release_pane(KmWindow *, KmPane *);
void km_window_adopt_pane(KmWindow *, KmPane *);
/* The size of the largest or smallest client that shows it, or default-size; for resize-window. */
void km_window_client_size(const KmWindow *, const KmSession *, bool largest, unsigned *cols, unsigned *rows);
void km_window_close(KmWindow *);                  /* unlinks it everywhere */
KmPane *km_window_zoomed_pane(const KmWindow *);   /* NULL if not zoomed */
void km_window_zoom(KmWindow *, KmPane *);
bool km_window_unzoom(KmWindow *);
void km_window_alert(KmWindow *, unsigned alert);  /* follows monitor-*, *-action and visual-* */
void km_window_clear_alerts(KmWindow *);
void km_window_watch_silence(KmWindow *);          /* starts monitor-silence again */
char *km_window_name_from(const char *command);    /* "vim" for "exec /usr/bin/vim -R x" */
void km_window_check_name(KmWindow *);             /* automatic-rename, soon */
KmBorderStatus km_window_border_status(const KmWindow *);
/* The size for a new window, from window-size and default-size. */
void km_window_default_size(KmClient *, KmSession *, unsigned *cols, unsigned *rows, unsigned *cell_width, unsigned *cell_height);
/* Sizes every window that follows its clients. Call after a client or an option changed. */
void km_windows_fit(void);
void km_windows_fit_now(void);   /* for refresh-client -C: control clients hear about each window, changed or not */
KmWinlink *km_window_place_in(const KmWindow *, const KmSession *);

/* pane.c */
typedef struct {
    KmSession *session; KmWinlink *place; KmPane *beside; /* what it is created for */
    const char *const *command; unsigned command_count;   /* 0 uses default-command */
    const char *cwd,*name; const KmEnviron *environ;      /* may be NULL */
    KmSplit split; int size; unsigned split_flags; bool empty,detached,zoom,kill; int index;
    bool floating,over_zoom,modal; int x,y; /* new-pane */
    unsigned cols,rows;          /* of a floating pane; for a window 0 means window-size decides. A floating
                                  * pane without a size shares the place of beside, which floats too */
    bool borderless;             /* it floats without a border */
    KmClient *client;            /* who will show it: for the size. May be NULL */
    KmClient *asked;             /* who ran the command: for the folder and PATH. May be NULL */
} KmSpawn;
KmWinlink *km_spawn_window(const KmSpawn *, char **error);
KmPane *km_spawn_pane(const KmSpawn *, char **error);
bool km_pane_respawn(KmPane *, const KmSpawn *, bool kill, char **error);
KmPane *km_pane_by_id(uint32_t);
void km_pane_free(KmPane *);
KmScreen *km_pane_shown(const KmPane *);           /* the mode's screen or the program's */
/* pipe-pane: fd is our end of a socket pair, or -1 to end the pipe. in: what comes from it is typed; out: it
 * gets the output. False if the pane is gone, because it had ended and only waited for the pipe. */
bool km_pane_set_pipe(KmPane *, int fd, bool in, bool out);
void km_pane_place(KmPane *, int x, int y, unsigned cols, unsigned rows, bool floating);
/* To the mode or the program. False if the key cannot be sent to a program. */
bool km_pane_key(KmPane *, KmClient *, KmKey, const KmMouse *);
typedef struct { int32_t fg,bg; int dim; } KmPaneStyle;
KmPaneStyle km_pane_style(const KmPane *);         /* window-style and the like, then what the program set */
int32_t km_pane_background(const KmPane *);        /* KM_COLOUR_NONE if nobody knows */
int km_pane_theme(const KmPane *);                 /* KM_THEME_: what the terminals say, or a guess from the background */
void km_panes_tell_theme(void);                    /* where style_changed is set */
void km_pane_write(KmPane *, const void *, size_t); /* as if typed; follows synchronize-panes */
void km_pane_focus(KmPane *);                      /* tells the program if it gained or lost focus; NULL is fine */
void km_pane_exited(KmPane *, int status);
void km_pane_close(KmPane *);                      /* the program is gone: remove the pane or keep it dead */
void km_palette_from_options(KmPalette *, const KmOptions *); /* pane-colours */
void km_pane_options(KmPane *);                    /* apply options that the parser and palette use */
KmEnviron *km_environ_for_programs(const KmSession *); /* global and session values, TERM, TMUX; caller frees */
/* OSC 52 from a program: into a buffer and to the clients' terminals, if set-clipboard allows. */
void km_pane_clipboard(KmPane *, const char *targets, const void *, size_t);
void km_pane_clipboard_query(KmPane *, const char *targets, bool bel);
/* A question from the program that a client's terminal decides, such as the background colour. */
bool km_pane_answer(KmPane *, const char *what, unsigned index, bool bel);
char *km_pane_current_command(const KmPane *);     /* from the terminal's foreground process */
char *km_pane_current_path(const KmPane *);

/* client.c */
KmClient *km_client_new(int fd);
KmClient *km_client_ref(KmClient *);
void km_client_unref(KmClient *);
void km_client_lost(KmClient *);
bool km_client_open(KmClient *, char **error);     /* takes its terminal, before there is a session */
bool km_client_attach(KmClient *, KmSession *, char **error); /* opens the terminal if needed */
void km_client_set_session(KmClient *, KmSession *);          /* already attached */
void km_client_detach(KmClient *, bool hangup, const char *command); /* command: detach-client -E */
void km_client_exit(KmClient *, int status, const char *message);
void km_client_suspend(KmClient *);
void km_client_output(KmClient *, int stream, const void *, size_t); /* its stdout or stderr */
void km_client_message(KmClient *, int delay_ms /* -1 uses display-time */, const char *text);
void km_client_clear_message(KmClient *);
void km_client_view(KmClient *, const char *text); /* output of a command, in view mode over the pane */
void km_pane_view(KmPane *, const char *line, bool plain); /* one line for a pane. plain: no escape sequences in it */
void km_client_redraw(KmClient *);
void km_client_redraw_status(KmClient *);
void km_client_redraw_output(KmClient *, bool more); /* lines, cursor and modes of panes. Formats and styles are not worked out again */
void km_client_drawn_free(KmClient *);
void km_client_key(KmClient *, KmKey, const KmMouse *);
void km_client_key_after(KmClient *, KmItem *, KmKey); /* send-keys -K */
void km_client_paste(KmClient *, const void *, size_t);
void km_client_set_table(KmClient *, const char *name); /* NULL for the default, see key-table */
/* The terminal's answers, for the pane that asked. */
void km_client_clipboard(KmClient *, char target, const void *, size_t);
void km_client_palette(KmClient *, unsigned index, int32_t colour);
void km_client_forget_questions(KmClient *);
void km_status_animate(KmClient *); /* draw the status line again in 100 ms */
void km_client_terminal_options(KmClient *);       /* terminal-features, terminal-overrides, user-keys */
void km_clients_before_sleep(void);                /* draws, and lets those go that leave */
void km_client_flush(KmClient *);                  /* passes on what the terminal writer produced */
void km_client_resume(KmClient *);                 /* after a suspend or a lock */
void km_client_lock(KmClient *);
void km_client_exec(KmClient *, const char *command); /* replaces the client process */
const char *km_client_folder(const KmClient *, const KmSession *); /* where a new program starts */
/* What themered and so on are for this client. */
void km_client_theme_colours(KmClient *, int32_t colours[KM_THEME_COLOURS]);
unsigned km_client_status_lines(const KmClient *); /* 0 to 5 */
unsigned km_client_view_rows(const KmClient *);    /* rows left for the window */
KmClient *km_client_find(const char *name);        /* name, tty or tty without /dev/ */

KmBorderStatus km_pane_border_status(const KmPane *); /* where the line of this pane is */
bool km_pane_borderless(const KmPane *);           /* floats without a border */
bool km_pane_contains(const KmPane *, int x, int y); /* with its borders and scroll bar */
void km_pane_show_bar(KmPane *);                   /* a scroll bar that hides by itself: show it for a while */

/* mouse.c. Turns a raw event into a key such as MouseDown1Pane, and says what it was on. False if it
 * means nothing. */
bool km_client_mouse(KmClient *, KmKey *, KmMouse *);

/* status.c */
void km_status_start(KmClient *);                  /* now and each status-interval */
void km_status_update(KmClient *);                 /* expands and draws the lines again */
KmScreen *km_status_message(KmClient *, unsigned *row); /* one line, NULL if there is no message; caller frees */
int km_status_row(const KmClient *);               /* first row on the terminal, -1 if there is none */
/* draw.c */
void km_client_draw(KmClient *);

/* Redraw everyone who shows it. The drawing itself happens before the loop sleeps. */
void km_session_redraw(KmSession *);
void km_window_redraw(KmWindow *);
void km_window_redraw_status(KmWindow *);
void km_pane_redraw(KmPane *);

/* control.c, see also control.h */
void km_control_output(KmClient *, KmPane *, const void *, size_t);

/* server.c */
_Noreturn void km_server_run(int listener, char *socket_path, bool foreground);
void km_server_check_exit(void);  /* stops when exit-empty or exit-unattached say so */
void km_server_kill(void);
void km_commands_init(void);                       /* hosts for formats and buffers; before the configuration */
void km_server_check_unattached(void); /* destroy-unattached */
void km_server_reaped(pid_t, void (*)(void *, int status), void *data); /* call when it exits */
void km_server_reaped_cancel(void *data);
void km_server_add_message(const char *, ...) KM_PRINTF(1,2);
/* Hooks and control clients. event is a hook name such as "window-renamed". */
void km_notify(const char *event, KmSession *, KmWindow *, KmPane *, KmClient *);
void km_server_option_changed(KmOptions *, const char *name);
KmScope km_scope(KmClient *, KmSession *, KmWinlink *, KmPane *); /* fills what follows from the rest */
#endif
