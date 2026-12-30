/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "base.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int log_fd=-1, log_level;

void *km_alloc(size_t size) {
    void *p=calloc(1,size?size:1);
    if(!p) km_fatal("out of memory (%zu bytes)",size);
    return p;
}
void *km_realloc(void *old, size_t count, size_t size) {
    size_t total;
    if(__builtin_mul_overflow(count,size,&total)) km_fatal("allocation of %zu*%zu bytes overflows",count,size);
    void *p=realloc(old,total?total:1);
    if(!p) km_fatal("out of memory (%zu bytes)",total);
    return p;
}
char *km_strdup(const char *s) { return km_strndup(s,strlen(s)); }
char *km_strndup(const char *s, size_t limit) {
    size_t n=strnlen(s,limit);
    char *copy=km_alloc(n+1);
    memcpy(copy,s,n);
    return copy;
}
char *km_vprintf(const char *format, va_list args) {
    char *out=NULL;
    if(vasprintf(&out,format,args)<0) km_fatal("out of memory");
    return out;
}
char *km_printf(const char *format, ...) {
    va_list args; va_start(args,format);
    char *out=km_vprintf(format,args);
    va_end(args);
    return out;
}
void km_free(void *p) { int saved=errno; free(p); errno=saved; }
void km_fatal(const char *format, ...) {
    /* No allocation here: this may be the report that memory ran out. */
    char text[512]; va_list args; va_start(args,format);
    vsnprintf(text,sizeof(text),format,args);
    va_end(args);
    if(log_fd>=0) dprintf(log_fd,"fatal: %s\n",text);
    dprintf(2,"kmux: %s\n",text);
    abort();
}

uint8_t *km_buf_reserve(KmBuf *b, size_t n) {
    size_t used=b->end-b->start,need;
    if(__builtin_add_overflow(used,n,&need)) km_fatal("buffer too large");
    if(b->capacity-b->end>=n && b->data) return b->data+b->end;
    /* Sliding is only worth it when it frees at least half: otherwise a queue that
     * is drained in small steps would be copied again and again. */
    if(b->start && need<=b->capacity/2) {
        memmove(b->data,b->data+b->start,used);
    } else {
        size_t capacity=b->capacity?b->capacity:256;
        while(capacity<need) if(__builtin_mul_overflow(capacity,(size_t)2,&capacity)) km_fatal("buffer too large");
        uint8_t *data=km_realloc(NULL,capacity,1);
        if(used) memcpy(data,b->data+b->start,used);
        free(b->data);
        b->data=data; b->capacity=capacity;
    }
    b->start=0; b->end=used;
    return b->data+b->end;
}
void km_buf_add(KmBuf *b, const void *data, size_t n) {
    if(!n) return;
    memcpy(km_buf_reserve(b,n),data,n);
    b->end+=n;
}
void km_buf_add_string(KmBuf *b, const char *s) { km_buf_add(b,s,strlen(s)); }
void km_buf_add_byte(KmBuf *b, uint8_t c) { km_buf_add(b,&c,1); }
void km_buf_printf(KmBuf *b, const char *format, ...) {
    va_list args,again; va_start(args,format); va_copy(again,args);
    int n=vsnprintf(NULL,0,format,args);
    va_end(args);
    if(n<0) km_fatal("bad format string");
    vsnprintf((char *)km_buf_reserve(b,(size_t)n+1),(size_t)n+1,format,again);
    va_end(again);
    b->end+=(size_t)n;
}
void km_buf_consume(KmBuf *b, size_t n) {
    b->start+=n<km_buf_length(b)?n:km_buf_length(b);
    if(b->start==b->end) b->start=b->end=0;
}
void km_buf_clear(KmBuf *b) { b->start=b->end=0; }
void km_buf_free(KmBuf *b) { km_free(b->data); *b=(KmBuf){0}; }
char *km_buf_string(KmBuf *b) {
    *km_buf_reserve(b,1)=0;
    return (char *)b->data+b->start;
}
char *km_buf_take(KmBuf *b) {
    size_t n=km_buf_length(b);
    char *out=km_alloc(n+1);
    if(n) memcpy(out,b->data+b->start,n);
    km_buf_free(b);
    return out;
}

void km_strings_take(KmStrings *s, char *item) {
    if(s->count+1>=s->capacity) {
        s->capacity=s->capacity?s->capacity*2:8;
        s->items=km_realloc(s->items,s->capacity,sizeof(*s->items));
    }
    s->items[s->count++]=item; s->items[s->count]=NULL;
}
void km_strings_add(KmStrings *s, const char *item) { km_strings_take(s,km_strdup(item)); }
void km_strings_free(KmStrings *s) {
    for(size_t i=0;i<s->count;++i) km_free(s->items[i]);
    km_free(s->items); *s=(KmStrings){0};
}

void km_list_insert(KmList *l, size_t at, void *item) {
    if(l->count==l->capacity) {
        l->capacity=l->capacity?l->capacity*2:8;
        l->items=km_realloc(l->items,l->capacity,sizeof(*l->items));
    }
    if(at>l->count) at=l->count;
    memmove(l->items+at+1,l->items+at,(l->count-at)*sizeof(*l->items));
    l->items[at]=item; ++l->count;
}
size_t km_list_index(const KmList *l, const void *item) {
    size_t i=0;
    while(i<l->count && l->items[i]!=item) ++i;
    return i;
}
bool km_list_remove(KmList *l, const void *item) {
    size_t at=km_list_index(l,item);
    if(at==l->count) return false;
    --l->count; memmove(l->items+at,l->items+at+1,(l->count-at)*sizeof(*l->items));
    return true;
}
void km_list_free(KmList *l) { km_free(l->items); *l=(KmList){0}; }

uint64_t km_work_ms(void) {
    struct timespec t; clock_gettime(CLOCK_PROCESS_CPUTIME_ID,&t);
    return (uint64_t)t.tv_sec*1000+(uint64_t)t.tv_nsec/1000000;
}
uint64_t km_now_ms(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000+(uint64_t)t.tv_nsec/1000000;
}
int64_t km_time(void) { return (int64_t)time(NULL); }

bool km_number(const char *text, int64_t low, int64_t high, int64_t *out, const char **error) {
    char *end; errno=0;
    long long value=strtoll(text,&end,10);
    const char *problem=NULL;
    if(end==text || *end) problem="invalid";
    else if(value<low || (errno==ERANGE && value<0)) problem="too small";
    else if(value>high || errno==ERANGE) problem="too large";
    errno=0;
    if(error) *error=problem;
    if(problem) return false;
    *out=value; return true;
}

int km_cloexec(int fd) {
    int flags=fcntl(fd,F_GETFD);
    return flags<0?-1:fcntl(fd,F_SETFD,flags|FD_CLOEXEC);
}
int km_nonblock(int fd) {
    int flags=fcntl(fd,F_GETFL);
    return flags<0?-1:fcntl(fd,F_SETFL,flags|O_NONBLOCK);
}
int km_block(int fd) {
    int flags=fcntl(fd,F_GETFL);
    return flags<0?-1:fcntl(fd,F_SETFL,flags&~O_NONBLOCK);
}

int km_log_open(const char *name, int level) {
    if(log_fd>=0) { close(log_fd); log_fd=-1; }
    log_level=level;
    if(level<=0) return 0;
    char path[128];
    snprintf(path,sizeof(path),"kmux-%s-%ld.log",name,(long)getpid());
    log_fd=open(path,O_WRONLY|O_CREAT|O_APPEND|O_CLOEXEC|O_NOFOLLOW,0600);
    return log_fd<0?-1:0;
}
int km_log_level(void) { return log_fd<0?0:log_level; }
void km_log(const char *format, ...) {
    if(log_fd<0) return;
    int saved=errno; KmBuf line={0};
    struct timespec now; clock_gettime(CLOCK_REALTIME,&now);
    km_buf_printf(&line,"%lld.%06ld ",(long long)now.tv_sec,now.tv_nsec/1000);
    va_list args; va_start(args,format);
    char *text=km_vprintf(format,args);
    va_end(args);
    /* Pane output can reach the log. Keep control bytes from reaching a terminal. */
    for(unsigned char *p=(unsigned char *)text;*p;++p)
        if(*p<32 || *p==127) km_buf_printf(&line,"\\%03o",*p); else km_buf_add_byte(&line,*p);
    km_buf_add_byte(&line,'\n');
    ssize_t ignored=write(log_fd,km_buf_data(&line),km_buf_length(&line)); (void)ignored;
    free(text); km_buf_free(&line); errno=saved;
}
