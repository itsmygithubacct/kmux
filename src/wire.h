/* SPDX-License-Identifier: MIT */
#ifndef KMUX_WIRE_H
#define KMUX_WIRE_H
#include "loop.h"
#include <sys/types.h>

/* Messages between a kmux command and the server, over a local socket that keeps message
 * boundaries. Both sides are the same user, and the server checks that. A message can carry
 * descriptors: this is how the server gets the client's terminal. */
enum { KM_WIRE_VERSION=1, KM_WIRE_DATA=16384, KM_WIRE_FDS=2 };
typedef enum {
    /* Client to server, in this order. Long texts are sent in parts, all but the last with more set. */
    KM_MSG_HELLO=1,   /* KmHello, with stdin and stdout */
    KM_MSG_TERM, KM_MSG_TTYNAME, KM_MSG_CWD, KM_MSG_FEATURES, KM_MSG_ENVIRON, KM_MSG_TERMINFO,
    KM_MSG_ARGUMENT,  /* one for each word of the command */
    KM_MSG_RUN,       /* everything has been sent */
    /* Client to server, later. */
    KM_MSG_RESIZE, KM_MSG_WAKEUP, KM_MSG_UNLOCK,
    KM_MSG_FILE_DATA, KM_MSG_FILE_END,   /* value: stream; END has errno in flags, 0 if fine */
    KM_MSG_LEAVING,   /* the client was told to stop. value and text as in EXIT, which is the answer */
    /* Server to client. */
    KM_MSG_ATTACHED=100, /* the server now uses the terminal */
    KM_MSG_OUTPUT,       /* value: 1 or 2, for stdout or stderr */
    KM_MSG_EXIT,         /* value: exit status; text: the reason to print, such as "detached (from session 0)" */
    KM_MSG_SUSPEND, KM_MSG_LOCK, KM_MSG_EXEC, /* text: the command; EXEC has the shell first */
    KM_MSG_HANGUP,       /* detach-client -P: also stop the parent process */
    /* Files are opened by the client, so that they are the user's and "-" works. value is a stream
     * number the server picks. */
    KM_MSG_FILE_READ,    /* text: path, "-" for stdin. Answered by FILE_DATA and one FILE_END */
    KM_MSG_FILE_CANCEL,  /* stop reading; no answer */
    KM_MSG_FILE_OPEN,    /* for writing. text: path, "-" for stdout; flags: O_APPEND or O_TRUNC */
    KM_MSG_FILE_WRITE,   /* data */
    KM_MSG_FILE_CLOSE,   /* answered by one FILE_END, with the first error in flags */
} KmMessageType;
typedef struct {
    uint32_t version,flags; int32_t pid; uint16_t cols,rows,xpixel,ypixel; uint32_t utf8;
} KmHello;
typedef struct {
    uint32_t type; int32_t value; uint32_t flags; uint16_t length; uint8_t more,fd_count;
    int fds[KM_WIRE_FDS];     /* not sent as numbers; -1 when absent */
    uint8_t data[KM_WIRE_DATA+1]; /* always followed by a zero, which is not sent */
} KmMessage;

typedef struct KmPeer KmPeer;
/* The message's descriptors belong to the callback. NULL means that the other side is gone. */
typedef void (*KmPeerCallback)(void *data, KmMessage *);
KmPeer *km_peer_new(int fd, KmPeerCallback, void *data);
void km_peer_free(KmPeer *);         /* closes at once; allowed inside the callback */
void km_peer_finish(KmPeer *);       /* sends what is queued, then closes and frees */
/* Queues if the socket is full. fds are duplicated by the kernel; the caller keeps its own. */
void km_peer_send(KmPeer *, KmMessageType, int value, uint32_t flags, const void *, size_t);
void km_peer_send_fds(KmPeer *, KmMessageType, const void *, size_t, const int *fds, unsigned count);
size_t km_peer_pending(const KmPeer *);
bool km_peer_flush(KmPeer *);        /* waits until everything is sent; for the client process */

/* Folder TMPDIR/kmux-UID, made if needed and checked: ours, no access for others. NULL and
 * *error if it is not safe. label is "default" or the value of -L. */
char *km_socket_path(const char *label, char **error);
int km_socket_connect(const char *path); /* -1 with errno */
int km_socket_listen(const char *path);
uid_t km_socket_user(int fd);            /* (uid_t)-1 if unknown */
gid_t km_socket_group(int fd);
#endif
