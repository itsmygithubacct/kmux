/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "editor.h"
#include "queue.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct { uint32_t id,pane; pid_t pid; char *path; KmEditorDone *done; void *data; bool good; } Editor;
static KmList editors; static uint32_t next_editor;

static Editor *find(uint32_t id) {
    for(size_t i=0;i<editors.count;++i) { Editor *e=editors.items[i]; if(e->id==id) return e; }
    return NULL;
}
static void free_editor(Editor *e) {
    unlink(e->path); km_list_remove(&editors,e); if(!editors.count) { km_list_free(&editors); editors=(KmList){0}; }
    km_free(e->path); km_free(e);
}
static bool write_all(int fd, const char *text, size_t left) {
    while(left) { ssize_t n=write(fd,text,left); if(n<=0) return false; text+=n; left-=(size_t)n; }
    return true;
}
/* Whatever is there now, if it is a plain file. The editor may have put a new one in its place. */
static char *read_file(const char *path, size_t *size) {
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NONBLOCK); struct stat info; char *text=NULL; *size=0;
    if(fd<0) return NULL;
    if(!fstat(fd,&info) && S_ISREG(info.st_mode) && info.st_size>0 && (text=malloc((size_t)info.st_size))) {
        while(*size<(size_t)info.st_size) {
            ssize_t n=read(fd,text+*size,(size_t)info.st_size-*size); if(n<=0) break;
            *size+=(size_t)n;
        }
        if(*size<(size_t)info.st_size) { free(text); text=NULL; *size=0; }
    }
    close(fd); return text;
}
static KmResult finish(KmItem *item, void *data) {
    Editor *e=find((uint32_t)(uintptr_t)data); size_t size=0; (void)item;
    if(!e) return KM_DONE;
    char *text=e->done && e->good?read_file(e->path,&size):NULL; KmEditorDone *done=e->done; void *with=e->data;
    free_editor(e);
    if(done) done(with,text,size);
    free(text); return KM_DONE;
}
static void ended(void *data, int status) {
    Editor *e=data; e->good=WIFEXITED(status) && !WEXITSTATUS(status); e->pid=-1;
    km_queue_append_callback(NULL,"editor",finish,(void *)(uintptr_t)e->id);
}
static Editor *in_pane(const KmPane *p) {
    for(size_t i=0;i<editors.count;++i) { Editor *e=editors.items[i]; if(e->pane==p->id && e->pid!=-1) return e; }
    return NULL;
}
void km_editor_exited(const KmPane *p, int status) { Editor *e=in_pane(p); if(e) ended(e,status); }
/* The terminal can close before the exit status is there. */
void km_editor_pane_gone(const KmPane *p) {
    Editor *e=in_pane(p); if(!e) return;
    e->pane=UINT32_MAX; km_server_reaped(e->pid,ended,e);
}
void km_editor_cancel(uint32_t id) { Editor *e=find(id); if(e) { e->done=NULL; e->data=NULL; } }
pid_t km_editor_pid(uint32_t id) { const Editor *e=find(id); return e?e->pid:-1; }
uint32_t km_editor_open(KmClient *c, const void *text, size_t size, KmEditorDone *done, void *data) {
    KmWinlink *place=c && c->session?c->session->current:NULL; char path[]="/tmp/kmux.XXXXXXXX",*error=NULL;
    if(!place || place->window->modal || !size) return 0;
    int fd=mkostemp(path,O_CLOEXEC); if(fd<0) return 0;
    bool written=write_all(fd,text,size); written=!close(fd) && written;
    if(!written) { unlink(path); return 0; }
    const KmWindow *w=place->window; unsigned cols=w->cols*9/10,rows=w->rows*9/10; KmEnviron *none=km_environ_new();
    char *command=km_printf("%s %s",km_options_string(km_server.options,"editor"),path); const char *words[]={command};
    KmPane *p=km_spawn_pane(&(KmSpawn){.session=c->session,.place=place,.command=words,.command_count=1,.cwd="/tmp",.environ=none,.index=-1,
        .floating=true,.over_zoom=true,.modal=true,.x=(int)(w->cols/2-cols/2),.y=(int)(w->rows/2-rows/2),.cols=cols?cols:1,.rows=rows?rows:1,
        .client=c,.asked=c},&error);
    km_free(command); km_free(error); km_environ_free(none);
    if(!p) { unlink(path); return 0; }
    km_options_set_number(p->options,"remain-on-exit",0);
    Editor *e=km_alloc(sizeof(*e));
    *e=(Editor){.id=++next_editor,.pane=p->id,.pid=p->pid,.path=km_strdup(path),.done=done,.data=data}; km_list_add(&editors,e);
    return e->id;
}
