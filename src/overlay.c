/* SPDX-License-Identifier: MIT */
#include "overlay.h"

/* Programs hear that they lost the focus, or have it again. */
static void changed(KmClient *c) {
    if(!c->session) return;
    if(c->session->current) km_pane_focus(c->session->current->window->active);
    km_client_redraw(c);
}
void km_overlay_open(KmClient *c, const KmOverlayKind *kind, void *data) {
    km_overlay_close(c);
    c->overlay=km_alloc(sizeof(*c->overlay)); *c->overlay=(KmOverlay){kind,data}; changed(c);
}
void km_overlay_close(KmClient *c) {
    KmOverlay *o=c->overlay; if(!o) return;
    c->overlay=NULL; /* first: release() can lead back here */
    o->kind->release(c,o->data); km_free(o); changed(c);
}
bool km_overlay_key(KmClient *c, KmKey key, const KmMouse *m) {
    KmOverlay *o=c->overlay; if(!o) return false;
    if(o->kind->key(c,o->data,key,m) && c->overlay==o) km_overlay_close(c);
    return true;
}
size_t km_overlay_paste(KmClient *c, const void *text, size_t n) {
    KmOverlay *o=c->overlay; if(!o) return 0;
    return o->kind->paste?o->kind->paste(c,o->data,text,n):n;
}
void km_overlay_resize(KmClient *c) {
    KmOverlay *o=c->overlay; if(!o) return;
    if(!o->kind->resize) km_overlay_close(c); else { o->kind->resize(c,o->data); km_client_redraw(c); }
}
