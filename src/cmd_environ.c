/* SPDX-License-Identifier: MIT */
#include "cmd.h"
#include <string.h>

/* The global environment with -g, else that of the session. Reports it if there is none. */
static KmEnviron *environ_of(KmItem *item) {
    const KmArgs *args=item->command->args; const char *target=km_args_get(args,'t');
    if(km_args_has(args,'g')) return km_server.environ;
    if(item->target.session) return item->target.session->environ;
    if(target) km_item_error(item,"no such session: %s",target); else km_item_error(item,"no current session");
    return NULL;
}
KmResult km_cmd_set_environment(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; const char *name=km_args_string(args,0),*value=km_args_string(args,1);
    if(!*name) { km_item_error(item,"empty variable name"); return KM_FAILED; }
    if(strchr(name,'=')) { km_item_error(item,"variable name contains ="); return KM_FAILED; }
    KmEnviron *environ=environ_of(item); if(!environ) return KM_FAILED;
    bool unset=km_args_has(args,'u'),clear=km_args_has(args,'r');
    if(value && (unset || clear)) { km_item_error(item,"can't specify a value with -%c",unset?'u':'r'); return KM_FAILED; }
    if(unset) km_environ_remove(environ,name);
    else if(clear) km_environ_clear(environ,name);
    else if(!value) { km_item_error(item,"no value specified"); return KM_FAILED; }
    else {
        char *expanded=km_args_has(args,'F')?km_expand_target(item,value):NULL;
        km_environ_set(environ,name,expanded?expanded:value,km_args_has(args,'h'));
        km_free(expanded);
    }
    return KM_DONE;
}

static void print(void *data, const char *name, const char *value, bool hidden) {
    KmItem *item=data; const KmArgs *args=item->command->args;
    if(hidden!=(km_args_has(args,'h')!=0)) return;
    if(!km_args_has(args,'s')) { if(value) km_item_print(item,"%s=%s",name,value); else km_item_print(item,"-%s",name); return; }
    if(!value) { km_item_print(item,"unset %s;",name); return; }
    KmBuf out={0};
    for(;*value;++value) { if(strchr("$`\"\\",*value)) km_buf_add_byte(&out,'\\'); km_buf_add_byte(&out,(uint8_t)*value); }
    km_item_print(item,"%s=\"%s\"; export %s;",name,km_buf_string(&out),name);
    km_buf_free(&out);
}
KmResult km_cmd_show_environment(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; const char *name=km_args_string(args,0),*target=km_args_get(args,'t'),*value; bool hidden;
    if(target && !item->target.session) { km_item_error(item,"no such session: %s",target); return KM_FAILED; }
    const KmEnviron *environ=environ_of(item); if(!environ) return KM_FAILED;
    if(!name) { km_environ_each(environ,print,item); return KM_DONE; }
    if(!km_environ_find(environ,name,&value,&hidden)) { km_item_error(item,"unknown variable: %s",name); return KM_FAILED; }
    print(item,name,value,hidden);
    return KM_DONE;
}
