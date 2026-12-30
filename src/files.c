/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "files.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* One file that a client has open for us. */
typedef struct { int stream; bool reading; KmFilePart part; KmFileDone done; void *data; KmBuf contents; } File;
enum { FIRST_STREAM=3, SIZE_LIMIT=1<<30 };

static void finish(KmClient *c, File *f, int error) {
    km_list_remove(&c->files,f);
    if(f->done) f->done(f->data,error,&f->contents);
    km_buf_free(&f->contents); km_free(f);
}
static File *find(const KmClient *c, int stream) {
    for(size_t i=0;i<c->files.count;++i) if(((File *)c->files.items[i])->stream==stream) return c->files.items[i];
    return NULL;
}
static File *open_file(KmClient *c, const char *path, KmMessageType type, uint32_t flags, KmFileDone done, void *data) {
    static int next=FIRST_STREAM;
    File *f=km_alloc(sizeof(*f));
    *f=(File){.stream=next,.reading=type==KM_MSG_FILE_READ,.done=done,.data=data};
    next=next==INT32_MAX?FIRST_STREAM:next+1;
    km_list_add(&c->files,f);
    km_peer_send(c->peer,type,f->stream,flags,path,strlen(path));
    return f;
}
/* A client that shows a session has given its terminal away, so the server does the work. */
static bool by_client(const KmClient *c) { return c && !c->session && c->peer && !(c->flags&KM_CLIENT_DEAD); }
static bool has_streams(const KmClient *c) { return by_client(c) && !(c->flags&KM_CLIENT_CONTROL); }

static int read_here(const char *path, KmBuf *out) {
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOCTTY),error=0;
    if(fd<0) return errno;
    for(;;) {
        ssize_t n=read(fd,km_buf_reserve(out,65536),65536);
        if(n>0) out->end+=(size_t)n;
        else if(!n || errno!=EINTR) { error=n?errno:0; break; }
        if(km_buf_length(out)>SIZE_LIMIT) { error=EFBIG; break; }
    }
    close(fd);
    return error;
}
static int write_here(const char *path, bool append, const uint8_t *bytes, size_t left) {
    int fd=open(path,O_WRONLY|O_CREAT|O_CLOEXEC|O_NOCTTY|(append?O_APPEND:O_TRUNC),0666),error=0;
    if(fd<0) return errno;
    while(left && !error) {
        ssize_t n=write(fd,bytes,left);
        if(n>0) { bytes+=n; left-=(size_t)n; } else if(n<0 && errno!=EINTR) error=errno;
    }
    if(close(fd) && !error) error=errno;
    return error;
}
void km_file_read(KmClient *c, const char *path, KmFileDone done, void *data) {
    bool standard=!strcmp(path,"-"); KmBuf contents={0};
    if(standard?has_streams(c):by_client(c)) { open_file(c,path,KM_MSG_FILE_READ,0,done,data); return; }
    int error=standard?EBADF:read_here(path,&contents);
    done(data,error,&contents); km_buf_free(&contents);
}
void km_file_read_parts(KmClient *c, const char *path, KmFilePart part, KmFileDone done, void *data) {
    bool standard=!strcmp(path,"-"); KmBuf contents={0};
    if(standard?has_streams(c):by_client(c)) { open_file(c,path,KM_MSG_FILE_READ,0,done,data)->part=part; return; }
    int error=standard?EBADF:read_here(path,&contents);
    if(km_buf_length(&contents) && !part(data,&contents)) error=ECANCELED;
    km_buf_clear(&contents); done(data,error,&contents); km_buf_free(&contents);
}
void km_file_write(KmClient *c, const char *path, bool append, const void *bytes, size_t size, KmFileDone done, void *data) {
    bool standard=!strcmp(path,"-");
    if(standard?has_streams(c):by_client(c)) {
        const File *f=open_file(c,path,KM_MSG_FILE_OPEN,append?O_APPEND:O_TRUNC,done,data);
        if(size) km_peer_send(c->peer,KM_MSG_FILE_WRITE,f->stream,0,bytes,size);
        km_peer_send(c->peer,KM_MSG_FILE_CLOSE,f->stream,0,"",0);
        return;
    }
    int error=standard?EBADF:write_here(path,append,bytes,size);
    if(done) { KmBuf none={0}; done(data,error,&none); }
}
char *km_file_path(KmClient *c, const char *path) {
    const char *home=getenv("HOME");
    if(!strcmp(path,"-") || *path=='/') return km_strdup(path);
    char *full=!strncmp(path,"~/",2)?km_printf("%s%s",home?home:"",path+1):km_strdup(path);
    if(*full=='/') return full;
    char *out=km_printf("%s/%s",km_client_folder(c,NULL),full);
    km_free(full);
    return out;
}
void km_files_received(KmClient *c, const KmMessage *m) {
    File *f=find(c,m->value);
    if(!f) return; /* cancelled */
    if(m->type==KM_MSG_FILE_END) { finish(c,f,(int)m->flags); return; }
    if(!f->reading) return;
    km_buf_add(&f->contents,m->data,m->length);
    bool more=km_buf_length(&f->contents)<=SIZE_LIMIT;
    if(f->part) { more=f->part(f->data,&f->contents); km_buf_clear(&f->contents); }
    if(more) return;
    km_peer_send(c->peer,KM_MSG_FILE_CANCEL,f->stream,0,"",0);
    finish(c,f,f->part?ECANCELED:EFBIG);
}
void km_files_lost(KmClient *c) { while(c->files.count) finish(c,c->files.items[0],EINTR); }
bool km_files_idle(const KmClient *c) { return !c->files.count; }
