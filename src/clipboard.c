/* SPDX-License-Identifier: MIT */
/* OSC 52 and colour questions between programs in panes and the clients' terminals. */
#define _GNU_SOURCE
#include "buffers.h"
#include "model.h"
#include <string.h>

void km_pane_clipboard(KmPane *p, const char *targets, const void *bytes, size_t n) {
    if(strcmp(km_options_choice(km_server.options,"set-clipboard"),"on")) return;
    km_buffers_add(NULL,bytes,n); km_notify("pane-set-clipboard",NULL,p->window,p,NULL);
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *c=km_server.clients.items[i];
        if(c->tty && c->session && c->session->current && c->session->current->window==p->window) km_tty_clipboard(c->tty,targets,bytes,n);
    }
}
void km_client_clipboard(KmClient *c, char target, const void *bytes, size_t n) { (void)c; (void)target; km_buffers_add(NULL,bytes,n); }
static void reply_colour(KmPane *p, const char *code, int32_t colour, bool bel) {
    int32_t rgb=km_colour_to_rgb(colour); unsigned r=(unsigned)rgb>>16&0xff,g=(unsigned)rgb>>8&0xff,b=(unsigned)rgb&0xff;
    char *text=km_printf("\033]%s;rgb:%02x%02x/%02x%02x/%02x%02x%s",code,r,r,g,g,b,b,bel?"\007":"\033\\");
    if(p->io) km_stream_write(p->io,text,strlen(text));
    km_free(text);
}
bool km_pane_answer(KmPane *p, const char *what, unsigned index, bool bel) {
    const KmClient *from=NULL;
    for(size_t i=0;i<km_server.clients.count && !from;++i) {
        const KmClient *c=km_server.clients.items[i];
        if(c->session && c->session->current && c->session->current->window==p->window) from=c;
    }
    if(!strcmp(what,"theme")) {
        if(!from || from->theme==KM_THEME_UNKNOWN || !p->io) return false;
        km_stream_write(p->io,from->theme==KM_THEME_DARK?"\033[?997;1n":"\033[?997;2n",9); return true;
    }
    int32_t colour=KM_COLOUR_NONE; char code[16];
    if(!strcmp(what,"fg")) { strcpy(code,"10"); colour=p->palette.fg; if(km_colour_is_default(colour)) colour=from?from->fg:p->control_fg; }
    else if(!strcmp(what,"bg")) { strcpy(code,"11"); colour=p->palette.bg; if(km_colour_is_default(colour)) colour=from?from->bg:p->control_bg; }
    else if(!strcmp(what,"cursor")) { strcpy(code,"12"); colour=p->screen->cursor_colour; }
    else if(!strcmp(what,"palette")) {
        colour=km_palette_get(&p->palette,KM_COLOUR_256|(int32_t)index); if(colour==KM_COLOUR_NONE) return false;
        char *full=km_printf("4;%u",index); reply_colour(p,full,colour,bel); km_free(full); return true;
    }
    if(colour==KM_COLOUR_NONE || km_colour_is_default(colour)) return false;
    reply_colour(p,code,colour,bel); return true;
}
