/* SPDX-License-Identifier: MIT */
#ifndef KMUX_CMD_H
#define KMUX_CMD_H
#include "config.h"
#include "queue.h"
#include "sort.h"

/* What the files that run commands share. The commands themselves are at the end. */

/* ---- Formats */
char *km_expand(KmItem *, const char *text, const KmScope *);
char *km_expand_target(KmItem *, const char *text); /* with the item's target and target client */
KmScope km_target_scope(const KmItem *);            /* the same two as a scope */
bool km_filter(KmFormat *, const char *filter);     /* true if filter is NULL */
/* -O and -r. Reports a bad order. */
bool km_sort_args(KmItem *, const KmArgs *, KmSort *);
/* Prints one line for each: expands text with every scope that passes the filter. */
typedef struct { KmItem *item; const char *text,*filter; size_t line; } KmListing;
KmFormat *km_listing_format(KmListing *, const KmScope *); /* with the variable "line" */
void km_listing_print(KmListing *, KmFormat *);            /* frees the format */

/* ---- Names, folders, programs */
char *km_clean_name(const char *, bool untrusted); /* NULL if it is not UTF-8. untrusted: no #( in it */
/* A name from a flag, expanded and clean. NULL after "invalid WHAT name: x". */
char *km_name_argument(KmItem *, const char *text, const KmScope *, const char *what);
char *km_folder_argument(KmItem *);                /* -c for a new program, NULL if not given */
KmEnviron *km_environ_argument(const KmArgs *);    /* all -e */
const char *km_shell_for(const KmSession *);       /* default-shell, or /bin/sh if that is no good */
char *km_words_text(const KmStrings *);            /* one line, quoted where needed */
/* ignore-size, read-only and so on, with ! to clear. */
void km_client_set_flags(KmClient *, const char *text);
char *km_client_flags_text(const KmClient *);
bool km_client_attached(const KmClient *);         /* has a session and is not going away */

/* ---- Commands made from text or arguments */
KmCommandList *km_text_commands(const char *text, KmConfigLoad *, char **error); /* text that is not a file */
/* An argument that is a command, kept to run later. */
typedef struct KmDeferred KmDeferred;
KmDeferred *km_deferred_new(KmCommand *, KmItem *, unsigned index, const char *fallback, bool wait, bool expand);
KmCommandList *km_deferred_commands(KmDeferred *, char *const *with, unsigned count, char **error);
void km_deferred_free(KmDeferred *);
char *km_deferred_name(const KmDeferred *);        /* of its first command; caller frees */
/* The same at once. NULL if it is wrong, which is reported. */
KmCommandList *km_argument_commands(KmCommand *, KmItem *, unsigned index, bool expand);

/* ---- A command that needs all panes in their places, and zooms again afterwards. The pane that is active
 * then is the one that gets zoomed. */
typedef struct { KmWindow *window; uint32_t pane; bool again; } KmZoom;
KmZoom km_zoom_push(KmWindow *, bool always, bool keep); /* always: zoom afterwards even if it was not */
void km_zoom_pop(const KmZoom *);

/* The arguments that new-window, split-window and the respawn commands share: -c, -e, -E and the program. */
void km_spawn_arguments(KmItem *, KmSpawn *);
void km_spawn_arguments_free(KmSpawn *);
/* False, after an error, if there is a program for a pane that shall be empty. */
bool km_empty_argument(KmItem *, bool *empty);
void km_print_place(KmItem *, const char *fallback, const KmScope *); /* -P and -F */

/* ---- Places */
int km_make_room(KmWinlink *, bool before);  /* -a and -b: moves windows up, gives the free index or -1 */
/* Puts the window at another place too. NULL after an error, which is reported. */
KmWinlink *km_link_window(KmItem *, KmWinlink *from, KmSession *to, int index, bool kill, bool select);
void km_unlink_window(KmSession *, KmWinlink *); /* ends the session, or its group, with the last one */
/* -l and -p: the size of a new tiled pane, -1 for half of the target. */
bool km_split_size(KmItem *, const KmPane *beside, KmSplit, bool full, int *size, char **error);
bool km_borderless(const KmOptions *);
/* Where the mouse is in the window, or was at the event before. */
void km_mouse_in_window(const KmMouse *, bool last, int *x, int *y);

/* -x, -y, -X and -Y of new-pane and break-pane. pane is the one that will float, or KM_PANE_NONE. */
bool km_float_place(KmItem *, KmWindow *, uint32_t pane, bool borderless, KmPlace *, char **error);
void km_set_title(KmPane *, const char *);
KmResult km_input_start(KmItem *, KmPane *); /* what the client reads goes to an empty pane; -I */

/* A size or percentage that can be a format. *error is only the reason. */
bool km_flag_size(KmItem *, char flag, int64_t low, int64_t high, int64_t full, int64_t *, char **error);

/* ---- Numbers in flags, with the error reported as "NAME: invalid" and so on */
bool km_flag_number(KmItem *, const KmArgs *, char flag, const char *name, int64_t low, int64_t high, int64_t *);

KmResult km_cmd_attach_session(KmCommand *, KmItem *);
KmResult km_cmd_bind_key(KmCommand *, KmItem *);
KmResult km_cmd_break_pane(KmCommand *, KmItem *);
KmResult km_cmd_capture_pane(KmCommand *, KmItem *);
KmResult km_cmd_choose(KmCommand *, KmItem *);         /* choose-*, customize-mode and switch-mode */
KmResult km_cmd_clear_history(KmCommand *, KmItem *);
KmResult km_cmd_clear_prompt_history(KmCommand *, KmItem *);
KmResult km_cmd_clock_mode(KmCommand *, KmItem *);
KmResult km_cmd_command_prompt(KmCommand *, KmItem *);
KmResult km_cmd_confirm_before(KmCommand *, KmItem *);
KmResult km_cmd_copy_mode(KmCommand *, KmItem *);
KmResult km_cmd_delete_buffer(KmCommand *, KmItem *);
KmResult km_cmd_detach_client(KmCommand *, KmItem *);
KmResult km_cmd_display_message(KmCommand *, KmItem *);
KmResult km_cmd_display_menu(KmCommand *, KmItem *);
KmResult km_cmd_display_popup(KmCommand *, KmItem *);
KmResult km_cmd_display_panes(KmCommand *, KmItem *);
KmResult km_cmd_find_window(KmCommand *, KmItem *);
KmResult km_cmd_has_session(KmCommand *, KmItem *);
KmResult km_cmd_if_shell(KmCommand *, KmItem *);
KmResult km_cmd_join_pane(KmCommand *, KmItem *);
KmResult km_cmd_kill_pane(KmCommand *, KmItem *);
KmResult km_cmd_kill_server(KmCommand *, KmItem *);
KmResult km_cmd_kill_session(KmCommand *, KmItem *);
KmResult km_cmd_kill_window(KmCommand *, KmItem *);
KmResult km_cmd_last_pane(KmCommand *, KmItem *);
KmResult km_cmd_last_window(KmCommand *, KmItem *);
KmResult km_cmd_link_window(KmCommand *, KmItem *);
KmResult km_cmd_list_buffers(KmCommand *, KmItem *);
KmResult km_cmd_list_clients(KmCommand *, KmItem *);
KmResult km_cmd_list_commands(KmCommand *, KmItem *);
KmResult km_cmd_list_keys(KmCommand *, KmItem *);
KmResult km_cmd_list_panes(KmCommand *, KmItem *);
KmResult km_cmd_list_sessions(KmCommand *, KmItem *);
KmResult km_cmd_list_windows(KmCommand *, KmItem *);
KmResult km_cmd_load_buffer(KmCommand *, KmItem *);
KmResult km_cmd_lock_client(KmCommand *, KmItem *);
KmResult km_cmd_lock_server(KmCommand *, KmItem *);
KmResult km_cmd_lock_session(KmCommand *, KmItem *);
KmResult km_cmd_move_pane(KmCommand *, KmItem *);
KmResult km_cmd_move_window(KmCommand *, KmItem *);
KmResult km_cmd_new_pane(KmCommand *, KmItem *);
KmResult km_cmd_new_session(KmCommand *, KmItem *);
KmResult km_cmd_new_window(KmCommand *, KmItem *);
KmResult km_cmd_next_layout(KmCommand *, KmItem *);
KmResult km_cmd_next_window(KmCommand *, KmItem *);
KmResult km_cmd_paste_buffer(KmCommand *, KmItem *);
KmResult km_cmd_pipe_pane(KmCommand *, KmItem *);
KmResult km_cmd_previous_layout(KmCommand *, KmItem *);
KmResult km_cmd_previous_window(KmCommand *, KmItem *);
KmResult km_cmd_refresh_client(KmCommand *, KmItem *);
KmResult km_cmd_rename_session(KmCommand *, KmItem *);
KmResult km_cmd_rename_window(KmCommand *, KmItem *);
KmResult km_cmd_resize_pane(KmCommand *, KmItem *);
KmResult km_cmd_resize_window(KmCommand *, KmItem *);
KmResult km_cmd_respawn_pane(KmCommand *, KmItem *);
KmResult km_cmd_respawn_window(KmCommand *, KmItem *);
KmResult km_cmd_rotate_window(KmCommand *, KmItem *);
KmResult km_cmd_run_shell(KmCommand *, KmItem *);
KmResult km_cmd_save_buffer(KmCommand *, KmItem *);
KmResult km_cmd_select_layout(KmCommand *, KmItem *);
KmResult km_cmd_select_pane(KmCommand *, KmItem *);
KmResult km_cmd_select_window(KmCommand *, KmItem *);
KmResult km_cmd_send_keys(KmCommand *, KmItem *);
KmResult km_cmd_send_prefix(KmCommand *, KmItem *);
KmResult km_cmd_server_access(KmCommand *, KmItem *);
KmResult km_cmd_set_buffer(KmCommand *, KmItem *);
KmResult km_cmd_set_environment(KmCommand *, KmItem *);
KmResult km_cmd_set_hook(KmCommand *, KmItem *);
KmResult km_cmd_set_option(KmCommand *, KmItem *);
KmResult km_cmd_set_window_option(KmCommand *, KmItem *);
KmResult km_cmd_show_buffer(KmCommand *, KmItem *);
KmResult km_cmd_show_environment(KmCommand *, KmItem *);
KmResult km_cmd_show_hooks(KmCommand *, KmItem *);
char *km_hook_watch_text(const KmOption *); /* "@name:%1:FORMAT" for one from set-hook -B, else NULL. Caller frees */
unsigned km_hook_fired(const KmOption *, int64_t *time); /* how often, and when last or 0 */
KmResult km_cmd_show_messages(KmCommand *, KmItem *);
KmResult km_cmd_show_prompt_history(KmCommand *, KmItem *);
KmResult km_cmd_show_options(KmCommand *, KmItem *);
KmResult km_cmd_show_window_options(KmCommand *, KmItem *);
KmResult km_cmd_source_file(KmCommand *, KmItem *);
KmResult km_cmd_split_window(KmCommand *, KmItem *);
KmResult km_cmd_start_server(KmCommand *, KmItem *);
KmResult km_cmd_suspend_client(KmCommand *, KmItem *);
KmResult km_cmd_swap_pane(KmCommand *, KmItem *);
KmResult km_cmd_swap_window(KmCommand *, KmItem *);
KmResult km_cmd_switch_client(KmCommand *, KmItem *);
KmResult km_cmd_unbind_key(KmCommand *, KmItem *);
KmResult km_cmd_unlink_window(KmCommand *, KmItem *);
KmResult km_cmd_wait_for(KmCommand *, KmItem *);
#endif
