/* SPDX-License-Identifier: MIT */
/* Prompts of command-prompt -P, over a pane. Those in the status line are in status.c. */
#include "events.h"
#include "prompt.h"
#include "queue.h"
#include <string.h>

static bool at_top(const KmClient *c) { return c && km_status_row(c)==0; }
static void fire(const char *event, KmPane *p, KmPromptType type) {
    KmScope scope; if(!km_target_from_pane(p,&scope)) return;
    KmFormat *f=km_format_new(&scope); km_event_describe(f,NULL,p->window,-1,p,NULL);
    km_format_add(f,"hook_prompt_type","%s",km_prompt_type_name(type));
    km_event_fire(event,&scope,f); km_format_free(f);
}
void km_pane_clear_prompt(KmPane *p) {
    KmPrompt *prompt=p->prompt; if(!prompt) return;
    KmPromptType type=km_prompt_kind(prompt);
    p->prompt=NULL; km_prompt_free(prompt); km_pane_redraw(p); fire("pane-prompt-closed",p,type);
}
void km_pane_prompt(KmPane *p, KmClient *c, const KmPromptStart *start) {
    KmPromptStart with=*start; if(!with.options) with.options=c && c->session?c->session->options:km_server.session_options;
    km_pane_clear_prompt(p);
    KmPrompt *prompt=p->prompt=km_prompt_new(&with); km_pane_redraw(p);
    if(km_prompt_begin(prompt,c)) fire("pane-prompt-opened",p,with.type);
}
void km_pane_update_prompt(KmPane *p, const char *label, const char *input) {
    if(p->prompt) { km_prompt_update(p->prompt,label,input); km_pane_redraw(p); }
}
KmScreen *km_pane_prompt_screen(KmPane *p) {
    if(!p->prompt || !p->cols || !p->rows) return NULL;
    KmScreen *s=km_screen_new(p->cols,1,0); km_prompt_draw(p->prompt,s,0,p->cols,0); return s;
}
KmPromptKey km_pane_prompt_key(KmPane *p, KmClient *c, KmKey key, const KmMouse *m) {
    KmPromptResult r;
    if(!p->prompt) return KM_PROMPT_IGNORED;
    if(km_key_is_mouse(key)) {
        /* tmux compares the row on the terminal with the row in the window here. With the status line at the
         * top or a view that is moved they are not the same, and the click has to be that far off. */
        int x=m?(int)m->x-p->x:-1,y=m?(int)m->y-p->y:-1;
        if(x<0 || x>=(int)p->cols || y!=(at_top(c)?0:(int)p->rows-1) || !km_prompt_is_click(m)) return KM_PROMPT_IGNORED;
        r=km_prompt_mouse(p->prompt,c,(unsigned)x,0,p->cols);
    } else r=km_prompt_key(p->prompt,c,key);
    if(r.gone) return r.key;
    if(r.redraw) km_pane_redraw(p);
    if(r.closed) km_pane_clear_prompt(p);
    return r.key;
}
