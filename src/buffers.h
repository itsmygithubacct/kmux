/* SPDX-License-Identifier: MIT */
#ifndef KMUX_BUFFERS_H
#define KMUX_BUFFERS_H
#include "base.h"

/* Paste buffers. One made without a name gets the next bufferN and is automatic: only those count
 * against buffer-limit, and only the newest of those is pasted by default. */
typedef struct KmBuffer {
    char *name; uint8_t *data; size_t size; /* data is not terminated */
    int64_t created; uint64_t order; bool automatic;
} KmBuffer;
size_t km_buffers_count(void);
KmBuffer *km_buffers_at(size_t);            /* newest first */
KmBuffer *km_buffers_top(void);             /* the newest automatic one, or NULL */
KmBuffer *km_buffers_find(const char *name);
/* Copies data. Nothing happens if size is 0. name NULL makes an automatic buffer. */
bool km_buffers_set(const char *name, const void *data, size_t size, char **error);
void km_buffers_add(const char *prefix /* NULL: "buffer" */, const void *data, size_t size);
void km_buffers_replace(KmBuffer *, const void *data, size_t size); /* keeps its age */
bool km_buffers_rename(const char *from, const char *to, char **error);
void km_buffers_remove(KmBuffer *);
char *km_buffers_sample(const KmBuffer *);  /* the start of it, on one line */
void km_buffers_set_limit(unsigned);        /* buffer-limit */
/* Called after a change with "paste-buffer-changed" or "paste-buffer-deleted". */
void km_buffers_on_change(void (*)(const char *event, const char *name));
#endif
