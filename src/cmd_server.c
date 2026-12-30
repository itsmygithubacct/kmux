/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "cmd.h"
#include "access.h"
#include "control.h"
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* refresh-client and server-access. */

/* ---- refresh-client */
/* -L, -R, -U and -D move what a terminal shows of a window that is larger. -c follows the cursor again. */
static KmResult move_view(KmItem *item) {
    const KmArgs *args=item->command->args; KmClient *client=item->target_client; int64_t by=1; const char *error=NULL,*text=km_args_string(args,0);
    if(text && !km_number(text,1,INT_MAX,&by,&error)) { km_item_error(item,"adjustment %s",error); return KM_FAILED; }
    if(km_args_has(args,'c')) client->view_window=NULL;
    else if(client->session) {
        KmWindow *window=client->session->current->window; unsigned rows=km_client_view_rows(client);
        unsigned most_x=window->cols>client->cols?window->cols-client->cols:0,most_y=window->rows>rows?window->rows-rows:0;
        client->view_window=window;
        if(km_args_has(args,'L')) client->view_x=client->view_x>by?client->view_x-(unsigned)by:0;
        else if(km_args_has(args,'R')) client->view_x=client->view_x+(uint64_t)by>most_x?most_x:client->view_x+(unsigned)by;
        else if(km_args_has(args,'U')) client->view_y=client->view_y>by?client->view_y-(unsigned)by:0;
        else client->view_y=client->view_y+(uint64_t)by>most_y?most_y:client->view_y+(unsigned)by;
    }
    km_client_redraw(client);
    return KM_DONE;
}
static bool good_size(KmItem *item, unsigned cols, unsigned rows) {
    if(cols && rows && cols<=KM_LAYOUT_MAXIMUM && rows<=KM_LAYOUT_MAXIMUM) return true;
    km_item_error(item,"size too small or too big");
    return false;
}
static KmResult control_size(KmItem *item, const char *text) {
    KmClient *client=item->target_client; unsigned window,cols,rows;
    if(sscanf(text,"@%u:%ux%u",&window,&cols,&rows)==3) {
        if(!good_size(item,cols,rows)) return KM_FAILED;
        km_control_set_size(client,window,cols,rows);
    } else if(strchr(text,':') && sscanf(text,"@%u:",&window)==1) km_control_unset_size(client,window);
    else {
        if(sscanf(text,"%u,%u",&cols,&rows)!=2 && sscanf(text,"%ux%u",&cols,&rows)!=2) { km_item_error(item,"bad size argument"); return KM_FAILED; }
        if(!good_size(item,cols,rows)) return KM_FAILED;
        client->cols=cols; client->rows=rows; client->changed_size=true;
    }
    km_windows_fit_now();
    return KM_DONE;
}
/* -r %1:ANSWER: what the terminal of a control client said about its colours. */
static void report(const char *text) {
    unsigned id; const char *answer=strchr(text,':'); if(sscanf(text,"%%%u",&id)!=1 || !answer) return;
    KmPane *pane=km_pane_by_id(id); if(!pane) return;
    int32_t before=pane->control_bg; km_tty_read_colours(answer+1,&pane->control_fg,&pane->control_bg);
    if(pane->control_bg!=before) pane->style_changed=true;
}
/* -A %1:pause */
static void control_pane(KmClient *client, const char *text) {
    static const struct { const char *name; KmControlPane what; } words[]={
        {"on",KM_CONTROL_ON},{"off",KM_CONTROL_OFF},{"continue",KM_CONTROL_CONTINUE},{"pause",KM_CONTROL_PAUSE}};
    const char *colon=strchr(text,':'); unsigned id;
    if(!colon || sscanf(text,"%%%u",&id)!=1) return;
    KmPane *pane=km_pane_by_id(id);
    for(size_t i=0;pane && i<KM_COUNT(words);++i) if(!strcmp(colon+1,words[i].name)) km_control_set_pane(client,pane,words[i].what);
}
KmResult km_cmd_refresh_client(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmClient *client=item->target_client; bool control=(client->flags&KM_CLIENT_CONTROL)!=0;
    for(const char *p="cLRUD";*p;++p) if(km_args_has(args,*p)) return move_view(item);
    if(km_args_has(args,'l')) { if(client->tty) km_tty_ask_clipboard(client->tty); return KM_DONE; }
    for(const char *p="Ff";*p;++p) if(km_args_has(args,*p)) {
        unsigned before=client->flags; km_client_set_flags(client,km_args_get(args,*p));
        if((before^client->flags)&KM_CLIENT_NO_OUTPUT) km_control_forget_panes(client);
    }
    if(km_args_has(args,'r')) report(km_args_get(args,'r'));
    if(!control && (km_args_has(args,'A') || km_args_has(args,'B') || km_args_has(args,'C'))) { km_item_error(item,"not a control client"); return KM_FAILED; }
    if(km_args_has(args,'A')) { for(unsigned i=0;i<km_args_values(args,'A');++i) control_pane(client,km_args_value(args,'A',i)); return KM_DONE; }
    if(km_args_has(args,'B')) { for(unsigned i=0;i<km_args_values(args,'B');++i) km_control_subscribe(client,km_args_value(args,'B',i)); return KM_DONE; }
    if(km_args_has(args,'C')) return control_size(item,km_args_get(args,'C'));
    if(!km_args_has(args,'S')) { if(client->tty) km_tty_forget_images(client->tty); km_client_redraw(client); }
    client->force_status=true; km_client_redraw_status(client);
    return KM_DONE;
}

/* ---- server-access */
static bool find_id(KmItem *item, const char *text, KmAccessId *id, char **name) {
    char *wanted=km_expand(item,text,&(KmScope){.client=item->target_client}); const struct passwd *user; const struct group *group;
    if(id->group) { group=getgrnam(wanted); if(group) { id->id=group->gr_gid; *name=km_strdup(group->gr_name); } }
    else { user=getpwnam(wanted); if(user) { id->id=user->pw_uid; *name=km_strdup(user->pw_name); } }
    if(!*name) km_item_error(item,"unknown %s: %s",id->group?"group":"user",wanted);
    km_free(wanted);
    return *name!=NULL;
}
static KmResult change_access(KmItem *item, KmAccessId id, const char *name) {
    const KmArgs *args=item->command->args; const char *type=id.group?"group":"user";
    bool allow=km_args_has(args,'a'),read=km_args_has(args,'r'),write=km_args_has(args,'w');
    if(!id.group && (!id.id || id.id==getuid())) { km_item_error(item,"%s owns the server, can't change access",name); return KM_FAILED; }
    if(allow && km_args_has(args,'d')) { km_item_error(item,"-a and -d cannot be used together"); return KM_FAILED; }
    if(read && write) { km_item_error(item,"-r and -w cannot be used together"); return KM_FAILED; }
    if(km_args_has(args,'d')) {
        if(!km_access_known(id)) { km_item_error(item,"%s %s not found",type,name); return KM_FAILED; }
        km_access_deny(id); return KM_DONE;
    }
    if(allow && km_access_known(id)) { km_item_error(item,"%s %s is already added",type,name); return KM_FAILED; }
    if(allow || read || write) km_access_allow(id);
    if(read || write) km_access_write(id,write);
    return KM_DONE;
}
KmResult km_cmd_server_access(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmAccessId id={.group=km_args_has(args,'g')}; char *name=NULL;
    if(km_args_has(args,'l')) { km_access_print(item); return KM_DONE; }
    if(!km_args_count(args)) { km_item_error(item,"missing user or group argument"); return KM_FAILED; }
    if(!find_id(item,km_args_string(args,0),&id,&name)) return KM_FAILED;
    KmResult result=change_access(item,id,name);
    km_free(name);
    return result;
}
