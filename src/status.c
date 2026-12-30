/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "model.h"
#include "overlay.h"
#include "prompt.h"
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
        /* It stands still under a message or prompt. */
        if((c->message || c->prompt) && c->status[i] && c->status[i]->cols==c->cols) continue;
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
    c->message_ignore_keys=c->message_no_freeze=false; c->message_ignore_styles=true; km_client_redraw_status(c);
}
void km_client_clear_message(KmClient *c) {
    if(!c->message) return;
    km_free(c->message); c->message=NULL; km_timer_stop(&c->message_timer); km_client_redraw(c);
}
/* A message or prompt lies over one line of the status line, or over the first or last row if there is none.
 * width= and align= in message-style say which part of it. The rest of the line stays as it was. */
typedef struct { unsigned row,x,width; } Area;
static Area message_area(const KmClient *c, KmScreen **line) {
    KmOptions *options=c->session->options; const KmScope none={0}; KmStyle style;
    unsigned lines=km_client_status_lines(c),at=(unsigned)km_options_number(options,"message-line"); int first=km_status_row(c);
    if(at>=lines) at=lines?lines-1:0;
    Area a={.row=first>=0?(unsigned)first+at:!strcmp(km_options_choice(options,"status-position"),"top")?0:c->rows-1,.width=c->cols};
    if(km_options_style(options,"message-style",&none,&style)) {
        if(style.width>=0) a.width=style.width_percent?(unsigned)((uint64_t)c->cols*(unsigned)style.width/100):(unsigned)style.width;
        if(!a.width || a.width>c->cols) a.width=c->cols;
        if(style.align==KM_ALIGN_RIGHT) a.x=c->cols-a.width;
        else if(style.align==KM_ALIGN_CENTRE || style.align==KM_ALIGN_ABSOLUTE_CENTRE) a.x=(c->cols-a.width)/2;
    }
    if(line) {
        KmScreen *s=*line=km_screen_new(c->cols,1,0); const KmScreen *below=lines?c->status[at]:NULL; KmCell cell;
        for(unsigned x=0;below && x<s->cols && x<below->cols;++x) { km_grid_get(below->grid,x,km_grid_history(below->grid),&cell); cell.link=0; km_grid_set(s->grid,x,0,&cell); }
    }
    return a;
}
KmScreen *km_status_message(KmClient *c, unsigned *row) {
    if(!c->message || !c->session) return NULL;
    KmScreen *s; Area a=message_area(c,&s); *row=a.row;
    KmScope scope=km_scope(c,NULL,NULL,NULL); KmFormat *f=km_format_new(&scope); KmStyle style;
    km_options_style_format(c->session->options,"message-style",f,&style);
    KmBuf plain={0}; /* text from a program or a file has no styles */
    for(const char *p=c->message;*p;++p) { if(*p=='#' && c->message_ignore_styles) km_buf_add_byte(&plain,'#'); km_buf_add_byte(&plain,(uint8_t)*p); }
    km_format_add(f,"message","%s",km_buf_string(&plain)); km_format_add(f,"command_prompt","0"); km_buf_free(&plain);
    char *text=km_format_expand_time(f,km_options_string(c->session->options,"message-format")); km_format_free(f);
    km_screen_move(s,(int)a.x,0); km_styled_draw(s,&style.cell,a.width,text,NULL,false); km_free(text);
    return s;
}

/* ---- The prompt */
KmScreen *km_status_prompt(KmClient *c, unsigned *row) {
    if(!c->prompt || !c->session) return NULL;
    KmScreen *s; Area a=message_area(c,&s); *row=a.row;
    km_prompt_draw(c->prompt,s,a.x,a.width,0);
    return s;
}
bool km_client_frozen(const KmClient *c) {
    return (c->message && !c->message_no_freeze) || (c->prompt && !(km_prompt_flags(c->prompt)&(KM_PROMPT_INCREMENTAL|KM_PROMPT_NO_FREEZE)));
}
void km_client_clear_prompt(KmClient *c) {
    KmPrompt *p=c->prompt; if(!p) return;
    c->prompt=NULL; km_prompt_free(p); km_client_redraw(c);
}
static KmResult say_yes(KmItem *item, void *data) { (void)data; km_client_prompt_key(item->client,'y',NULL); return KM_DONE; }
void km_client_prompt(KmClient *c, const KmPromptStart *start) {
    KmPromptStart with=*start; if(!with.options) with.options=c->session?c->session->options:km_server.session_options;
    km_client_clear_message(c); km_overlay_close(c); km_client_clear_prompt(c);
    KmPrompt *p=c->prompt=km_prompt_new(&with); km_client_redraw_status(c);
    if(!km_prompt_begin(p,c)) return;
    if(with.flags&KM_PROMPT_SINGLE && with.flags&KM_PROMPT_ACCEPT) km_queue_append_callback(c,"accept",say_yes,NULL);
}
KmPromptKey km_client_prompt_key(KmClient *c, KmKey key, const KmMouse *m) {
    KmPromptResult r;
    if(!c->prompt || !c->session) return KM_PROMPT_IGNORED;
    if(km_key_is_mouse(key)) {
        Area a=message_area(c,NULL);
        /* Without a status line at the bottom tmux looks for the click one row too low, so it does nothing. */
        bool here=km_client_status_lines(c) || !a.row;
        if(!m || !here || m->y!=a.row || !km_prompt_is_click(m)) return KM_PROMPT_IGNORED;
        r=km_prompt_mouse(c->prompt,c,m->x,a.x,a.width);
    } else r=km_prompt_key(c->prompt,c,key);
    if(r.gone) return r.key;
    if(r.redraw) km_client_redraw_status(c);
    if(r.closed) km_client_clear_prompt(c);
    return r.key;
}
