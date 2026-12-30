/* SPDX-License-Identifier: MIT */
/* Images from the program in a pane. */
#include "graphics.h"
#include "model.h"
#include "prompt.h"

/* Whether a program gets answers from us. Its question is whether somebody can see images: a terminal that shows them has
 * to be attached. A client in control mode has the same question in its %output and answers it with send-keys. */
static bool do_we_answer(const KmPane *p) {
    bool seen=false;
    for(size_t i=0;i<km_server.clients.count;++i) {
        const KmClient *c=km_server.clients.items[i]; bool here=false;
        if(!c->session || c->flags&(KM_CLIENT_DEAD|KM_CLIENT_EXITING|KM_CLIENT_SUSPENDED)) continue;
        for(size_t n=0;n<c->session->places.count && !here;++n) here=((const KmWinlink *)c->session->places.items[n])->window==p->window;
        if(!here) continue;
        if(c->control) { if(!(c->flags&KM_CLIENT_NO_OUTPUT)) return false; }
        else if(c->started && c->tty && km_tty_shows(c->tty)&2) seen=true;
    }
    return seen;
}
void km_pane_graphics(KmPane *p, char kind, const void *bytes, size_t n) {
    const KmWindow *w=p->window; int32_t bg=km_vt_background(p->vt);
    if(kind=='q') { km_images_put_sixel(p->screen,bytes,n,w->cell_width,w->cell_height,bg); return; }
    if(!km_options_number(p->options,"allow-graphics")) return;
    KmBuf out={0}; const KmGraphicsPane pane={.cell_width=w->cell_width?w->cell_width:1,.cell_height=w->cell_height?w->cell_height:1,.bg=bg};
    km_graphics_limit=(size_t)km_options_number(km_server.options,"graphics-limit")<<20;
    km_graphics_total_limit=(size_t)km_options_number(km_server.options,"graphics-total-limit")<<20;
    km_graphics_command(p->screen,&pane,bytes,n,&out);
    if(km_buf_length(&out) && do_we_answer(p)) { km_buf_add_byte(&out,0); km_vt_answer(p->vt,(const char *)km_buf_data(&out)); }
    km_buf_free(&out);
    if(km_graphics_evicted) { /* it can be on any screen */
        km_graphics_evicted=false;
        for(size_t i=0;i<km_server.clients.count;++i) { KmClient *c=km_server.clients.items[i]; if(c->session && !km_client_frozen(c)) km_client_redraw_output(c,false); }
    }
}
