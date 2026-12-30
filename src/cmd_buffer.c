/* SPDX-License-Identifier: MIT */
#include "cmd.h"
#include "buffers.h"
#include "control.h"
#include "files.h"
#include "utf8.h"
#include "variables.h"
#include <string.h>

/* Paste buffers: set-buffer, delete-buffer, list-buffers, show-buffer, save-buffer, load-buffer, paste-buffer. */

/* -b, or the newest one. */
static KmBuffer *buffer_argument(KmItem *item) {
    const char *name=km_args_get(item->command->args,'b'); KmBuffer *buffer=name?km_buffers_find(name):km_buffers_top();
    if(!buffer && name) km_item_error(item,"unknown buffer: %s",name);
    else if(!buffer) km_item_error(item,"no buffer");
    return buffer;
}
KmResult km_cmd_delete_buffer(KmCommand *command, KmItem *item) {
    KmBuffer *buffer=buffer_argument(item); (void)command;
    if(!buffer) return KM_FAILED;
    km_buffers_remove(buffer);
    return KM_DONE;
}
static KmResult rename_buffer(KmItem *item, const char *name) {
    KmBuffer *buffer=buffer_argument(item); char *error=NULL;
    if(!buffer) return KM_FAILED;
    if(km_buffers_rename(buffer->name,name,&error)) return KM_DONE;
    km_item_error(item,"%s",error); km_free(error);
    return KM_FAILED;
}
KmResult km_cmd_set_buffer(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; const char *name=km_args_get(args,'b'),*text=km_args_string(args,0); KmClient *client=item->target_client;
    if(km_args_has(args,'n')) return rename_buffer(item,km_args_get(args,'n'));
    if(!text) { km_item_error(item,"no data specified"); return KM_FAILED; }
    if(!*text) return KM_DONE;
    const KmBuffer *old=name && km_args_has(args,'a')?km_buffers_find(name):NULL; KmBuf data={0}; char *error=NULL;
    if(old) km_buf_add(&data,old->data,old->size);
    km_buf_add_string(&data,text);
    bool good=km_buffers_set(name,km_buf_data(&data),km_buf_length(&data),&error);
    if(!good) { km_item_error(item,"%s",error); km_free(error); }
    else if(km_args_has(args,'w') && client && client->tty) km_tty_clipboard(client->tty,"",km_buf_data(&data),km_buf_length(&data));
    km_buf_free(&data);
    return good?KM_DONE:KM_FAILED;
}
KmResult km_cmd_list_buffers(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; const char *text=km_args_get(args,'F'),*filter=km_args_get(args,'f'); KmSort sort; KmScope none={0};
    if(!km_sort_args(item,args,&sort)) return KM_FAILED;
    if(!text) text="#{buffer_name}: #{buffer_size} bytes: \"#{buffer_sample}\"";
    KmListing listing={.item=item,.text=text,.filter=filter}; KmList buffers=km_sorted_buffers(&sort);
    for(size_t i=0;i<buffers.count;++i) {
        KmFormat *format=km_item_format(item,&none); km_variables_add_buffer(format,buffers.items[i]); km_listing_print(&listing,format);
    }
    km_list_free(&buffers);
    return KM_DONE;
}

/* ---- Files */
typedef struct { KmItem *item; KmClient *client; char *name,*path; } Load;
static void loaded(void *data, int error, KmBuf *contents) {
    Load *load=data; KmClient *client=load->client; size_t n=km_buf_length(contents); char *why=NULL;
    if(error) km_item_error(load->item,"%s: %s",strerror(error),load->path);
    else if(n && !km_buffers_set(load->name,km_buf_data(contents),n,&why)) { km_item_error(load->item,"%s",why); km_free(why); }
    else if(n && client && client->session && client->tty && !(client->flags&KM_CLIENT_DEAD)) km_tty_clipboard(client->tty,"",km_buf_data(contents),n);
    km_item_continue(load->item);
    km_client_unref(client); km_free(load->name); km_free(load->path); km_free(load);
}
KmResult km_cmd_load_buffer(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; const char *name=km_args_get(args,'b'); KmClient *client=km_args_has(args,'w')?item->target_client:NULL;
    char *path=km_expand_target(item,km_args_string(args,0)); Load *load=km_alloc(sizeof(*load));
    *load=(Load){.item=item,.client=client?km_client_ref(client):NULL,.name=name?km_strdup(name):NULL,.path=km_file_path(item->client,path)};
    km_free(path); km_file_read(item->client,load->path,loaded,load);
    return KM_WAIT;
}
typedef struct { KmItem *item; char *path; } Save;
static void saved(void *data, int error, KmBuf *unused) {
    Save *save=data; (void)unused;
    if(error) km_item_error(save->item,"%s: %s",strerror(error),save->path);
    km_item_continue(save->item); km_free(save->path); km_free(save);
}
static KmResult write_buffer(KmItem *item, const KmBuffer *buffer, const char *path) {
    Save *save=km_alloc(sizeof(*save)); *save=(Save){item,km_file_path(item->client,path)};
    km_file_write(item->client,save->path,km_args_has(item->command->args,'a'),buffer->data,buffer->size,saved,save);
    return KM_WAIT;
}
static const KmBuffer *buffer_to_read(KmItem *item) {
    const char *name=km_args_get(item->command->args,'b'); const KmBuffer *buffer=name?km_buffers_find(name):km_buffers_top();
    if(!buffer && name) km_item_error(item,"no buffer %s",name);
    else if(!buffer) km_item_error(item,"no buffers");
    return buffer;
}
KmResult km_cmd_save_buffer(KmCommand *command, KmItem *item) {
    const KmBuffer *buffer=buffer_to_read(item); if(!buffer) return KM_FAILED;
    char *path=km_expand_target(item,km_args_string(command->args,0)); KmResult result=write_buffer(item,buffer,path);
    km_free(path);
    return result;
}
KmResult km_cmd_show_buffer(KmCommand *command, KmItem *item) {
    const KmBuffer *buffer=buffer_to_read(item); KmClient *client=item->client; (void)command;
    if(!buffer) return KM_FAILED;
    if(!client || (!client->session && !(client->flags&KM_CLIENT_CONTROL))) return write_buffer(item,buffer,"-");
    char *text=km_strndup((const char *)buffer->data,buffer->size),*line=text,*end;
    if(client->flags&KM_CLIENT_CONTROL) km_item_print(item,"%s",text);
    else for(;line;line=end) { end=strchr(line,'\n'); if(end) *end++=0; km_client_view(client,line); }
    km_free(text);
    return KM_DONE;
}

/* ---- paste-buffer */
static void type(KmPane *pane, const void *bytes, size_t n) { if(n) km_stream_write(pane->io,bytes,n); }
/* What could be taken for a control sequence is made visible, unless -S says that the buffer is safe. */
static void type_line(KmPane *pane, const char *line, size_t n, bool raw) {
    if(raw) { type(pane,line,n); return; }
    char *safe=km_utf8_vis(line,n,KM_VIS_SAFE|KM_VIS_NOSLASH); type(pane,safe,strlen(safe)); km_free(safe);
}
KmResult km_cmd_paste_buffer(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmPane *pane=item->target.pane; const char *name=km_args_get(args,'b'),*between=km_args_get(args,'s'); KmBuffer *buffer;
    if(pane->closed || pane->dead) { km_item_error(item,"target pane has exited"); return KM_FAILED; }
    if(!name) buffer=km_buffers_top();
    else if(!(buffer=km_buffers_find(name))) { km_item_error(item,"no buffer %s",name); return KM_FAILED; }
    if(!buffer) return KM_DONE;
    if(!pane->input_off && pane->io) {
        bool bracket=km_args_has(args,'p') && km_pane_shown(pane)->mode&KM_MODE_BRACKETPASTE,raw=km_args_has(args,'S');
        const char *text=(const char *)buffer->data,*end=text+buffer->size,*line;
        if(!between) between=km_args_has(args,'r')?"\n":"\r";
        if(bracket) type(pane,"\033[200~",6);
        for(;(line=memchr(text,'\n',(size_t)(end-text)));text=line+1) { type_line(pane,text,(size_t)(line-text),raw); type(pane,between,strlen(between)); }
        if(text!=end) type_line(pane,text,(size_t)(end-text),raw);
        if(bracket) type(pane,"\033[201~",6);
    }
    if(km_args_has(args,'d')) km_buffers_remove(buffer);
    return KM_DONE;
}
