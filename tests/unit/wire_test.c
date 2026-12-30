/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "wire.h"
#include "test.h"
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
typedef struct { KmBuf text; unsigned messages,parts; int lost,fd; KmPeer *peer; bool free_now; } Side;
static void got(void *data, KmMessage *m) {
    Side *s=data;
    if(!m) { ++s->lost; km_loop_stop(); return; }
    km_buf_add(&s->text,m->data,m->length); ++s->parts;
    if(m->fd_count) s->fd=m->fds[0];
    if(!m->more) { ++s->messages; }
    if(s->free_now) { km_peer_free(s->peer); km_loop_stop(); }
}
int main(void) {
    alarm(20);
    int fds[2]; CHECK_INT(socketpair(AF_UNIX,SOCK_SEQPACKET,0,fds),0);
    Side a={.fd=-1},b={.fd=-1};
    a.peer=km_peer_new(fds[0],got,&a); b.peer=km_peer_new(fds[1],got,&b);
    /* More than the socket holds, in parts, with order kept. */
    size_t total=40*1000*1000/8; char *big=km_alloc(total);
    for(size_t i=0;i<total;++i) big[i]=(char)('a'+i%23);
    km_peer_send(a.peer,KM_MSG_OUTPUT,1,0,big,total); CHECK(km_peer_pending(a.peer)>0);
    km_peer_send(a.peer,KM_MSG_OUTPUT,1,0,"",0);
    int pipes[2]; CHECK_INT(pipe(pipes),0);
    km_peer_send_fds(a.peer,KM_MSG_HELLO,"x",1,&pipes[0],1); close(pipes[0]);
    while(b.messages<3) if(km_loop_step(2000)<0) break;
    CHECK_INT(b.messages,3); CHECK_INT(km_buf_length(&b.text),total+1);
    CHECK(!memcmp(km_buf_data(&b.text),big,total)); CHECK_INT(b.parts,(total+KM_WIRE_DATA-1)/KM_WIRE_DATA+2);
    CHECK(b.fd>=0); char c=0; CHECK_INT(write(pipes[1],"y",1),1); CHECK_INT(read(b.fd,&c,1),1); CHECK_INT(c,'y');
    /* finish sends everything first. */
    km_buf_clear(&b.text); km_peer_send(a.peer,KM_MSG_OUTPUT,1,0,big,total); km_peer_finish(a.peer);
    km_loop_run(); CHECK_INT(b.lost,1); CHECK_INT(km_buf_length(&b.text),total); km_peer_free(b.peer);
    /* Garbage and wrong lengths end the connection, without a crash. */
    for(int i=0;i<3;++i) {
        CHECK_INT(socketpair(AF_UNIX,SOCK_SEQPACKET,0,fds),0);
        Side s={.fd=-1}; s.peer=km_peer_new(fds[0],got,&s);
        char junk[64]={0}; if(i==1) memcpy(junk,"XUMK",4); /* right magic, wrong length */
        CHECK_INT(write(fds[1],junk,i==2?3:sizeof(junk)),i==2?3:(int)sizeof(junk));
        km_loop_run(); CHECK_INT(s.lost,1); CHECK_INT(s.messages,0); km_peer_free(s.peer); close(fds[1]);
    }
    /* Freeing inside the callback. */
    CHECK_INT(socketpair(AF_UNIX,SOCK_SEQPACKET,0,fds),0);
    Side s={.fd=-1,.free_now=true}; s.peer=km_peer_new(fds[0],got,&s); b.peer=km_peer_new(fds[1],got,&b);
    km_peer_send(b.peer,KM_MSG_RUN,0,0,"1",1); km_peer_send(b.peer,KM_MSG_RUN,0,0,"2",1);
    km_loop_run(); CHECK_INT(s.messages,1); km_peer_free(b.peer);
    char *path,*error; setenv("TMUX_TMPDIR","/tmp",1); path=km_socket_path("x",&error); CHECK(path && !error);
    if(path) { int l=km_socket_listen(path); CHECK(l>=0); int k=km_socket_connect(path); CHECK(k>=0);
        CHECK_INT(km_socket_user(k),getuid()); close(k); close(l); CHECK_INT(km_socket_connect(path),-1); }
    return test_result();
}
