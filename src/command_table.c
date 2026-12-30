/* SPDX-License-Identifier: ISC */
/*
 * Commands, flags and usage texts are from cmd-*.c in tmux 3.8a.
 *
 * Copyright (c) 2007 Nicholas Marriott <nicholas.marriott@gmail.com>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF MIND, USE, DATA OR PROFITS, WHETHER
 * IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING
 * OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include "cmd.h"

/* What a value must be, for commands that take other commands. */
static KmArgKind either(const KmArgs *args, unsigned index) { (void)args; (void)index; return KM_ARG_EITHER; }
static KmArgKind if_shell_value(const KmArgs *args, unsigned index) {
    (void)args;
    return index==1 || index==2?KM_ARG_EITHER:KM_ARG_STRING;
}
static KmArgKind run_shell_value(const KmArgs *args, unsigned index) {
    (void)index;
    return km_args_has(args,'C')?KM_ARG_EITHER:KM_ARG_STRING;
}
static KmArgKind option_value(const KmArgs *args, unsigned index) {
    return index==1 || km_args_has(args,'B')?KM_ARG_EITHER:KM_ARG_STRING;
}
/* A menu is a list of name, key and command, where an empty name alone is a separator. */
static KmArgKind menu(const KmArgs *args, unsigned index) {
    for(unsigned at=0;at<index;) {
        const char *name=km_args_string(args,at++);
        if(!name || !*name) continue;
        if(at++==index) return KM_ARG_STRING;
        if(at++==index) return KM_ARG_EITHER;
    }
    return KM_ARG_STRING;
}
static KmResult unimplemented(KmCommand *command, KmItem *item) {
    km_item_error(item,"%s: not implemented in kmux yet",command->entry->name);
    return KM_FAILED;
}

static const KmCommandEntry attach_session={
    .name="attach-session", .alias="attach", .args={"c:dEf:rt:x",0,0,NULL},
    .usage="[-dErx] [-c working-directory] [-f flags] [-t target-session]",
    .flags=KM_CMD_START_SERVER|KM_CMD_READONLY, .run=km_cmd_attach_session
};
static const KmCommandEntry bind_key={
    .name="bind-key", .alias="bind", .args={"nrN:T:",1,-1,either},
    .usage="[-nr] [-T key-table] [-N note] key [command [argument ...]]",
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_bind_key
};
static const KmCommandEntry break_pane={
    .name="break-pane", .alias="breakp", .args={"abdPF:n:s:t:Wx:X:y:Y:",0,0,NULL},
    .usage="[-abdPW] [-F format] [-n window-name] [-s src-pane] [-t dst-window] [-x width] "
           "[-y height] [-X x-position] [-Y y-position]",
    .source={'s',KM_TARGET_PANE,0}, .target={'t',KM_TARGET_WINDOW,KM_FIND_WINDOW_INDEX},
    .run=km_cmd_break_pane
};
static const KmCommandEntry capture_pane={
    .name="capture-pane", .alias="capturep", .args={"ab:CeE:FHIJLMNpPqRS:Tt:",0,0,NULL},
    .usage="[-aCeFHIJLMNpPqRT] [-b buffer-name] [-E end-line] [-S start-line] [-t target-pane]",
    .target={'t',KM_TARGET_PANE,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_capture_pane
};
static const KmCommandEntry choose_buffer={
    .name="choose-buffer", .alias=NULL, .args={"F:f:K:kNO:rt:yZ",0,1,either},
    .usage="[-kNrZ] [-F format] [-f filter] [-K key-format] [-O sort-order] [-t target-pane] "
           "[template]",
    .target={'t',KM_TARGET_PANE,0},
    .run=km_cmd_choose
};
static const KmCommandEntry choose_client={
    .name="choose-client", .alias=NULL, .args={"F:f:hiK:kNO:rt:yZ",0,1,either},
    .usage="[-hikNrZ] [-F format] [-f filter] [-K key-format] [-O sort-order] [-t target-pane] "
           "[template]",
    .target={'t',KM_TARGET_PANE,0},
    .run=km_cmd_choose
};
static const KmCommandEntry choose_tree={
    .name="choose-tree", .alias=NULL, .args={"F:f:GhK:kNO:rst:wyZ",0,1,either},
    .usage="[-GhkNrswZ] [-F format] [-f filter] [-K key-format] [-O sort-order] "
           "[-t target-pane] [template]",
    .target={'t',KM_TARGET_PANE,0},
    .run=km_cmd_choose
};
static const KmCommandEntry clear_history={
    .name="clear-history", .alias="clearhist", .args={"Ht:",0,0,NULL},
    .usage="[-H] [-t target-pane]",
    .target={'t',KM_TARGET_PANE,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_clear_history
};
static const KmCommandEntry clear_prompt_history={
    .name="clear-prompt-history", .alias="clearphist", .args={"T:",0,0,NULL},
    .usage="[-T prompt-type]",
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_clear_prompt_history
};
static const KmCommandEntry clock_mode={
    .name="clock-mode", .alias=NULL, .args={"t:",0,0,NULL},
    .usage="[-t target-pane]",
    .target={'t',KM_TARGET_PANE,0},
    .flags=KM_CMD_AFTER_HOOK, .run=unimplemented
};
static const KmCommandEntry command_prompt={
    .name="command-prompt", .alias=NULL, .args={"1CbeFiklI:NPp:t:T:",0,1,either},
    .usage="[-1CbeFiklNP] [-I inputs] [-p prompts] [-t target-client] [-T prompt-type] "
           "[template]",
    .flags=KM_CMD_CLIENT_TFLAG, .run=km_cmd_command_prompt
};
static const KmCommandEntry confirm_before={
    .name="confirm-before", .alias="confirm", .args={"bc:p:t:y",1,1,either},
    .usage="[-by] [-c confirm-key] [-p prompt] [-t target-client] command",
    .flags=KM_CMD_CLIENT_TFLAG, .run=km_cmd_confirm_before
};
static const KmCommandEntry copy_mode={
    .name="copy-mode", .alias=NULL, .args={"dekHMqSs:t:u",0,0,NULL},
    .usage="[-dekHMqSu] [-s src-pane] [-t target-pane]",
    .source={'s',KM_TARGET_PANE,0}, .target={'t',KM_TARGET_PANE,0},
    .flags=KM_CMD_AFTER_HOOK|KM_CMD_READONLY, .run=km_cmd_copy_mode
};
static const KmCommandEntry customize_mode={
    .name="customize-mode", .alias=NULL, .args={"F:f:kNt:yZ",0,0,NULL},
    .usage="[-kNZ] [-F format] [-f filter] [-t target-pane]",
    .target={'t',KM_TARGET_PANE,0},
    .run=km_cmd_choose
};
static const KmCommandEntry delete_buffer={
    .name="delete-buffer", .alias="deleteb", .args={"b:",0,0,NULL},
    .usage="[-b buffer-name]",
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_delete_buffer
};
static const KmCommandEntry detach_client={
    .name="detach-client", .alias="detach", .args={"aE:s:t:P",0,0,NULL},
    .usage="[-aP] [-E shell-command] [-s target-session] [-t target-client]",
    .source={'s',KM_TARGET_SESSION,KM_FIND_CANFAIL},
    .flags=KM_CMD_READONLY|KM_CMD_CLIENT_TFLAG, .run=km_cmd_detach_client
};
static const KmCommandEntry display_menu={
    .name="display-menu", .alias="menu", .args={"b:c:C:H:s:S:MOt:T:x:y:",1,-1,menu},
    .usage="[-MO] [-b border-lines] [-c target-client] [-C starting-choice] [-H selected-style] "
           "[-s style] [-S border-style] [-t target-pane] [-T title] [-x position] "
           "[-y position] name [key] [command] ...",
    .target={'t',KM_TARGET_PANE,0},
    .flags=KM_CMD_AFTER_HOOK|KM_CMD_CLIENT_CFLAG, .run=unimplemented
};
static const KmCommandEntry display_message={
    .name="display-message", .alias="display", .args={"aCc:d:jlINpt:F:v",0,1,NULL},
    .usage="[-aCIjlNpv] [-c target-client] [-d delay] [-F format] [-t target-pane] [message]",
    .target={'t',KM_TARGET_PANE,KM_FIND_CANFAIL},
    .flags=KM_CMD_AFTER_HOOK|KM_CMD_CLIENT_CFLAG|KM_CMD_CLIENT_CANFAIL, .run=km_cmd_display_message
};
static const KmCommandEntry display_popup={
    .name="display-popup", .alias="popup", .args={"Bb:Cc:d:e:Eh:kNs:S:t:T:w:x:y:",0,-1,NULL},
    .usage="[-BCEkN] [-b border-lines] [-c target-client] [-d start-directory] [-e environment] "
           "[-h height] [-s style] [-S border-style] [-t target-pane] [-T title] [-w width] "
           "[-x position] [-y position] [shell-command [argument ...]]",
    .target={'t',KM_TARGET_PANE,0},
    .flags=KM_CMD_AFTER_HOOK|KM_CMD_CLIENT_CFLAG, .run=unimplemented
};
static const KmCommandEntry display_panes={
    .name="display-panes", .alias="displayp", .args={"d:kNs:t:Z",0,1,either},
    .usage="[-kNZ] [-d duration] [-s source-window] [-t target-pane] [template]",
    .source={'s',KM_TARGET_WINDOW,0}, .target={'t',KM_TARGET_PANE,0},
    .flags=KM_CMD_AFTER_HOOK, .run=unimplemented
};
static const KmCommandEntry find_window={
    .name="find-window", .alias="findw", .args={"CiNrt:TZ",1,1,NULL},
    .usage="[-CiNrTZ] [-t target-pane] match-string",
    .target={'t',KM_TARGET_PANE,0},
    .run=km_cmd_find_window
};
static const KmCommandEntry has_session={
    .name="has-session", .alias="has", .args={"t:",0,0,NULL},
    .usage="[-t target-session]",
    .target={'t',KM_TARGET_SESSION,0},
    .run=km_cmd_has_session
};
static const KmCommandEntry if_shell={
    .name="if-shell", .alias="if", .args={"bFt:",2,3,if_shell_value},
    .usage="[-bF] [-t target-pane] shell-command command [command]",
    .target={'t',KM_TARGET_PANE,KM_FIND_CANFAIL},
    .run=km_cmd_if_shell
};
static const KmCommandEntry join_pane={
    .name="join-pane", .alias="joinp", .args={"bdfhvp:l:s:t:",0,0,NULL},
    .usage="[-bdfhv] [-l size] [-s src-pane] [-t dst-pane]",
    .source={'s',KM_TARGET_PANE,KM_FIND_DEFAULT_MARKED}, .target={'t',KM_TARGET_PANE,0},
    .run=km_cmd_join_pane
};
static const KmCommandEntry kill_pane={
    .name="kill-pane", .alias="killp", .args={"af:t:",0,0,NULL},
    .usage="[-a] [-f filter] [-t target-pane]",
    .target={'t',KM_TARGET_PANE,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_kill_pane
};
static const KmCommandEntry kill_server={
    .name="kill-server", .alias=NULL, .args={"",0,0,NULL},
    .usage="",
    .run=km_cmd_kill_server
};
static const KmCommandEntry kill_session={
    .name="kill-session", .alias=NULL, .args={"aCgf:t:",0,0,NULL},
    .usage="[-aCg] [-f filter] [-t target-session]",
    .target={'t',KM_TARGET_SESSION,0},
    .run=km_cmd_kill_session
};
static const KmCommandEntry kill_window={
    .name="kill-window", .alias="killw", .args={"af:t:",0,0,NULL},
    .usage="[-a] [-f filter] [-t target-window]",
    .target={'t',KM_TARGET_WINDOW,0},
    .run=km_cmd_kill_window
};
static const KmCommandEntry last_pane={
    .name="last-pane", .alias="lastp", .args={"det:Z",0,0,NULL},
    .usage="[-deZ] [-t target-window]",
    .target={'t',KM_TARGET_WINDOW,0},
    .run=km_cmd_last_pane
};
static const KmCommandEntry last_window={
    .name="last-window", .alias="last", .args={"t:",0,0,NULL},
    .usage="[-t target-session]",
    .target={'t',KM_TARGET_SESSION,0},
    .run=km_cmd_last_window
};
static const KmCommandEntry link_window={
    .name="link-window", .alias="linkw", .args={"abdks:t:",0,0,NULL},
    .usage="[-abdk] [-s src-window] [-t dst-window]",
    .source={'s',KM_TARGET_WINDOW,0},
    .run=km_cmd_link_window
};
static const KmCommandEntry list_buffers={
    .name="list-buffers", .alias="lsb", .args={"F:f:O:r",0,0,NULL},
    .usage="[-F format] [-f filter] [-O order]",
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_list_buffers
};
static const KmCommandEntry list_clients={
    .name="list-clients", .alias="lsc", .args={"F:f:O:rt:",0,0,NULL},
    .usage="[-F format] [-f filter] [-O order][-t target-session]",
    .target={'t',KM_TARGET_SESSION,0},
    .flags=KM_CMD_READONLY|KM_CMD_AFTER_HOOK, .run=km_cmd_list_clients
};
static const KmCommandEntry list_commands={
    .name="list-commands", .alias="lscm", .args={"F:",0,1,NULL},
    .usage="[-F format] [command]",
    .flags=KM_CMD_START_SERVER|KM_CMD_AFTER_HOOK, .run=km_cmd_list_commands
};
static const KmCommandEntry list_keys={
    .name="list-keys", .alias="lsk", .args={"1aF:NO:P:rT:",0,1,NULL},
    .usage="[-1aNr] [-F format] [-O order] [-P prefix-string][-T key-table] [key]",
    .flags=KM_CMD_START_SERVER|KM_CMD_AFTER_HOOK, .run=km_cmd_list_keys
};
static const KmCommandEntry list_panes={
    .name="list-panes", .alias="lsp", .args={"aF:f:O:rst:",0,0,NULL},
    .usage="[-asr] [-F format] [-f filter] [-O order][-t target-window]",
    .target={'t',KM_TARGET_WINDOW,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_list_panes
};
static const KmCommandEntry list_sessions={
    .name="list-sessions", .alias="ls", .args={"F:f:O:r",0,0,NULL},
    .usage="[-r] [-F format] [-f filter] [-O order]",
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_list_sessions
};
static const KmCommandEntry list_windows={
    .name="list-windows", .alias="lsw", .args={"aF:f:O:rt:",0,0,NULL},
    .usage="[-ar] [-F format] [-f filter] [-O order][-t target-session]",
    .target={'t',KM_TARGET_SESSION,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_list_windows
};
static const KmCommandEntry load_buffer={
    .name="load-buffer", .alias="loadb", .args={"b:t:w",1,1,NULL},
    .usage="[-b buffer-name] [-t target-client] path",
    .flags=KM_CMD_AFTER_HOOK|KM_CMD_CLIENT_TFLAG|KM_CMD_CLIENT_CANFAIL, .run=km_cmd_load_buffer
};
static const KmCommandEntry lock_client={
    .name="lock-client", .alias="lockc", .args={"t:",0,0,NULL},
    .usage="[-t target-client]",
    .flags=KM_CMD_AFTER_HOOK|KM_CMD_CLIENT_TFLAG, .run=km_cmd_lock_client
};
static const KmCommandEntry lock_server={
    .name="lock-server", .alias="lock", .args={"",0,0,NULL},
    .usage="",
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_lock_server
};
static const KmCommandEntry lock_session={
    .name="lock-session", .alias="locks", .args={"t:",0,0,NULL},
    .usage="[-t target-session]",
    .target={'t',KM_TARGET_SESSION,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_lock_session
};
static const KmCommandEntry move_pane={
    .name="move-pane", .alias="movep", .args={"bdD::fhMvl:L::P:R::s:t:U::X:Y:z:",0,0,NULL},
    .usage="[-bdfhMv] [-D lines] [-l size] [-L columns] [-P position] [-R columns] "
           "[-s src-pane] [-t dst-pane] [-U lines] [-X x-position] [-Y y-position] [-z z-index]",
    .source={'s',KM_TARGET_PANE,KM_FIND_DEFAULT_MARKED}, .target={'t',KM_TARGET_PANE,0},
    .run=km_cmd_move_pane
};
static const KmCommandEntry move_window={
    .name="move-window", .alias="movew", .args={"abdkrs:t:",0,0,NULL},
    .usage="[-abdkr] [-s src-window] [-t dst-window]",
    .source={'s',KM_TARGET_WINDOW,0},
    .run=km_cmd_move_window
};
static const KmCommandEntry new_pane={
    .name="new-pane", .alias="newp", .args={"AbB:Cc:Dde:EfF:hIkl:KLMm:Op:PR:s:S:t:T:vWx:X:y:Y:Z",0,-1,NULL},
    .usage="[-AbCDefhIkKLMOPvWZ] [-B border-lines] [-c start-directory] [-e environment] "
           "[-F format] [-l size] [-m message] [-p percentage] [-s style] "
           "[-S active-border-style] [-R inactive-border-style] [-T title] [-x width] "
           "[-y height] [-X x-position] [-Y y-position] [-t target-pane] "
           "[shell-command [argument ...]]",
    .target={'t',KM_TARGET_PANE,0},
    .run=km_cmd_new_pane
};
static const KmCommandEntry new_session={
    .name="new-session", .alias="new", .args={"Ac:dDe:EF:f:n:Ps:t:x:Xy:",0,-1,NULL},
    .usage="[-AdDEPX] [-c start-directory] [-e environment] [-F format] [-f flags] "
           "[-n window-name] [-s session-name] [-t target-session] [-x width] [-y height] "
           "[shell-command [argument ...]]",
    .target={'t',KM_TARGET_SESSION,KM_FIND_CANFAIL},
    .flags=KM_CMD_START_SERVER, .run=km_cmd_new_session
};
static const KmCommandEntry new_window={
    .name="new-window", .alias="neww", .args={"abc:de:EF:kn:PSt:",0,-1,NULL},
    .usage="[-abdEkPS] [-c start-directory] [-e environment] [-F format] [-n window-name] "
           "[-t target-window] [shell-command [argument ...]]",
    .target={'t',KM_TARGET_WINDOW,KM_FIND_WINDOW_INDEX},
    .run=km_cmd_new_window
};
static const KmCommandEntry next_layout={
    .name="next-layout", .alias="nextl", .args={"t:",0,0,NULL},
    .usage="[-t target-window]",
    .target={'t',KM_TARGET_WINDOW,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_next_layout
};
static const KmCommandEntry next_window={
    .name="next-window", .alias="next", .args={"at:",0,0,NULL},
    .usage="[-a] [-t target-session]",
    .target={'t',KM_TARGET_SESSION,0},
    .run=km_cmd_next_window
};
static const KmCommandEntry paste_buffer={
    .name="paste-buffer", .alias="pasteb", .args={"db:prSs:t:",0,0,NULL},
    .usage="[-dprS] [-s separator] [-b buffer-name] [-t target-pane]",
    .target={'t',KM_TARGET_PANE,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_paste_buffer
};
static const KmCommandEntry pipe_pane={
    .name="pipe-pane", .alias="pipep", .args={"IOot:",0,1,NULL},
    .usage="[-IOo] [-t target-pane] [shell-command]",
    .target={'t',KM_TARGET_PANE,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_pipe_pane
};
static const KmCommandEntry previous_layout={
    .name="previous-layout", .alias="prevl", .args={"t:",0,0,NULL},
    .usage="[-t target-window]",
    .target={'t',KM_TARGET_WINDOW,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_previous_layout
};
static const KmCommandEntry previous_window={
    .name="previous-window", .alias="prev", .args={"at:",0,0,NULL},
    .usage="[-a] [-t target-session]",
    .target={'t',KM_TARGET_SESSION,0},
    .run=km_cmd_previous_window
};
static const KmCommandEntry refresh_client={
    .name="refresh-client", .alias="refresh", .args={"A:B:cC:Df:r:F:lLRSt:U",0,1,NULL},
    .usage="[-cDlLRSU] [-A pane:state] [-B name:what:format] [-C XxY] [-f flags] "
           "[-r pane:report] [-t target-client] [adjustment]",
    .flags=KM_CMD_AFTER_HOOK|KM_CMD_CLIENT_TFLAG, .run=km_cmd_refresh_client
};
static const KmCommandEntry rename_session={
    .name="rename-session", .alias="rename", .args={"t:",1,1,NULL},
    .usage="[-t target-session] new-name",
    .target={'t',KM_TARGET_SESSION,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_rename_session
};
static const KmCommandEntry rename_window={
    .name="rename-window", .alias="renamew", .args={"t:",1,1,NULL},
    .usage="[-t target-window] new-name",
    .target={'t',KM_TARGET_WINDOW,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_rename_window
};
static const KmCommandEntry resize_pane={
    .name="resize-pane", .alias="resizep", .args={"D::L::MR::Tt:U::x:y:Z",0,1,NULL},
    .usage="[-MTZ] [-D lines] [-L columns] [-R columns] [-U lines] [-x width] [-y height] "
           "[-t target-pane]",
    .target={'t',KM_TARGET_PANE,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_resize_pane
};
static const KmCommandEntry resize_window={
    .name="resize-window", .alias="resizew", .args={"aADLRt:Ux:y:",0,1,NULL},
    .usage="[-aADLRU] [-x width] [-y height] [-t target-window] [adjustment]",
    .target={'t',KM_TARGET_WINDOW,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_resize_window
};
static const KmCommandEntry respawn_pane={
    .name="respawn-pane", .alias="respawnp", .args={"c:e:Ekt:",0,-1,NULL},
    .usage="[-Ek] [-c start-directory] [-e environment] [-t target-pane] "
           "[shell-command [argument ...]]",
    .target={'t',KM_TARGET_PANE,0},
    .run=km_cmd_respawn_pane
};
static const KmCommandEntry respawn_window={
    .name="respawn-window", .alias="respawnw", .args={"c:e:Ekt:",0,-1,NULL},
    .usage="[-Ek] [-c start-directory] [-e environment] [-t target-window] "
           "[shell-command [argument ...]]",
    .target={'t',KM_TARGET_WINDOW,0},
    .run=km_cmd_respawn_window
};
static const KmCommandEntry rotate_window={
    .name="rotate-window", .alias="rotatew", .args={"Dt:UZ",0,0,NULL},
    .usage="[-DUZ] [-t target-window]",
    .target={'t',KM_TARGET_WINDOW,0},
    .run=km_cmd_rotate_window
};
static const KmCommandEntry run_shell={
    .name="run-shell", .alias="run", .args={"bd:Ct:Es:c:",0,-1,run_shell_value},
    .usage="[-bCE] [-c start-directory] [-d delay] [-t target-pane] "
           "[shell-command [argument ...]]",
    .target={'t',KM_TARGET_PANE,KM_FIND_CANFAIL},
    .run=km_cmd_run_shell
};
static const KmCommandEntry save_buffer={
    .name="save-buffer", .alias="saveb", .args={"ab:",1,1,NULL},
    .usage="[-a] [-b buffer-name] path",
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_save_buffer
};
static const KmCommandEntry select_layout={
    .name="select-layout", .alias="selectl", .args={"Enopt:",0,1,NULL},
    .usage="[-Enop] [-t target-pane] [layout-name]",
    .target={'t',KM_TARGET_PANE,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_select_layout
};
static const KmCommandEntry select_pane={
    .name="select-pane", .alias="selectp", .args={"DdegLlMmP:RT:t:UZ",0,0,NULL},
    .usage="[-DdeLlMmRUZ] [-T title] [-t target-pane]",
    .target={'t',KM_TARGET_PANE,0},
    .run=km_cmd_select_pane
};
static const KmCommandEntry select_window={
    .name="select-window", .alias="selectw", .args={"lnpTt:",0,0,NULL},
    .usage="[-lnpT] [-t target-window]",
    .target={'t',KM_TARGET_WINDOW,0},
    .run=km_cmd_select_window
};
static const KmCommandEntry send_keys={
    .name="send-keys", .alias="send", .args={"c:FHKlMN:Rt:X",0,-1,NULL},
    .usage="[-FHKlMRX] [-c target-client] [-N repeat-count] [-t target-pane] [key ...]",
    .target={'t',KM_TARGET_PANE,0},
    .flags=KM_CMD_AFTER_HOOK|KM_CMD_CLIENT_CFLAG|KM_CMD_CLIENT_CANFAIL|KM_CMD_READONLY, .run=km_cmd_send_keys
};
static const KmCommandEntry send_prefix={
    .name="send-prefix", .alias=NULL, .args={"2t:",0,0,NULL},
    .usage="[-2] [-t target-pane]",
    .target={'t',KM_TARGET_PANE,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_send_prefix
};
static const KmCommandEntry server_access={
    .name="server-access", .alias=NULL, .args={"adglrw",0,1,NULL},
    .usage="[-adglrw] [-t target-pane] [user|group]",
    .flags=KM_CMD_CLIENT_CANFAIL, .run=km_cmd_server_access
};
static const KmCommandEntry set_buffer={
    .name="set-buffer", .alias="setb", .args={"ab:t:n:w",0,1,NULL},
    .usage="[-aw] [-b buffer-name] [-n new-buffer-name] [-t target-client] [data]",
    .flags=KM_CMD_AFTER_HOOK|KM_CMD_CLIENT_TFLAG|KM_CMD_CLIENT_CANFAIL, .run=km_cmd_set_buffer
};
static const KmCommandEntry set_environment={
    .name="set-environment", .alias="setenv", .args={"Fhgrt:u",1,2,NULL},
    .usage="[-Fhgru] [-t target-session] variable [value]",
    .target={'t',KM_TARGET_SESSION,KM_FIND_CANFAIL},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_set_environment
};
static const KmCommandEntry set_hook={
    .name="set-hook", .alias=NULL, .args={"agpERTt:uB:w",0,2,option_value},
    .usage="[-agpERTuw] [-B name:what:format] [-t target-pane] [hook] [command]",
    .target={'t',KM_TARGET_PANE,KM_FIND_CANFAIL},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_set_hook
};
static const KmCommandEntry set_option={
    .name="set-option", .alias="set", .args={"aFgopqst:uUw",1,2,option_value},
    .usage="[-aFgopqsuUw] [-t target-pane] option [value]",
    .target={'t',KM_TARGET_PANE,KM_FIND_CANFAIL},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_set_option
};
static const KmCommandEntry set_window_option={
    .name="set-window-option", .alias="setw", .args={"aFgoqt:u",1,2,option_value},
    .usage="[-aFgoqu] [-t target-window] option [value]",
    .target={'t',KM_TARGET_WINDOW,KM_FIND_CANFAIL},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_set_window_option
};
static const KmCommandEntry show_buffer={
    .name="show-buffer", .alias="showb", .args={"b:",0,0,NULL},
    .usage="[-b buffer-name]",
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_show_buffer
};
static const KmCommandEntry show_environment={
    .name="show-environment", .alias="showenv", .args={"hgst:",0,1,NULL},
    .usage="[-hgs] [-t target-session] [variable]",
    .target={'t',KM_TARGET_SESSION,KM_FIND_CANFAIL},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_show_environment
};
static const KmCommandEntry show_hooks={
    .name="show-hooks", .alias=NULL, .args={"BF:gpt:w",0,1,NULL},
    .usage="[-Bgpw] [-F format] [-t target-pane] [hook]",
    .target={'t',KM_TARGET_PANE,KM_FIND_CANFAIL},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_show_hooks
};
static const KmCommandEntry show_messages={
    .name="show-messages", .alias="showmsgs", .args={"JTt:",0,0,NULL},
    .usage="[-JT] [-t target-client]",
    .flags=KM_CMD_AFTER_HOOK|KM_CMD_CLIENT_TFLAG|KM_CMD_CLIENT_CANFAIL, .run=km_cmd_show_messages
};
static const KmCommandEntry show_options={
    .name="show-options", .alias="show", .args={"AgF:Hpqst:vw",0,1,NULL},
    .usage="[-AgHpqsvw] [-F format] [-t target-pane] [option]",
    .target={'t',KM_TARGET_PANE,KM_FIND_CANFAIL},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_show_options
};
static const KmCommandEntry show_prompt_history={
    .name="show-prompt-history", .alias="showphist", .args={"T:",0,0,NULL},
    .usage="[-T prompt-type]",
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_show_prompt_history
};
static const KmCommandEntry show_window_options={
    .name="show-window-options", .alias="showw", .args={"F:gvt:",0,1,NULL},
    .usage="[-gv] [-F format] [-t target-window] [option]",
    .target={'t',KM_TARGET_WINDOW,KM_FIND_CANFAIL},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_show_window_options
};
static const KmCommandEntry source_file={
    .name="source-file", .alias="source", .args={"t:Fnqv",1,-1,NULL},
    .usage="[-Fnqv] [-t target-pane] path ...",
    .target={'t',KM_TARGET_PANE,KM_FIND_CANFAIL},
    .run=km_cmd_source_file
};
static const KmCommandEntry split_window={
    .name="split-window", .alias="splitw", .args={"bB:c:de:EfF:hIkl:m:p:PR:s:S:t:T:vWZ",0,-1,NULL},
    .usage="[-bdefhIklPvWZ] [-B border-lines] [-c start-directory] [-e environment] [-F format] "
           "[-l size] [-m message] [-p percentage] [-s style] [-S active-border-style] "
           "[-R inactive-border-style] [-T title] [-t target-pane] "
           "[shell-command [argument ...]]",
    .target={'t',KM_TARGET_PANE,0},
    .run=km_cmd_split_window
};
static const KmCommandEntry start_server={
    .name="start-server", .alias="start", .args={"",0,0,NULL},
    .usage="",
    .flags=KM_CMD_START_SERVER, .run=km_cmd_start_server
};
static const KmCommandEntry suspend_client={
    .name="suspend-client", .alias="suspendc", .args={"t:",0,0,NULL},
    .usage="[-t target-client]",
    .flags=KM_CMD_CLIENT_TFLAG, .run=km_cmd_suspend_client
};
static const KmCommandEntry swap_pane={
    .name="swap-pane", .alias="swapp", .args={"dDs:t:UZ",0,0,NULL},
    .usage="[-dDUZ] [-s src-pane] [-t dst-pane]",
    .source={'s',KM_TARGET_PANE,KM_FIND_DEFAULT_MARKED}, .target={'t',KM_TARGET_PANE,0},
    .run=km_cmd_swap_pane
};
static const KmCommandEntry swap_window={
    .name="swap-window", .alias="swapw", .args={"ds:t:",0,0,NULL},
    .usage="[-d] [-s src-window] [-t dst-window]",
    .source={'s',KM_TARGET_WINDOW,KM_FIND_DEFAULT_MARKED}, .target={'t',KM_TARGET_WINDOW,0},
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_swap_window
};
static const KmCommandEntry switch_client={
    .name="switch-client", .alias="switchc", .args={"c:EFlnO:pt:rT:Z",0,0,NULL},
    .usage="[-ElnprZ] [-c target-client] [-t target-session] [-T key-table] [-O order]",
    .flags=KM_CMD_READONLY|KM_CMD_CLIENT_CFLAG, .run=km_cmd_switch_client
};
static const KmCommandEntry switch_mode={
    .name="switch-mode", .alias=NULL, .args={"F:kst:wZ",0,1,either},
    .usage="[-kswZ] [-F format] [-t target-pane] [command]",
    .target={'t',KM_TARGET_PANE,0},
    .run=km_cmd_choose
};
static const KmCommandEntry unbind_key={
    .name="unbind-key", .alias="unbind", .args={"anqT:",0,1,NULL},
    .usage="[-anq] [-T key-table] key",
    .flags=KM_CMD_AFTER_HOOK, .run=km_cmd_unbind_key
};
static const KmCommandEntry unlink_window={
    .name="unlink-window", .alias="unlinkw", .args={"kt:",0,0,NULL},
    .usage="[-k] [-t target-window]",
    .target={'t',KM_TARGET_WINDOW,0},
    .run=km_cmd_unlink_window
};
static const KmCommandEntry wait_for={
    .name="wait-for", .alias="wait", .args={"EF:LSUlvw:",1,1,NULL},
    .usage="[-ELSUlv] [-F format] [-w waiter] name",
    .run=km_cmd_wait_for
};

/* In the order in which list-commands prints them. */
const KmCommandEntry *const km_command_table[]={
    &attach_session, &bind_key, &break_pane, &capture_pane, &choose_buffer, &choose_client,
    &choose_tree, &clear_history, &clear_prompt_history, &clock_mode, &command_prompt,
    &confirm_before, &copy_mode, &customize_mode, &delete_buffer, &detach_client, &display_menu,
    &display_message, &display_popup, &display_panes, &find_window, &has_session, &if_shell,
    &join_pane, &kill_pane, &kill_server, &kill_session, &kill_window, &last_pane, &last_window,
    &link_window, &list_buffers, &list_clients, &list_commands, &list_keys, &list_panes,
    &list_sessions, &list_windows, &load_buffer, &lock_client, &lock_server, &lock_session,
    &move_pane, &move_window, &new_pane, &new_session, &new_window, &next_layout, &next_window,
    &paste_buffer, &pipe_pane, &previous_layout, &previous_window, &refresh_client, &rename_session,
    &rename_window, &resize_pane, &resize_window, &respawn_pane, &respawn_window, &rotate_window,
    &run_shell, &save_buffer, &select_layout, &select_pane, &select_window, &send_keys,
    &send_prefix, &server_access, &set_buffer, &set_environment, &set_hook, &set_option,
    &set_window_option, &show_buffer, &show_environment, &show_hooks, &show_messages, &show_options,
    &show_prompt_history, &show_window_options, &source_file, &split_window, &start_server,
    &suspend_client, &swap_pane, &swap_window, &switch_client, &switch_mode, &unbind_key,
    &unlink_window, &wait_for,
};
const size_t km_command_count=KM_COUNT(km_command_table);
