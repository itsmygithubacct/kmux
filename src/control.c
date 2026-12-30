/* SPDX-License-Identifier: ISC */
/* Control mode, following control.c and control-notify.c of tmux 3.8a.
 *
 * Copyright (c) 2012 Nicholas Marriott <nicholas.marriott@gmail.com>
 * Copyright (c) 2012 George Nachman <tmux@georgester.com>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF MIND, USE, DATA OR PROFITS, WHETHER
 * IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING
 * OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */
#define _GNU_SOURCE
#include "control.h"
#include "config.h"
#include "monitor.h"
#include "queue.h"
#include <string.h>
#include <unistd.h>

/* Output of panes and lines wait in one list, so that a line comes after the output that was there
 * before it. Panes with output take turns; the text is only made when there is space for it. */
enum { LOW=512, HIGH=8192, WRITE_LEAST=32, OLDEST_MS=300000, MOST_REPLIES=64*1024*1024 };

typedef struct KmControl KmControl;
typedef struct Block {
    struct Block *before,*after; /* in the list of all */
    struct ControlPane *of; size_t size; /* output, or else a line */
    char *line; uint64_t time;
} Block;
typedef struct ControlPane {
    uint32_t id; bool off,paused; KmBuf output; KmList blocks; size_t next; /* blocks from next on wait */
} ControlPane;
typedef struct { uint32_t window; unsigned cols,rows; } Size;
struct KmControl {
    KmStream *in,*out;           /* the same for -CC */
    KmList panes,waiting,sizes; Block *first,*last;
    size_t reply_bytes; unsigned depth; KmStrings held; /* open answers, and what waits for their end */
    bool ending,dropping; KmMonitor *monitor;
};

/* The list. */
static Block *append(KmControl *q) {
    Block *b=km_alloc(sizeof(*b)); b->before=q->last; b->time=km_now_ms();
    if(q->last) q->last->after=b; else q->first=b;
    q->last=b; return b;
}
static void drop(KmControl *q, Block *b) {
    if(b->before) b->before->after=b->after; else q->first=b->after;
    if(b->after) b->after->before=b->before; else q->last=b->before;
    if(b->line) q->reply_bytes-=strlen(b->line)+1;
    km_free(b->line); km_free(b);
}
static bool has_output(const ControlPane *w) { return w->next<w->blocks.count; }
static Block *first_block(const ControlPane *w) { return w->blocks.items[w->next]; }
static void took_block(KmControl *q, ControlPane *w) {
    drop(q,first_block(w));
    if(++w->next==w->blocks.count) w->next=w->blocks.count=0;
    else if(w->next==1024) {
        w->blocks.count-=w->next; memmove(w->blocks.items,w->blocks.items+w->next,w->blocks.count*sizeof(*w->blocks.items)); w->next=0;
    }
}
static void discard_output(KmControl *q, ControlPane *w) {
    while(has_output(w)) took_block(q,w);
    km_buf_clear(&w->output);
}
static ControlPane *find(const KmControl *q, const KmPane *p) {
    for(size_t i=0;i<q->panes.count;++i) { ControlPane *w=q->panes.items[i]; if(w->id==p->id) return w; }
    return NULL;
}
static ControlPane *find_or_add(KmControl *q, const KmPane *p) {
    ControlPane *w=find(q,p); if(w) return w;
    w=km_alloc(sizeof(*w)); w->id=p->id; km_list_add(&q->panes,w); return w;
}
static void discard_all_output(KmControl *q) { for(size_t i=0;i<q->panes.count;++i) discard_output(q,q->panes.items[i]); }
static void too_far_behind(KmClient *c) { km_client_exit(c,c->exit_status,"too far behind"); }

/* Lines. */
static void send_line(KmControl *q, const char *line) { km_stream_write(q->out,line,strlen(line)); km_stream_write(q->out,"\n",1); }
static void add_line(KmClient *c, char *line) {
    KmControl *q=c->control; size_t size=strlen(line)+1;
    if(!q->dropping && km_stream_pending(q->out)+q->reply_bytes+size>=MOST_REPLIES) { q->dropping=true; too_far_behind(c); }
    if(q->dropping) { km_free(line); return; }
    if(!q->first) { send_line(q,line); km_free(line); return; }
    Block *b=append(q); b->line=line; q->reply_bytes+=size;
}
static void send_lines(KmControl *q) { while(q->first && q->first->line) { send_line(q,q->first->line); drop(q,q->first); } }
void km_control_line(KmClient *c, const char *format, ...) {
    if(!c->control) return;
    va_list ap; va_start(ap,format); add_line(c,km_vprintf(format,ap)); va_end(ap);
}
void km_control_guard(KmClient *c, const char *word, int64_t time, uint64_t number, bool from_control) {
    KmControl *q=c->control; if(!q) return;
    bool begin=!strcmp(word,"begin"); if(begin) ++q->depth;
    add_line(c,km_printf("%%%s %lld %llu %d",word,(long long)time,(unsigned long long)number,from_control));
    if(begin || !q->depth || --q->depth) return;
    KmStrings held=q->held; q->held=(KmStrings){0};
    for(size_t i=0;i<held.count;++i) add_line(c,km_strdup(held.items[i]));
    km_strings_free(&held);
}
void km_control_notice(KmClient *c, const char *format, ...) {
    KmControl *q=c->control; if(!q || c->flags&KM_CLIENT_EXITING) return;
    va_list ap; va_start(ap,format); char *line=km_vprintf(format,ap); va_end(ap);
    if(q->depth) km_strings_take(&q->held,line); else add_line(c,line);
}

/* Output of panes. */
static bool ignores_output(const KmClient *c) { return c->flags&(KM_CLIENT_NO_OUTPUT|KM_CLIENT_DEAD|KM_CLIENT_SUSPENDED|KM_CLIENT_EXITING); }
/* True if this pane was too late, and is paused now or its client is told to leave. */
static bool too_old(KmClient *c, ControlPane *w) {
    if(!has_output(w)) return false;
    uint64_t now=km_now_ms(),then=first_block(w)->time; if(then>=now) return false;
    if(c->flags&KM_CLIENT_PAUSE_AFTER) {
        if(now-then<(uint64_t)c->pause_after*1000) return false;
        w->paused=true; discard_output(c->control,w); km_control_notice(c,"%%pause %%%u",w->id); return true;
    }
    if(now-then<OLDEST_MS) return false;
    too_far_behind(c); return true;
}
void km_control_output(KmClient *c, KmPane *p, const void *bytes, size_t n) {
    KmControl *q=c->control;
    if(!n || ignores_output(c) || !km_window_place_in(p->window,c->session)) return;
    ControlPane *w=find_or_add(q,p); if(w->off || w->paused || too_old(c,w)) return;
    Block *b=append(q); b->of=w; b->size=n; km_list_add(&w->blocks,b); km_buf_add(&w->output,bytes,n);
    if(km_list_index(&q->waiting,w)==q->waiting.count) km_list_add(&q->waiting,w);
}
static void escape(KmBuf *out, const uint8_t *bytes, size_t n) {
    for(size_t i=0,start;i<n;) {
        for(start=i;i<n && bytes[i]>=' ' && bytes[i]!='\\';++i) {}
        km_buf_add(out,bytes+start,i-start);
        if(i<n) { uint8_t b=bytes[i++]; char text[4]={'\\',(char)('0'+(b>>6)),(char)('0'+(b>>3&7)),(char)('0'+(b&7))}; km_buf_add(out,text,4); }
    }
}
static void end_text(KmControl *q, KmBuf *text) {
    if(!km_buf_length(text)) return;
    km_buf_add_byte(text,'\n'); km_stream_write(q->out,km_buf_data(text),km_buf_length(text)); km_buf_clear(text);
}
/* Writes up to limit bytes of a pane. True if it has more. */
static bool write_pane(KmClient *c, ControlPane *w, size_t limit) {
    KmControl *q=c->control; KmPane *p=km_pane_by_id(w->id); KmBuf text={0};
    /* What a program wrote before it ended is still sent; tmux loses it. */
    if(!c->session || (p && !km_window_place_in(p->window,c->session))) { discard_output(q,w); send_lines(q); return false; }
    while(limit && has_output(w) && !too_old(c,w)) {
        Block *b=first_block(w); uint64_t now=km_now_ms(); size_t n=b->size<limit?b->size:limit;
        if(!km_buf_length(&text)) {
            char *start=c->flags&KM_CLIENT_PAUSE_AFTER?
                km_printf("%%extended-output %%%u %llu : ",w->id,(unsigned long long)(b->time<now?now-b->time:0)):km_printf("%%output %%%u ",w->id);
            km_buf_add_string(&text,start); km_free(start);
        }
        escape(&text,km_buf_data(&w->output),n); km_buf_consume(&w->output,n); limit-=n; b->size-=n;
        if(!b->size) { took_block(q,w); if(q->first && q->first->line) { end_text(q,&text); send_lines(q); } }
    }
    end_text(q,&text); km_buf_free(&text); return has_output(w);
}
static void write_waiting(KmClient *c) {
    KmControl *q=c->control; send_lines(q);
    while(q->waiting.count && km_stream_pending(q->out)<HIGH) {
        size_t limit=(HIGH-km_stream_pending(q->out))/q->waiting.count/3; /* a byte can become \ooo */
        if(limit<WRITE_LEAST) limit=WRITE_LEAST;
        for(size_t i=0;i<q->waiting.count && km_stream_pending(q->out)<HIGH;) {
            ControlPane *w=q->waiting.items[i];
            if(write_pane(c,w,limit)) ++i; else km_list_remove(&q->waiting,w);
        }
    }
}
/* False if this client is why the pane should wait: it is behind, or does not want the pane. */
static bool keeps_up(const KmClient *c, const KmPane *p) {
    if(c->flags&KM_CLIENT_NO_OUTPUT) return true;
    const ControlPane *w=find(c->control,p); if(!w || w->paused) return true;
    return !w->off && km_stream_pending(c->control->out)<LOW;
}
/* Programs wait if all who look are control clients that cannot take more. */
static void hold_back_panes(void) {
    static bool held; bool any=false;
    for(size_t i=0;i<km_server.clients.count;++i) any=any || ((KmClient *)km_server.clients.items[i])->control;
    if(!any && !held) return;
    held=false;
    for(size_t i=0;i<km_server.windows.count;++i) {
        KmWindow *w=km_server.windows.items[i];
        for(size_t j=0;j<w->panes.count;++j) {
            KmPane *p=w->panes.items[j]; bool attached=false,wanted=false; if(!p->io) continue;
            for(size_t k=0;k<km_server.clients.count;++k) {
                const KmClient *c=km_server.clients.items[k]; if(!c->session) continue;
                attached=true; wanted=wanted || !c->control || keeps_up(c,p);
            }
            km_stream_pause(p->io,attached && !wanted); held=held || (attached && !wanted);
        }
    }
}
void km_control_before_sleep(void) {
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i]; if(!c->control) continue;
        if(c->control->ending) km_client_exit(c,c->exit_status,NULL);
        if(km_stream_pending(c->control->out)<LOW) write_waiting(c);
    }
    hold_back_panes();
}
void km_control_set_pane(KmClient *c, KmPane *p, KmControlPane state) {
    KmControl *q=c->control; if(!q) return;
    ControlPane *w=state==KM_CONTROL_OFF || state==KM_CONTROL_PAUSE?find_or_add(q,p):find(q,p); if(!w) return;
    switch(state) {
    case KM_CONTROL_ON: w->off=false; break;
    case KM_CONTROL_OFF: discard_output(q,w); w->off=true; break;
    case KM_CONTROL_CONTINUE: if(w->paused) { w->paused=false; km_control_notice(c,"%%continue %%%u",p->id); } break;
    case KM_CONTROL_PAUSE: if(!w->paused) { w->paused=true; discard_output(q,w); km_control_notice(c,"%%pause %%%u",p->id); } break;
    }
}
void km_control_forget_output(KmPane *p) {
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i]; ControlPane *w=c->control?find(c->control,p):NULL; if(w) discard_output(c->control,w);
    }
}
void km_control_forget_panes(KmClient *c) {
    KmControl *q=c->control; if(!q) return;
    discard_all_output(q);
    for(size_t i=0;i<q->panes.count;++i) { ControlPane *w=q->panes.items[i]; km_buf_free(&w->output); km_list_free(&w->blocks); km_free(w); }
    km_list_free(&q->panes); km_list_free(&q->waiting);
}

/* Sizes per window. */
static Size *size_of(const KmClient *c, uint32_t window) {
    if(c->control) for(size_t i=0;i<c->control->sizes.count;++i) { Size *s=c->control->sizes.items[i]; if(s->window==window) return s; }
    return NULL;
}
void km_control_set_size(KmClient *c, uint32_t window, unsigned cols, unsigned rows) {
    Size *s=size_of(c,window); if(!c->control) return;
    if(!s) { s=km_alloc(sizeof(*s)); s->window=window; km_list_add(&c->control->sizes,s); }
    s->cols=cols; s->rows=rows; c->window_sizes=true;
}
void km_control_unset_size(KmClient *c, uint32_t window) {
    Size *s=size_of(c,window); if(s) { km_list_remove(&c->control->sizes,s); km_free(s); }
}
bool km_control_size(const KmClient *c, uint32_t window, unsigned *cols, unsigned *rows) {
    const Size *s=size_of(c,window); if(!s) return false;
    *cols=s->cols; *rows=s->rows; return true;
}

/* Subscriptions. */
static void subscription(void *data, const KmMonitorChange *m) {
    KmClient *c=data; char *where=km_strdup("- - -");
    if(m->place) {
        km_free(where); char *pane=m->pane?km_printf("%%%u",m->pane->id):km_strdup("-");
        where=km_printf("@%u %d %s",m->place->window->id,m->place->index,pane); km_free(pane);
    }
    km_control_notice(c,"%%subscription-changed %s $%u %s : %s",m->name,m->session->id,where,m->value); km_free(where);
}
void km_control_subscribe(KmClient *c, const char *text) {
    KmMonitorKind kind; uint32_t id; char *name,*format; if(!c->control) return;
    if(!km_monitor_parse(text,&name,&kind,&id,&format)) { km_monitor_remove(c->control->monitor,text); return; }
    km_monitor_add(c->control->monitor,name,kind,id,format,KM_MONITOR_FIRST); km_free(name); km_free(format);
}

/* Commands. */
static KmResult bad_line(KmItem *i, void *data) {
    km_control_guard(i->client,"begin",i->time,i->number,true);
    km_control_line(i->client,"parse error: %s",(char *)data); km_free(data);
    km_control_guard(i->client,"error",i->time,i->number,true); return KM_DONE;
}
static void lines(void *data, KmBuf *input) {
    KmClient *c=data;
    while(!c->control->ending) {
        uint8_t *start=km_buf_data(input),*end=km_buf_length(input)?memchr(start,'\n',km_buf_length(input)):NULL;
        if(!end) return;
        size_t n=(size_t)(end-start); char *line=km_strndup((char *)start,n); km_buf_consume(input,n+1);
        if(!*line) { km_free(line); c->control->ending=true; return; } /* an empty line detaches */
        KmConfigLoad how={.client=c}; KmParseInput parse=km_config_parse_input(&how,NULL); parse.flags|=KM_PARSE_ONE_GROUP; char *error=NULL;
        KmCommandList *list=km_parse_text(line,strlen(line),&parse,&error);
        if(list) { KmOrigin origin={.from_control=true}; km_queue_append(c,list,&origin); km_commands_free(list); }
        else km_queue_append_callback(c,"control",bad_line,error);
        km_free(line);
    }
}
/* Commands that came just before the end still run and are answered. */
static void closed(void *data, int error) { KmClient *c=data; (void)error; c->control->ending=true; }

void km_control_start(KmClient *c) {
    static const KmStreamCallbacks both={.read=lines,.closed=closed},output={.closed=closed};
    KmControl *q=c->control=km_alloc(sizeof(*q)); bool quiet=(c->flags&KM_CLIENT_CONTROL_QUIET)!=0;
    if(quiet && c->out_fd>=0) { close(c->out_fd); c->out_fd=-1; }
    q->in=km_stream_new(c->in_fd,quiet?c->in_fd:-1,&both,c); km_stream_pause(q->in,true);
    q->out=quiet?q->in:km_stream_new(-1,c->out_fd,&output,c); c->in_fd=c->out_fd=-1;
    q->monitor=km_monitor_new(c,NULL,subscription,c);
    if(quiet) km_stream_write(q->out,"\033P1000p",7);
}
void km_control_ready(KmClient *c) { km_stream_pause(c->control->in,false); }
void km_control_leaving(KmClient *c) { km_stream_pause(c->control->in,true); discard_all_output(c->control); }
void km_control_give_up(KmClient *c) {
    KmControl *q=c->control; discard_all_output(q);
    while(q->first) drop(q,q->first);
    km_stream_discard(q->out);
}
void km_control_stop(KmClient *c) {
    KmControl *q=c->control; if(!q) return;
    km_monitor_free(q->monitor); km_control_forget_panes(c);
    while(q->first) drop(q,q->first);
    for(size_t i=0;i<q->sizes.count;++i) km_free(q->sizes.items[i]);
    km_list_free(&q->sizes); km_strings_free(&q->held);
    if(q->out!=q->in) km_stream_free(q->out);
    km_stream_free(q->in); km_free(q); c->control=NULL;
}
bool km_control_idle(const KmClient *c) { return !c->control->first && !km_stream_pending(c->control->out); }

/* Events. */
static void layout_changed(KmClient *c, KmWinlink *l) {
    KmScope scope=km_scope(c,c->session,l,NULL);
    char *line=km_format_text(&scope,"%layout-change #{window_id} #{window_layout} #{window_visible_layout} #{window_raw_flags}");
    km_control_notice(c,"%s",line); km_free(line);
}
static void tell(KmClient *c, const char *event, KmSession *s, KmWindow *w, KmPane *p, KmClient *who) {
    bool shows=c->session!=NULL; KmWinlink *l=w && shows?km_window_place_in(w,c->session):NULL; const char *other=l?"":"unlinked-";
    if(!strcmp(event,"pane-mode-changed")) { if(p) km_control_notice(c,"%%pane-mode-changed %%%u",p->id); }
    else if(!strcmp(event,"window-layout-changed")) { if(l && w->layout) layout_changed(c,l); }
    else if(!strcmp(event,"window-pane-changed")) { if(w && w->active) km_control_notice(c,"%%window-pane-changed @%u %%%u",w->id,w->active->id); }
    else if(!strcmp(event,"window-unlinked")) { if(w && shows) km_control_notice(c,"%%%swindow-close @%u",other,w->id); }
    else if(!strcmp(event,"window-linked")) { if(w && shows) km_control_notice(c,"%%%swindow-add @%u",other,w->id); }
    else if(!strcmp(event,"window-renamed")) { if(w && shows) km_control_notice(c,"%%%swindow-renamed @%u %s",other,w->id,w->name); }
    else if(!strcmp(event,"client-session-changed")) {
        if(!who || !who->session || !shows) return;
        if(who==c) km_control_notice(c,"%%session-changed $%u %s",who->session->id,who->session->name);
        else km_control_notice(c,"%%client-session-changed %s $%u %s",who->name,who->session->id,who->session->name);
    }
    else if(!strcmp(event,"client-detached")) { if(who) km_control_notice(c,"%%client-detached %s",who->name); }
    else if(!strcmp(event,"session-renamed")) { if(s) km_control_notice(c,"%%session-renamed $%u %s",s->id,s->name); }
    else if(!strcmp(event,"session-created") || !strcmp(event,"session-closed")) km_control_notice(c,"%%sessions-changed");
    else if(!strcmp(event,"session-window-changed")) { if(s && s->current) km_control_notice(c,"%%session-window-changed $%u @%u",s->id,s->current->window->id); }
}
void km_control_event(const char *event, KmSession *s, KmWindow *w, KmPane *p, KmClient *who) {
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i]; if(c->control && !(c->flags&KM_CLIENT_EXITING)) tell(c,event,s,w,p,who);
    }
}
void km_control_buffer(const char *event, const char *name) {
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i]; if(c->control) km_control_notice(c,"%%%s %s",event,name);
    }
}
