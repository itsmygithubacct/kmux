/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "cmd.h"
#include <signal.h>
#include <unistd.h>

/* Commands for clients and the server as a whole. */

static const char list_template[]="#{client_name}: #{session_name} [#{client_width}x#{client_height} #{client_termname}] "
    "#{?#{!=:#{client_uid},#{uid}},[user #{?client_user,#{client_user},#{client_uid},}] ,}"
    "#{?client_flags,(,}#{client_flags}#{?client_flags,),}";

static void leave(KmClient *client, const KmArgs *args) {
    const char *command=km_args_get(args,'E');
    if(!command) km_client_detach(client,km_args_has(args,'P'),NULL);
    else if(client->session) km_client_exec(client,command);
}
KmResult km_cmd_detach_client(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmClient *client=item->target_client;
    if(item->client && item->client->flags&KM_CLIENT_READONLY && (km_args_has(args,'s') || km_args_has(args,'a') || item->client!=client)) {
        km_item_error(item,"client is read-only"); return KM_FAILED;
    }
    if(!km_args_has(args,'s') && !km_args_has(args,'a')) { leave(client,args); return KM_STOP; }
    KmSession *session=km_args_has(args,'s')?item->source.session:NULL;
    if(km_args_has(args,'s') && !session) return KM_DONE;
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *other=km_server.clients.items[i];
        if(session?other->session==session:other->session && other!=client) leave(other,args);
    }
    return session?KM_STOP:KM_DONE;
}
KmResult km_cmd_suspend_client(KmCommand *command, KmItem *item) { (void)command; km_client_suspend(item->target_client); return KM_DONE; }

KmResult km_cmd_list_clients(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmSort sort; const KmSession *session=km_args_has(args,'t')?item->target.session:NULL;
    if(!km_sort_args(item,args,&sort)) return KM_FAILED;
    KmListing listing={.item=item,.text=km_args_get(args,'F'),.filter=km_args_get(args,'f')};
    if(!listing.text) listing.text=list_template;
    KmList clients=km_sorted_clients(&sort);
    for(size_t i=0;i<clients.count;++i) {
        KmClient *client=clients.items[i]; KmScope scope={.client=client};
        if(!client->session || (session && client->session!=session)) continue;
        listing.line=i; km_listing_print(&listing,km_listing_format(&listing,&scope));
    }
    km_list_free(&clients);
    return KM_DONE;
}

static void lock(const KmSession *session) {
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *client=km_server.clients.items[i];
        if(client->session && (!session || client->session==session)) km_client_lock(client);
    }
    km_windows_fit();
}
KmResult km_cmd_lock_server(KmCommand *command, KmItem *item) { (void)command; (void)item; lock(NULL); return KM_DONE; }
KmResult km_cmd_lock_session(KmCommand *command, KmItem *item) { (void)command; lock(item->target.session); return KM_DONE; }
KmResult km_cmd_lock_client(KmCommand *command, KmItem *item) { (void)command; km_client_lock(item->target_client); km_windows_fit(); return KM_DONE; }

/* The signal ends the server after the commands that are waiting, and this client gets its own result. */
KmResult km_cmd_kill_server(KmCommand *command, KmItem *item) { (void)command; (void)item; kill(getpid(),SIGTERM); return KM_DONE; }
KmResult km_cmd_start_server(KmCommand *command, KmItem *item) { (void)command; (void)item; return KM_DONE; }
