/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "variables.h"
#include "jobs.h"
#include <string.h>

/* The programs in #(...). A format never waits: it gets the last line the program printed so far, and the
 * client's status line is drawn again when there is more. Each program runs at most once a second. */
typedef struct {
    uint32_t client;             /* its number, 0 for none; the client may be gone */
    uint32_t pane,window;        /* number+1, so that each window in the status line has its own */
    char *command,*expanded,*output; KmJob *job; int64_t started; bool printed,status;
} Entry;
static KmList entries;
enum { KEEP_SECONDS=3600 };

static void redraw(const Entry *entry) {
    if(!entry->status) return;
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *client=km_server.clients.items[i];
        if(client->id==entry->client && client->session) km_client_redraw_status(client);
    }
}
static void set_output(Entry *entry, const char *text, size_t length) { km_free(entry->output); entry->output=km_strndup(text,length); }
static void on_output(void *data, KmBuf *input) {
    Entry *entry=data; const uint8_t *start=km_buf_data(input),*newline=memrchr(start,'\n',km_buf_length(input));
    if(!newline) return;
    const uint8_t *before=memrchr(start,'\n',(size_t)(newline-start)); const uint8_t *line=before?before+1:start;
    set_output(entry,(const char *)line,(size_t)(newline-line)-(newline>line && newline[-1]=='\r'));
    km_buf_consume(input,(size_t)(newline+1-start));
    entry->printed=true;
    if(entry->status && entry->started!=km_time()) { redraw(entry); entry->started=km_time(); }
}
static void on_done(void *data, KmBuf *rest, int status) {
    Entry *entry=data; (void)status;
    entry->job=NULL;
    if(km_buf_length(rest) || !entry->printed) set_output(entry,(const char *)(km_buf_length(rest)?km_buf_data(rest):(uint8_t *)""),km_buf_length(rest));
    redraw(entry); entry->status=false;
}
static bool has_client(uint32_t id) {
    for(size_t i=0;i<km_server.clients.count;++i) if(((const KmClient *)km_server.clients.items[i])->id==id) return true;
    return false;
}
static void tidy(int64_t now) {
    static int64_t last;
    if(now-last<60) return;
    last=now;
    for(size_t i=entries.count;i;--i) {
        Entry *entry=entries.items[i-1];
        if(now-entry->started<=KEEP_SECONDS && (entry->job || !entry->client || has_client(entry->client))) continue;
        km_list_remove(&entries,entry); km_job_free(entry->job);
        km_free(entry->command); km_free(entry->expanded); km_free(entry->output); km_free(entry);
    }
}
char *km_format_job(const KmScope *scope, const KmFormatJob *what) {
    static const KmJobCallbacks callbacks={.output=on_output,.done=on_done};
    int64_t time=km_time(); Entry *entry=NULL;
    Entry key={.client=what->client?what->client->id:0,.pane=what->kind=='P' && scope->pane?scope->pane->id+1:0,
               .window=what->kind=='W' && scope->winlink?scope->winlink->window->id+1:0};
    tidy(time);
    for(size_t i=0;i<entries.count && !entry;++i) {
        Entry *other=entries.items[i];
        if(other->client==key.client && other->pane==key.pane && other->window==key.window && !strcmp(other->command,what->command)) entry=other;
    }
    if(!entry) {
        entry=km_alloc(sizeof(*entry)); *entry=key; entry->command=km_strdup(what->command);
        km_list_add(&entries,entry);
    }
    bool now=what->now;
    if(!entry->expanded || strcmp(entry->expanded,what->expanded)) {
        km_free(entry->expanded); entry->expanded=km_strdup(what->expanded); now=true;
    }
    if(now) { km_job_free(entry->job); entry->job=NULL; }
    if(now || (!entry->job && entry->started!=time)) {
        entry->job=km_job_run(what->expanded,NULL,NULL,km_client_folder(what->client,NULL),KM_JOB_NO_WAIT,&callbacks,entry);
        if(!entry->job) { km_free(entry->output); entry->output=km_printf("<'%s' didn't start>",what->command); }
        entry->started=time; entry->printed=false;
    } else if(entry->job && time-entry->started>1 && !entry->output) entry->output=km_printf("<'%s' not ready>",what->command);
    if(what->status) entry->status=true;
    return km_strdup(entry->output?entry->output:"");
}
