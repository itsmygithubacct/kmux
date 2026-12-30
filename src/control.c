/* SPDX-License-Identifier: MIT */
/* Control mode. So far: commands from standard input and their answers. */
#define _GNU_SOURCE
#include "control.h"
#include "config.h"
#include "queue.h"
#include <string.h>

struct KmControl { KmStream *in; };

void km_control_line(KmClient *c, const char *format, ...) {
    va_list ap; va_start(ap,format); char *text=km_vprintf(format,ap); va_end(ap);
    km_client_output(c,1,text,strlen(text)); km_client_output(c,1,"\n",1); km_free(text);
}
void km_control_notice(KmClient *c, const char *format, ...) {
    va_list ap; va_start(ap,format); char *text=km_vprintf(format,ap); va_end(ap);
    km_control_line(c,"%s",text); km_free(text);
}
static KmResult bad_line(KmItem *i, void *data) { km_item_error(i,"%s",(char *)data); km_free(data); return KM_DONE; }
static void lines(void *data, KmBuf *input) {
    KmClient *c=data;
    for(;;) {
        uint8_t *start=km_buf_data(input),*end=km_buf_length(input)?memchr(start,'\n',km_buf_length(input)):NULL;
        if(!end) return;
        size_t n=(size_t)(end-start); char *line=km_strndup((char *)start,n); km_buf_consume(input,n+1);
        if(!*line) { km_free(line); km_client_exit(c,0,NULL); return; } /* an empty line detaches */
        KmConfigLoad how={.client=c}; KmParseInput parse=km_config_parse_input(&how,NULL); parse.flags|=KM_PARSE_ONE_GROUP; char *error=NULL;
        KmCommandList *list=km_parse_text(line,strlen(line),&parse,&error);
        if(list) { KmOrigin origin={.from_control=true}; km_queue_append(c,list,&origin); km_commands_free(list); }
        else km_queue_append_callback(c,"control",bad_line,error);
        km_free(line);
    }
}
static void closed(void *data, int error) { (void)error; km_client_exit(data,0,NULL); }
void km_control_start(KmClient *c) {
    c->control=km_alloc(sizeof(*c->control));
    if(c->flags&KM_CLIENT_CONTROL_QUIET) km_client_output(c,1,"\033P1000p",7);
}
void km_control_ready(KmClient *c) {
    if(c->control->in || c->in_fd<0) return;
    static const KmStreamCallbacks callbacks={.read=lines,.closed=closed};
    c->control->in=km_stream_new(c->in_fd,-1,&callbacks,c); c->in_fd=-1;
}
void km_control_stop(KmClient *c) { km_stream_free(c->control->in); km_free(c->control); c->control=NULL; }
bool km_control_idle(const KmClient *c) { (void)c; return true; }
void km_control_event(const char *event, KmSession *s, KmWindow *w, KmPane *p, KmClient *c) { (void)event; (void)s; (void)w; (void)p; (void)c; }
void km_control_output(KmClient *c, KmPane *p, const void *bytes, size_t n) { (void)c; (void)p; (void)bytes; (void)n; }
