/* SPDX-License-Identifier: MIT */
#include "cmd.h"
#include "copy.h"

/* copy-mode. What a key or the mouse does in the mode is in copy_commands.c. */
KmResult km_cmd_copy_mode(KmCommand *command, KmItem *item) {
    KmArgs *args=command->args; KmPane *pane=item->target.pane; KmClient *client=item->client;
    if(km_args_has(args,'q')) { /* a mode that was opened with -k takes the pane with it */
        for(uint32_t id=pane->id;(pane=km_pane_by_id(id)) && pane->mode;) km_mode_close(pane);
        return KM_DONE;
    }
    if(km_args_has(args,'M')) {
        KmScope at; if(!item->mouse.valid || !km_target_from_mouse(&item->mouse,true,&at) || !client || client->session!=at.session) return KM_DONE;
        pane=at.pane;
    }
    KmScope source=km_scope(NULL,NULL,NULL,km_args_has(args,'s')?item->source.pane:pane);
    uint32_t id=pane->id; bool opened=km_mode_open(pane,&km_copy_mode,item,&source,args);
    km_copy_line_numbers(pane,!km_key_is_mouse(item->key));
    if(opened && km_args_has(args,'M')) km_copy_start_drag(client,&item->mouse);
    if(km_args_has(args,'u')) km_copy_page_up(pane,false);
    if(km_args_has(args,'d')) km_copy_page_down(pane,false,km_args_has(args,'e'));
    /* At the end of the history -e has left the mode, and with -k the pane has gone. */
    if(km_args_has(args,'S') && client && km_pane_by_id(id)==pane) km_copy_scroll_to_mouse(pane,client,&item->mouse,km_args_has(args,'e'));
    return KM_DONE;
}
