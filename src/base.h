/* SPDX-License-Identifier: MIT */
#ifndef KMUX_BASE_H
#define KMUX_BASE_H
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KM_COUNT(a) (sizeof(a)/sizeof((a)[0]))
#define KM_PRINTF(f,a) __attribute__((format(printf,f,a)))

/* Allocation never returns NULL. A server that cannot allocate cannot keep its
 * sessions consistent, so these log and abort. */
void *km_alloc(size_t size);                       /* zeroed */
void *km_realloc(void *, size_t count, size_t size); /* checks count*size */
char *km_strdup(const char *);
char *km_strndup(const char *, size_t);
char *km_printf(const char *, ...) KM_PRINTF(1,2);
char *km_vprintf(const char *, va_list) KM_PRINTF(1,0);
void km_free(void *);                              /* keeps errno */
_Noreturn void km_fatal(const char *, ...) KM_PRINTF(1,2);

/* A byte queue: append at the end, consume from the start. Zero is a valid empty
 * buffer. data+start is not terminated unless km_buf_string() was called last. */
typedef struct { uint8_t *data; size_t start,end,capacity; } KmBuf;
static inline size_t km_buf_length(const KmBuf *b) { return b->end-b->start; }
static inline uint8_t *km_buf_data(const KmBuf *b) { return b->data?b->data+b->start:NULL; }
uint8_t *km_buf_reserve(KmBuf *, size_t);          /* room for n more bytes at the end */
void km_buf_add(KmBuf *, const void *, size_t);
void km_buf_add_string(KmBuf *, const char *);
void km_buf_add_byte(KmBuf *, uint8_t);
void km_buf_printf(KmBuf *, const char *, ...) KM_PRINTF(2,3);
void km_buf_consume(KmBuf *, size_t);
void km_buf_clear(KmBuf *);                        /* keeps the memory */
void km_buf_free(KmBuf *);
char *km_buf_string(KmBuf *);                      /* terminated view, valid until the next change */
char *km_buf_take(KmBuf *);                        /* terminated, caller frees; empties the buffer */

/* A growing array of owned strings. items[count] is always NULL once used. */
typedef struct { char **items; size_t count,capacity; } KmStrings;
void km_strings_add(KmStrings *, const char *);
void km_strings_take(KmStrings *, char *);         /* takes ownership */
void km_strings_free(KmStrings *);

/* A growing array of pointers it does not own, in order. */
typedef struct { void **items; size_t count,capacity; } KmList;
void km_list_insert(KmList *, size_t at, void *);
static inline void km_list_add(KmList *l, void *item) { km_list_insert(l,l->count,item); }
size_t km_list_index(const KmList *, const void *); /* count if it is not there */
bool km_list_remove(KmList *, const void *);
void km_list_free(KmList *);
static inline void *km_list_last(const KmList *l) { return l->count?l->items[l->count-1]:NULL; }

uint64_t km_now_ms(void);                          /* monotonic */
uint64_t km_work_ms(void);                         /* processor time this process has used */
int64_t km_time(void);                             /* wall clock seconds */

/* Decimal number in [low,high]. Returns false and sets *error to "invalid",
 * "too small" or "too large" (the words tmux prints). */
bool km_number(const char *, int64_t low, int64_t high, int64_t *out, const char **error);

int km_cloexec(int fd);
int km_nonblock(int fd);
int km_block(int fd);

/* Debug log, off until opened. One line per call. */
int km_log_open(const char *name, int level);      /* kmux-NAME-PID.log in the current directory */
int km_log_level(void);
void km_log(const char *, ...) KM_PRINTF(1,2);
#endif
