/* SPDX-License-Identifier: MIT */
#ifndef KMUX_TEST_COMMANDS_H
#define KMUX_TEST_COMMANDS_H
/* A few entries of the command table, for tests that do not link the real one. */
#include "command.h"
static KmArgKind if_kind(const KmArgs *args, unsigned index) {
    (void)args; return index==1 || index==2?KM_ARG_EITHER:KM_ARG_STRING;
}
static KmArgKind any_kind(const KmArgs *args, unsigned index) { (void)args; (void)index; return KM_ARG_EITHER; }
static KmArgKind option_kind(const KmArgs *args, unsigned index) {
    return km_args_has(args,'B') || index==1?KM_ARG_EITHER:KM_ARG_STRING;
}
#define PANE "[-t target-pane]"
static const KmCommandEntry
bind_entry={.name="bind-key",.alias="bind",.args={"nrN:T:",1,-1,any_kind},
    .usage="[-nr] [-T key-table] [-N note] key [command [argument ...]]"},
display_entry={.name="display-message",.alias="display",.args={"aCc:d:jlINpt:F:v",0,1,NULL},
    .usage="[-aCIjlNpv] [-c target-client] [-d delay] [-F format] " PANE " [message]"},
if_entry={.name="if-shell",.alias="if",.args={"bFt:",2,3,if_kind},
    .usage="[-bF] " PANE " shell-command command [command]"},
session_entry={.name="new-session",.alias="new",.args={"Ac:dDe:EF:f:n:Ps:t:x:Xy:",0,-1,NULL},
    .usage="[-AdDEPX] [-c start-directory] [-e environment] [-F format] [-f flags] [-n window-name] "
           "[-s session-name] [-t target-session] [-x width] [-y height] [shell-command [argument ...]]"},
option_entry={.name="set-option",.alias="set",.args={"aFgopqst:uUw",1,2,option_kind},
    .usage="[-aFgopqsuUw] " PANE " option [value]"},
split_entry={.name="split-window",.alias="splitw",.args={"bB:c:de:EfF:hIkl:m:p:PR:s:S:t:T:vWZ",0,-1,NULL},
    .usage="[-bdefhIklPvWZ] ..."},
tree_entry={.name="choose-tree",.args={"F:f:GhK:kNO:rst:wyZ",0,1,any_kind},.usage="[-GhkNrswZ] ..."},
show_entry={.name="show-options",.alias="show",.args={"AgF:Hpqst:vw",0,1,NULL},.usage="[-AgHpqsvw] ..."},
environment_entry={.name="set-environment",.alias="setenv",.args={"Fhgrt:u",1,2,NULL},.usage="..."},
window_entry={.name="new-window",.alias="neww",.args={"abc:de:EF:kn:PSt:",0,-1,NULL},.usage="..."},
window_option_entry={.name="set-window-option",.alias="setw",.args={"aFgoqt:u",1,2,option_kind},.usage="[-aFgoqu] ..."},
messages_entry={.name="show-messages",.alias="showmsgs",.args={"JTt:",0,0,NULL},.usage="[-JT] [-t target-client]"};
#undef PANE
/* The others matter only for prefixes. */
#define NAME(n,a) &(const KmCommandEntry){.name=n,.alias=a,.args={"",0,-1,NULL},.usage=""}
const KmCommandEntry *const km_command_table[]={
    NAME("attach-session","attach"),&bind_entry,NAME("break-pane","breakp"),NAME("capture-pane","capturep"),
    NAME("choose-buffer",NULL),NAME("choose-client",NULL),&tree_entry,NAME("clear-history","clearhist"),
    NAME("clear-prompt-history","clearphist"),NAME("clock-mode",NULL),NAME("command-prompt",NULL),
    NAME("confirm-before","confirm"),NAME("copy-mode",NULL),NAME("customize-mode",NULL),
    NAME("delete-buffer","deleteb"),NAME("detach-client","detach"),NAME("display-menu","menu"),
    &display_entry,NAME("display-popup","popup"),NAME("display-panes","displayp"),
    NAME("find-window","findw"),NAME("has-session","has"),&if_entry,NAME("join-pane","joinp"),
    NAME("kill-pane","killp"),NAME("kill-server",NULL),NAME("kill-session",NULL),NAME("kill-window","killw"),
    NAME("last-pane","lastp"),NAME("last-window","last"),NAME("link-window","linkw"),
    NAME("list-buffers","lsb"),NAME("list-clients","lsc"),NAME("list-commands","lscm"),
    NAME("list-keys","lsk"),NAME("list-panes","lsp"),NAME("list-sessions","ls"),NAME("list-windows","lsw"),
    NAME("load-buffer","loadb"),NAME("lock-client","lockc"),NAME("lock-server","lock"),
    NAME("lock-session","locks"),NAME("move-pane","movep"),NAME("move-window","movew"),
    NAME("new-pane","newp"),&session_entry,&window_entry,NAME("next-layout","nextl"),
    NAME("next-window","next"),NAME("paste-buffer","pasteb"),NAME("pipe-pane","pipep"),
    NAME("previous-layout","prevl"),NAME("previous-window","prev"),NAME("refresh-client","refresh"),
    NAME("rename-session","rename"),NAME("rename-window","renamew"),NAME("resize-pane","resizep"),
    NAME("resize-window","resizew"),NAME("respawn-pane","respawnp"),NAME("respawn-window","respawnw"),
    NAME("rotate-window","rotatew"),NAME("run-shell","run"),NAME("save-buffer","saveb"),
    NAME("select-layout","selectl"),NAME("select-pane","selectp"),NAME("select-window","selectw"),
    NAME("send-keys","send"),NAME("send-prefix",NULL),NAME("server-access",NULL),NAME("set-buffer","setb"),
    &environment_entry,NAME("set-hook",NULL),&option_entry,&window_option_entry,
    NAME("show-buffer","showb"),NAME("show-environment","showenv"),NAME("show-hooks",NULL),&messages_entry,
    &show_entry,NAME("show-prompt-history","showphist"),NAME("show-window-options","showw"),
    NAME("source-file","source"),&split_entry,NAME("start-server","start"),NAME("suspend-client","suspendc"),
    NAME("swap-pane","swapp"),NAME("swap-window","swapw"),NAME("switch-client","switchc"),
    NAME("switch-mode",NULL),NAME("unbind-key","unbind"),NAME("unlink-window","unlinkw"),
    NAME("wait-for","wait"),
};
#undef NAME
const size_t km_command_count=KM_COUNT(km_command_table);
#endif
