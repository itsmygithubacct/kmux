/* SPDX-License-Identifier: MIT */
#include "buffers.h"
#include "utf8.h"
#include <string.h>

static KmList buffers;              /* oldest first */
static uint64_t next_order,next_name;
static unsigned limit=50;
static void (*changed)(const char *event, const char *name);

static void tell(const char *event, const char *name) { if(changed) changed(event,name); }
void km_buffers_on_change(void (*callback)(const char *, const char *)) { changed=callback; }
void km_buffers_set_limit(unsigned value) { limit=value; }
size_t km_buffers_count(void) { return buffers.count; }
KmBuffer *km_buffers_at(size_t at) { return at<buffers.count?buffers.items[buffers.count-1-at]:NULL; }
KmBuffer *km_buffers_top(void) {
    for(size_t i=0;i<buffers.count;++i) if(km_buffers_at(i)->automatic) return km_buffers_at(i);
    return NULL;
}
KmBuffer *km_buffers_find(const char *name) {
    if(!name || !*name) return NULL;
    for(size_t i=buffers.count;i;--i) {
        KmBuffer *buffer=buffers.items[i-1];
        if(!strcmp(buffer->name,name)) return buffer;
    }
    return NULL;
}
void km_buffers_remove(KmBuffer *buffer) {
    if(!km_list_remove(&buffers,buffer)) return;
    tell("paste-buffer-deleted",buffer->name);
    km_free(buffer->name); km_free(buffer->data); km_free(buffer);
}
static uint8_t *copy_of(const void *data, size_t size) {
    uint8_t *copy=km_alloc(size); if(size) memcpy(copy,data,size);
    return copy;
}
/* Takes the name. data may belong to the buffer that this one replaces, so it is copied first. */
static void insert(char *name, const void *data, size_t size, bool automatic) {
    KmBuffer *buffer=km_alloc(sizeof(*buffer));
    *buffer=(KmBuffer){.name=name,.data=copy_of(data,size),.size=size,.created=km_time(),.order=next_order++,.automatic=automatic};
    KmBuffer *old=km_buffers_find(name);
    if(old) km_buffers_remove(old);
    km_list_add(&buffers,buffer);
    tell("paste-buffer-changed",buffer->name);
}
void km_buffers_add(const char *prefix, const void *data, size_t size) {
    if(!size) return;
    uint8_t *copy=copy_of(data,size); /* it may be in a buffer that has to go */
    size_t automatic=0;
    for(size_t i=0;i<buffers.count;++i) automatic+=((KmBuffer *)buffers.items[i])->automatic;
    for(size_t i=0;i<buffers.count && automatic>=limit;) {
        KmBuffer *buffer=buffers.items[i];
        if(buffer->automatic) { km_buffers_remove(buffer); --automatic; } else ++i;
    }
    char *name=NULL;
    do { km_free(name); name=km_printf("%s%llu",prefix?prefix:"buffer",(unsigned long long)next_name++); } while(km_buffers_find(name));
    insert(name,copy,size,true);
    km_free(copy);
}
static char *clean(const char *name, char **error) {
    if(km_utf8_valid(name)) return km_utf8_sanitise(name);
    *error=km_printf("invalid buffer name: %s",name);
    return NULL;
}
bool km_buffers_set(const char *name, const void *data, size_t size, char **error) {
    *error=NULL;
    if(!size) return true;
    if(!name) { km_buffers_add(NULL,data,size); return true; }
    if(!*name) { *error=km_strdup("empty buffer name"); return false; }
    char *own=clean(name,error);
    if(!own) return false;
    insert(own,data,size,false);
    return true;
}
void km_buffers_replace(KmBuffer *buffer, const void *data, size_t size) {
    uint8_t *copy=copy_of(data,size);
    km_free(buffer->data); buffer->data=copy; buffer->size=size;
    tell("paste-buffer-changed",buffer->name);
}
bool km_buffers_rename(const char *from, const char *to, char **error) {
    *error=NULL;
    if(!from || !*from) { *error=km_strdup("no buffer"); return false; }
    if(!to || !*to) { *error=km_strdup("new name is empty"); return false; }
    char *name=clean(to,error);
    if(!name) return false;
    KmBuffer *buffer=km_buffers_find(from),*other=km_buffers_find(name);
    if(!buffer) { *error=km_printf("no buffer %s",from); km_free(name); return false; }
    if(buffer==other) { km_free(name); return true; }
    if(other) km_buffers_remove(other);
    char *old=buffer->name;
    buffer->name=name; buffer->automatic=false;
    tell("paste-buffer-deleted",old); tell("paste-buffer-changed",name);
    km_free(old);
    return true;
}
char *km_buffers_sample(const KmBuffer *buffer) {
    enum { WIDTH=200 };
    KmBuf out={0}; size_t length=buffer->size<WIDTH?buffer->size:WIDTH;
    /* A string ends at a zero byte, so do each piece between them. */
    for(size_t at=0;at<length;) {
        const uint8_t *zero=memchr(buffer->data+at,0,length-at);
        size_t end=zero?(size_t)(zero-buffer->data):length;
        char *part=km_strndup((const char *)buffer->data+at,end-at),*text=km_utf8_sanitise(part);
        km_buf_add_string(&out,text); km_free(text); km_free(part);
        /* As in C, a digit after it must not change its meaning. */
        if(zero) km_buf_add_string(&out,end+1<length && buffer->data[end+1]>='0' && buffer->data[end+1]<='7'?"\\000":"\\0");
        at=end+1;
    }
    size_t used=km_buf_length(&out);
    if(buffer->size>WIDTH || used>WIDTH) {
        if(used>WIDTH) out.end=out.start+WIDTH;
        km_buf_add_string(&out,"...");
    }
    return km_buf_take(&out);
}
