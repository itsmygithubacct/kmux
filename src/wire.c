/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "wire.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

typedef struct { uint32_t magic,type; int32_t value; uint32_t flags; uint16_t length; uint8_t more,fd_count; } Header;
enum { MAGIC=0x4b4d5558 }; /* KMUX */
typedef struct Queued { struct Queued *next; Header header; int fds[KM_WIRE_FDS]; uint8_t data[]; } Queued;
struct KmPeer {
    int fd; KmIo *io; KmPeerCallback callback; void *data;
    Queued *first,**last; size_t pending;
    bool finishing,freed; int busy;
};

static ssize_t send_one(int fd, const Header *h, const int *fds, const void *data, int flags) {
    struct iovec parts[2]={{(void *)(uintptr_t)h,sizeof(*h)},{(void *)(uintptr_t)data,h->length}};
    union { struct cmsghdr align; char bytes[CMSG_SPACE(KM_WIRE_FDS*sizeof(int))]; } control;
    struct msghdr m={.msg_iov=parts,.msg_iovlen=h->length?2:1};
    if(h->fd_count) {
        memset(&control,0,sizeof(control));
        m.msg_control=control.bytes; m.msg_controllen=CMSG_SPACE(h->fd_count*sizeof(int));
        struct cmsghdr *c=CMSG_FIRSTHDR(&m);
        c->cmsg_level=SOL_SOCKET; c->cmsg_type=SCM_RIGHTS; c->cmsg_len=CMSG_LEN(h->fd_count*sizeof(int));
        memcpy(CMSG_DATA(c),fds,h->fd_count*sizeof(int));
    }
    ssize_t n;
    do { n=sendmsg(fd,&m,MSG_NOSIGNAL|flags); } while(n<0 && errno==EINTR);
    return n;
}
static void drop_queue(KmPeer *p) {
    for(Queued *q=p->first,*next;q;q=next) {
        next=q->next;
        for(unsigned i=0;i<q->header.fd_count;++i) close(q->fds[i]);
        km_free(q);
    }
    p->first=NULL; p->last=&p->first; p->pending=0;
}
static void destroy(KmPeer *p) {
    km_io_remove(p->io); p->io=NULL; drop_queue(p);
    if(p->fd>=0) { close(p->fd); p->fd=-1; }
    p->freed=true;
    if(!p->busy) km_free(p);
}
void km_peer_free(KmPeer *p) { if(p && !p->freed) destroy(p); }
/* True while the other side can still take messages. */
static bool flush_queue(KmPeer *p, int flags) {
    while(p->first) {
        Queued *q=p->first;
        if(send_one(p->fd,&q->header,q->fds,q->data,flags)<0) return errno==EAGAIN || errno==EWOULDBLOCK || errno==ENOBUFS;
        p->first=q->next; if(!p->first) p->last=&p->first;
        p->pending-=q->header.length;
        for(unsigned i=0;i<q->header.fd_count;++i) close(q->fds[i]);
        km_free(q);
    }
    return true;
}
/* 1 for a message, 0 if there is none now, -1 if the connection is over. */
static int receive(int fd, KmMessage *m) {
    Header h;
    struct iovec parts[2]={{&h,sizeof(h)},{m->data,KM_WIRE_DATA}};
    union { struct cmsghdr align; char bytes[CMSG_SPACE(8*sizeof(int))]; } control;
    struct msghdr message={.msg_iov=parts,.msg_iovlen=2,.msg_control=control.bytes,.msg_controllen=sizeof(control.bytes)};
    ssize_t n;
    do { n=recvmsg(fd,&message,MSG_DONTWAIT|MSG_CMSG_CLOEXEC); } while(n<0 && errno==EINTR);
    if(n<0) return errno==EAGAIN || errno==EWOULDBLOCK?0:-1;
    unsigned count=0; bool bad=(message.msg_flags&(MSG_TRUNC|MSG_CTRUNC))!=0;
    for(unsigned i=0;i<KM_WIRE_FDS;++i) m->fds[i]=-1;
    for(struct cmsghdr *c=CMSG_FIRSTHDR(&message);c;c=CMSG_NXTHDR(&message,c)) {
        if(c->cmsg_level!=SOL_SOCKET || c->cmsg_type!=SCM_RIGHTS) continue;
        for(size_t i=0;i<(c->cmsg_len-CMSG_LEN(0))/sizeof(int);++i) {
            int got; memcpy(&got,CMSG_DATA(c)+i*sizeof(int),sizeof(got));
            if(count<KM_WIRE_FDS) m->fds[count++]=got; else { close(got); bad=true; }
        }
    }
    if(!bad && n>=(ssize_t)sizeof(h) && h.magic==MAGIC && (size_t)n==sizeof(h)+h.length && h.fd_count==count) {
        m->type=h.type; m->value=h.value; m->flags=h.flags; m->length=h.length; m->more=h.more; m->fd_count=h.fd_count;
        m->data[h.length]=0;
        return 1;
    }
    for(unsigned i=0;i<count;++i) { close(m->fds[i]); m->fds[i]=-1; }
    errno=n?EPROTO:0;
    return -1;
}
static void ready(void *data, int fd, short events) {
    KmPeer *p=data; (void)fd;
    ++p->busy;
    bool alive=!(events&POLLOUT) || flush_queue(p,MSG_DONTWAIT);
    if(p->finishing) { if(!alive || !p->first || events&(POLLHUP|POLLERR)) destroy(p); }
    /* A few at a time, so one client cannot hold up everything else. */
    else for(int i=0;i<32 && !p->freed && !p->finishing;++i) {
        static KmMessage m;
        KmMessage *copy=&m; int rc=alive?receive(p->fd,copy):-1;
        if(!rc) break;
        p->callback(p->data,rc>0?copy:NULL);
        if(rc<0) break;
    }
    --p->busy;
    if(p->freed) { if(!p->busy) km_free(p); }
    else km_io_events(p->io,(short)((p->finishing?0:POLLIN)|(p->first?POLLOUT:0)));
}
KmPeer *km_peer_new(int fd, KmPeerCallback callback, void *data) {
    KmPeer *p=km_alloc(sizeof(*p));
    p->fd=fd; p->callback=callback; p->data=data; p->last=&p->first;
    km_cloexec(fd); km_nonblock(fd);
    p->io=km_io_add(fd,POLLIN,ready,p);
    return p;
}
void km_peer_finish(KmPeer *p) {
    if(!p || p->freed) return;
    if(!p->first) { destroy(p); return; }
    p->finishing=true; km_io_events(p->io,POLLOUT);
}
static void send_part(KmPeer *p, const Header *h, const int *fds, const void *data) {
    if(!p->first) {
        if(send_one(p->fd,h,fds,data,MSG_DONTWAIT)>=0) return;
        if(errno!=EAGAIN && errno!=EWOULDBLOCK && errno!=ENOBUFS) return; /* reading reports the loss */
    }
    Queued *q=km_alloc(sizeof(*q)+h->length);
    q->header=*h; if(h->length) memcpy(q->data,data,h->length);
    for(unsigned i=0;i<h->fd_count;++i) q->fds[i]=fcntl(fds[i],F_DUPFD_CLOEXEC,3);
    *p->last=q; p->last=&q->next; p->pending+=h->length;
    km_io_events(p->io,POLLIN|POLLOUT);
}
void km_peer_send(KmPeer *p, KmMessageType type, int value, uint32_t flags, const void *data, size_t length) {
    if(!p || p->freed || p->finishing) return;
    const uint8_t *bytes=data;
    do {
        size_t n=length<KM_WIRE_DATA?length:KM_WIRE_DATA;
        Header h={MAGIC,type,value,flags,(uint16_t)n,length>n,0};
        send_part(p,&h,NULL,bytes); bytes+=n; length-=n;
    } while(length);
}
void km_peer_send_fds(KmPeer *p, KmMessageType type, const void *data, size_t length, const int *fds, unsigned count) {
    if(!p || p->freed || length>KM_WIRE_DATA || count>KM_WIRE_FDS) return;
    Header h={MAGIC,type,0,0,(uint16_t)length,0,(uint8_t)count};
    send_part(p,&h,fds,data);
}
size_t km_peer_pending(const KmPeer *p) { return p->pending; }
bool km_peer_flush(KmPeer *p) {
    while(p->first) {
        struct pollfd wait={p->fd,POLLOUT,0};
        if(poll(&wait,1,-1)<0 && errno!=EINTR) return false;
        if(!flush_queue(p,MSG_DONTWAIT)) return false;
    }
    return true;
}

char *km_socket_path(const char *label, char **error) {
    const char *base=getenv("TMUX_TMPDIR");
    char resolved[PATH_MAX]; *error=NULL;
    if(!base || !*base || !realpath(base,resolved)) {
        if(!realpath("/tmp",resolved)) { *error=km_strdup("no suitable socket path"); return NULL; }
    }
    char *folder=km_printf("%s/kmux-%ld",resolved,(long)getuid());
    struct stat st;
    if(mkdir(folder,S_IRWXU)<0 && errno!=EEXIST) *error=km_printf("couldn't create directory %s (%s)",folder,strerror(errno));
    else if(lstat(folder,&st)<0) *error=km_printf("couldn't read directory %s (%s)",folder,strerror(errno));
    else if(!S_ISDIR(st.st_mode)) *error=km_printf("%s is not a directory",folder);
    else if(st.st_uid!=getuid() || st.st_mode&S_IRWXO) *error=km_printf("directory %s has unsafe permissions",folder);
    char *path=*error?NULL:km_printf("%s/%s",folder,label);
    km_free(folder); return path;
}
static bool address(struct sockaddr_un *out, const char *path) {
    *out=(struct sockaddr_un){.sun_family=AF_UNIX};
    if(strlen(path)>=sizeof(out->sun_path)) { errno=ENAMETOOLONG; return false; }
    strcpy(out->sun_path,path); return true;
}
int km_socket_connect(const char *path) {
    struct sockaddr_un a; if(!address(&a,path)) return -1;
    int fd=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0); if(fd<0) return -1;
    if(connect(fd,(struct sockaddr *)&a,sizeof(a))<0) {
        int saved=errno; close(fd);
        /* A socket of another kind is some other program, such as tmux. */
        errno=saved; return -1;
    }
    return fd;
}
int km_socket_listen(const char *path) {
    struct sockaddr_un a; if(!address(&a,path)) return -1;
    int fd=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC|SOCK_NONBLOCK,0); if(fd<0) return -1;
    unlink(path);
    mode_t mask=umask(S_IXUSR|S_IRWXG|S_IRWXO);
    int rc=bind(fd,(struct sockaddr *)&a,sizeof(a)),saved=errno;
    umask(mask);
    if(rc<0 || listen(fd,128)<0) { if(rc>=0) saved=errno; close(fd); errno=saved; return -1; }
    return fd;
}
gid_t km_socket_group(int fd) {
    struct ucred peer; socklen_t n=sizeof(peer);
    return getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&peer,&n)<0 || n!=sizeof(peer)?(gid_t)-1:peer.gid;
}
uid_t km_socket_user(int fd) {
    struct ucred peer; socklen_t n=sizeof(peer);
    return getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&peer,&n)<0 || n!=sizeof(peer)?(uid_t)-1:peer.uid;
}
