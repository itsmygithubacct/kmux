/* SPDX-License-Identifier: MIT */
#ifndef KMUX_STREAM_H
#define KMUX_STREAM_H
#include "loop.h"

/* Buffered reading and writing on a non-blocking descriptor: a pane's PTY, a job's
 * pipe or a client's terminal. Owns the descriptors. in and out may be the same. */
typedef struct KmStream KmStream;
typedef struct {
    void (*read)(void *data, KmBuf *input); /* new bytes at the end; consume what was used */
    void (*drained)(void *data);            /* all queued output has been written; may be NULL */
    void (*closed)(void *data, int error);  /* once, after all input: 0 for end of file or PTY hangup, else errno */
} KmStreamCallbacks;
KmStream *km_stream_new(int in, int out, const KmStreamCallbacks *, void *data);
void km_stream_free(KmStream *);            /* closes; allowed inside its own callbacks */
void km_stream_write(KmStream *, const void *, size_t);
size_t km_stream_pending(const KmStream *); /* bytes not yet written */
uint64_t km_stream_written(const KmStream *);
bool km_stream_flush(KmStream *, unsigned most_ms); /* waits; false if not all was written in time */
void km_stream_discard(KmStream *);         /* forget queued output */
void km_stream_pause(KmStream *, bool);     /* stop reading, for back pressure */
void km_stream_drain(KmStream *);           /* read what is there now, without waiting */
bool km_stream_closed(const KmStream *);
int km_stream_fd(const KmStream *);         /* the input side, -1 after it closed */
#endif
