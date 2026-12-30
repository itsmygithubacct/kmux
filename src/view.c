/* SPDX-License-Identifier: MIT */
/* What commands print for an attached client: a pager over the active pane. Until copy mode exists it
 * only scrolls and closes. */
#include "mode.h"
#include "utf8.h"
#include <string.h>

typedef struct { KmStrings lines; size_t top; } View;

static void draw(KmPane *p) {
    View *v=p->mode_data; KmScreen *s=p->mode_screen; KmCell cell=KM_CELL_DEFAULT;
    km_screen_clear(s,0,0,s->cols,s->rows,KM_COLOUR_DEFAULT);
    for(unsigned y=0;y<s->rows && v->top+y<v->lines.count;++y) {
        km_screen_move(s,0,(int)y); km_screen_put_text(s,&cell,v->lines.items[v->top+y],(int)s->cols);
    }
    km_screen_move(s,0,0); km_pane_redraw(p);
}
static bool view_open(KmPane *p, KmItem *item, const KmScope *target, KmArgs *args) {
    (void)item; (void)target; (void)args;
    p->mode_data=km_alloc(sizeof(View)); p->mode_screen=km_screen_new(p->cols,p->rows,0); return true;
}
static void view_close(KmPane *p) { View *v=p->mode_data; km_strings_free(&v->lines); km_free(v); }
static void view_resize(KmPane *p, unsigned cols, unsigned rows) { km_screen_resize(p->mode_screen,cols,rows,false); draw(p); }
static void view_key(KmPane *p, KmClient *c, KmKey key, const KmMouse *m) {
    View *v=p->mode_data; size_t page=p->rows>1?p->rows-1:1,last=v->lines.count>p->rows?v->lines.count-p->rows:0; (void)c; (void)m;
    switch(key) {
    case 'q': case 27: case 'c'|KM_KEY_CTRL: case '\r': km_mode_close(p); return;
    case KM_KEY_UP: case 'k': if(v->top) --v->top; break;
    case KM_KEY_DOWN: case 'j': ++v->top; break;
    case KM_KEY_PPAGE: v->top=v->top>page?v->top-page:0; break;
    case KM_KEY_NPAGE: case ' ': v->top+=page; break;
    case KM_KEY_HOME: case 'g': v->top=0; break;
    case KM_KEY_END: case 'G': v->top=last; break;
    default: return;
    }
    if(v->top>last) v->top=last;
    draw(p);
}
static const KmMode view_mode={.name="view-mode",.open=view_open,.close=view_close,.resize=view_resize,.key=view_key};
void km_client_view(KmClient *c, const char *text) {
    char *copy=km_strdup(text),*line=copy; if(!c->session || !c->session->current) { km_free(copy); return; }
    for(char *next;line;line=next) { next=strchr(line,'\n'); if(next) *next++=0; km_pane_view(c->session->current->window->active,line,false); }
    km_free(copy);
}
void km_pane_view(KmPane *p, const char *line, bool plain) {
    (void)plain; if(!p) return;
    if(p->mode!=&view_mode && !km_mode_open(p,&view_mode,NULL,NULL,NULL) && p->mode!=&view_mode) return;
    View *v=p->mode_data; char *clean=km_utf8_visible(line,strlen(line)); km_strings_take(&v->lines,clean); draw(p);
}
