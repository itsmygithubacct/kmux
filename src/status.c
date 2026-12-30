/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "model.h"
#include "queue.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

unsigned km_client_status_lines(const KmClient *c) {
    if(c->flags&KM_CLIENT_CONTROL) return 0;
    const char *lines=km_options_choice(c->session?c->session->options:km_server.session_options,"status");
    unsigned n=!strcmp(lines,"off")?0:!strcmp(lines,"on")?1:(unsigned)atoi(lines);
    return c->rows>n?n:0; /* the window comes first */
}
int km_status_row(const KmClient *c) {
    unsigned n=km_client_status_lines(c); if(!n) return -1;
    return !strcmp(km_options_choice(c->session->options,"status-position"),"top")?0:(int)(c->rows-n);
}
static void tick(void *data) {
    KmClient *c=data; if(!c->session) return;
    if(!c->message && !c->prompt) c->redraw_status=true;
    int64_t seconds=km_options_number(c->session->options,"status-interval");
    if(seconds) km_timer_start(&c->status_timer,(uint64_t)seconds*1000,tick,c);
}
static void next_frame(void *data) { KmClient *c=data; if(c->session && !c->message && !c->prompt) c->redraw_status=true; }
void km_status_animate(KmClient *c) { if(!km_timer_running(&c->cycle_timer)) km_timer_start(&c->cycle_timer,100,next_frame,c); }
void km_status_start(KmClient *c) {
    km_timer_stop(&c->status_timer);
    if(c->session && !(c->flags&KM_CLIENT_CONTROL)) tick(c);
}
void km_status_update(KmClient *c) {
    unsigned lines=km_client_status_lines(c); KmOptions *options=c->session->options;
    KmScope scope=km_scope(c,NULL,NULL,NULL); KmFormat *f=km_format_new(&scope);
    km_format_set_flags(f,KM_FORMAT_STATUS|(c->force_status?KM_FORMAT_NOW:0)); c->force_status=false;
    KmStyle style; KmCell base=KM_CELL_DEFAULT; km_style_from_cell(&style,&base);
    if(km_options_style(options,"status-style",&scope,&style)) base=style.cell;
    int32_t fg=(int32_t)km_options_number(options,"status-fg"),bg=(int32_t)km_options_number(options,"status-bg");
    if(!km_colour_is_default(fg)) base.fg=fg;
    if(!km_colour_is_default(bg)) base.bg=bg;
    const KmOption *o=km_options_get(options,"status-format");
    for(unsigned i=0;i<lines;++i) {
        char key[12]; snprintf(key,sizeof(key),"%u",i);
        const char *format=o?km_option_item(o,key):NULL;
        char *text=format?km_format_expand_time(f,format):km_strdup("");
        KmScreen *s=c->status[i]; bool same=s && s->cols==c->cols && c->status_text[i] && !strcmp(c->status_text[i],text) &&
            !memcmp(&c->status_base,&base,sizeof(base));
        if(same) { km_free(text); continue; }
        if(!s) s=c->status[i]=km_screen_new(c->cols,1,0);
        else if(s->cols!=c->cols) km_screen_resize(s,c->cols,1,false);
        km_screen_move(s,0,0);
        for(unsigned x=0;x<c->cols;++x) km_grid_set(s->grid,x,km_grid_history(s->grid),&base);
        km_free(c->status_ranges[i].items); c->status_ranges[i]=(KmStyleRanges){0};
        km_styled_draw(s,&base,c->cols,text,&c->status_ranges[i],false);
        km_free(c->status_text[i]); c->status_text[i]=text;
    }
    c->status_base=base; km_format_free(f);
}

/* One line for the person, for a while. */
static void message_ended(void *data) { km_client_clear_message(data); }
void km_client_message(KmClient *c, int delay_ms, const char *text) {
    if(!c || !c->session) { km_server_add_message("message: %s",text); return; }
    char *copy=km_strdup(text); km_client_clear_message(c); c->message=copy;
    km_server_add_message("%s message: %s",c->name,text);
    if(delay_ms<0) delay_ms=(int)km_options_number(c->session->options,"display-time");
    if(delay_ms>0) km_timer_start(&c->message_timer,(uint64_t)delay_ms,message_ended,c);
    c->message_ignore_keys=false; km_client_redraw_status(c);
}
void km_client_clear_message(KmClient *c) {
    if(!c->message) return;
    km_free(c->message); c->message=NULL; km_timer_stop(&c->message_timer); km_client_redraw(c);
}
/* The whole line of a message: a screen that lies over the status line. */
KmScreen *km_status_message(KmClient *c, unsigned *row) {
    if(!c->message) return NULL;
    KmScope scope=km_scope(c,NULL,NULL,NULL); KmFormat *f=km_format_new(&scope);
    KmStyle style; KmCell base=KM_CELL_DEFAULT; km_style_from_cell(&style,&base);
    if(km_options_style(c->session->options,"message-style",&scope,&style)) base=style.cell;
    KmBuf plain={0}; /* text from a program or a file is not a format */
    for(const char *p=c->message;*p;++p) { if(*p=='#') km_buf_add_byte(&plain,'#'); km_buf_add_byte(&plain,(uint8_t)*p); }
    km_format_add(f,"message","%s",km_buf_string(&plain)); km_format_add(f,"command_prompt","0"); km_buf_free(&plain);
    char *text=km_format_expand_time(f,km_options_string(c->session->options,"message-format")); km_format_free(f);
    KmScreen *s=km_screen_new(c->cols,1,0);
    for(unsigned x=0;x<c->cols;++x) km_grid_set(s->grid,x,0,&base);
    km_styled_draw(s,&base,c->cols,text,NULL,false); km_free(text);
    unsigned lines=km_client_status_lines(c),line=(unsigned)km_options_number(c->session->options,"message-line");
    int first=km_status_row(c);
    if(first<0) *row=!strcmp(km_options_choice(c->session->options,"status-position"),"top")?0:c->rows-1;
    else *row=(unsigned)first+(line<lines?line:lines-1);
    return s;
}
