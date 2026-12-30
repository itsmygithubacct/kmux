/* SPDX-License-Identifier: MIT */
/* What a client's keys do: key tables, the prefix, repeated keys and pasted text. */
#define _GNU_SOURCE
#include "bindings.h"
#include "menu.h"
#include "mode.h"
#include "model.h"
#include "overlay.h"
#include "prompt.h"
#include "queue.h"
#include "utf8.h"
#include <string.h>

typedef struct { KmKey key; KmMouse mouse; KmClient *to; /* from send-keys -K */ } Event;

static const char *table_of(const KmClient *c) {
    return c->key_table?c->key_table:km_options_string(c->session->options,"key-table");
}
void km_client_set_table(KmClient *c, const char *name) {
    char *copy=name?km_strdup(name):NULL; km_free(c->key_table); c->key_table=copy;
    c->table_time=km_now_ms(); km_client_redraw_status(c);
}
static bool default_table(const KmClient *c, const char *name) { return !strcmp(name,km_options_string(c->session->options,"key-table")); }
static void repeat_ended(void *data) {
    KmClient *c=data; if(!c->repeating || !c->session) return;
    c->repeating=false; km_client_set_table(c,NULL);
}
static uint64_t repeat_time(const KmClient *c, const KmBinding *b) {
    if(!b->repeat) return 0;
    int64_t time=km_options_number(c->session->options,"repeat-time"),first=km_options_number(c->session->options,"initial-repeat-time");
    return (uint64_t)(time && first && (!c->repeating || b->key!=c->last_key)?first:time);
}
static bool same_key(KmKey a, int64_t option) {
    KmKey mask=KM_KEY_CODE|KM_KEY_MODIFIERS; return (a&mask)==((KmKey)option&mask);
}
/* A dead pane kept by "remain-on-exit key" goes with the next key. */
static bool ends_dead_pane(KmPane *p, KmKey key) {
    if(!p || !p->dead || km_key_is_mouse(key) || key==KM_KEY_FOCUS_IN || key==KM_KEY_FOCUS_OUT) return false;
    if(!strstr(km_options_choice(p->options,"remain-on-exit"),"key")) return false;
    km_window_remove_pane(p->window,p); return true;
}
static void run_binding(KmClient *c, KmItem *item, const KmBinding *b, const Event *e, const KmScope *target) {
    if(c->flags&KM_CLIENT_READONLY) for(size_t i=0;i<km_commands_count(b->commands);++i)
        if(!(km_commands_at(b->commands,i)->entry->flags&KM_CMD_READONLY)) { km_client_message(c,-1,"Client is read-only"); return; }
    KmOrigin origin={.scope=*target,.key=e->key,.mouse=e->mouse,.repeat=b->repeat};
    if(item) km_queue_insert(item,b->commands,&origin); else km_queue_append(c,b->commands,&origin);
}
static void to_pane(KmClient *c, KmPane *p, const Event *e) {
    if(!p || ends_dead_pane(p,e->key) || c->flags&KM_CLIENT_READONLY) return;
    if(e->key==KM_KEY_FOCUS_IN || e->key==KM_KEY_FOCUS_OUT) return;
    /* A double click comes from a timer. The program had both presses already. */
    if(km_key_is_mouse(e->key) && ((e->key&KM_KEY_CODE)-KM_KEY_MOUSE_BASE)>>12==KM_MOUSE_DOUBLE_CLICK) return;
    km_pane_key(p,c,e->key,&e->mouse);
}
/* This client used the window last, which decides its size for window-size latest. */
static void use_now(KmClient *c) {
    KmWindow *w=c->session->current->window; if(w->latest==c) return;
    w->latest=c; if(!strcmp(km_options_choice(w->options,"window-size"),"latest")) km_windows_fit();
    km_notify("client-active",c->session,NULL,NULL,c);
}
static void handle(KmClient *c, KmItem *item, Event *e) {
    KmSession *s=c->session; KmKey key=e->key;
    c->activity_time=km_time(); c->activity_point=km_activity_next(); km_session_touch(s);
    KmScope target=km_scope(c,NULL,NULL,NULL); bool mouse=km_key_is_mouse(key);
    if(mouse) {
        if(c->flags&KM_CLIENT_READONLY || !km_client_mouse(c,&e->key,&e->mouse)) return;
        key=e->key; KmScope under; if(km_target_from_mouse(&e->mouse,true,&under)) { target=under; target.client=c; }
    }
    KmPane *p=target.pane;
    if(key==KM_KEY_FOCUS_IN || key==KM_KEY_FOCUS_OUT) {
        if(key==KM_KEY_FOCUS_IN) c->flags|=KM_CLIENT_FOCUSED; else c->flags&=~(unsigned)KM_CLIENT_FOCUSED;
        km_notify(key==KM_KEY_FOCUS_IN?"client-focus-in":"client-focus-out",s,NULL,NULL,c); km_pane_focus(p); return;
    }
    if((mouse && !km_options_number(s->options,"mouse")) || (p && p->capture_keys && !p->closed && !mouse && !p->mode)) { to_pane(c,p,e); return; }

    const char *mode_table=p && p->mode && p->mode->key_table && default_table(c,table_of(c))?p->mode->key_table(p):NULL;
    char *table=km_strdup(mode_table?mode_table:table_of(c)); bool first=true,repeating=c->repeating;
    for(;;) {
        KmKey plain=key&(KM_KEY_CODE|KM_KEY_MODIFIERS); bool prefix=!strcmp(table,"prefix");
        if(!prefix && (same_key(key,km_options_number(s->options,"prefix")) || same_key(key,km_options_number(s->options,"prefix2")))) {
            km_client_set_table(c,"prefix"); break;
        }
        const KmBinding *b=km_bindings_find(table,plain);
        int64_t limit=km_options_number(km_server.options,"prefix-timeout");
        if(prefix && limit && km_now_ms()-c->table_time>(uint64_t)limit && !(b && c->repeating && b->repeat)) {
            km_client_set_table(c,NULL); km_free(table); table=km_strdup(table_of(c)); first=true; continue;
        }
        if(!b) b=km_bindings_find(table,KM_KEY_ANY);
        if(b) {
            if(c->repeating && !b->repeat) { /* another key ends the row; it may still mean something itself */
                c->repeating=false; km_client_set_table(c,NULL); km_free(table); table=km_strdup(table_of(c)); first=true; continue;
            }
            uint64_t repeat=repeat_time(c,b);
            if(repeat) { c->repeating=true; c->last_key=b->key; km_timer_start(&c->repeat_timer,repeat,repeat_ended,c); }
            else { c->repeating=false; km_client_set_table(c,NULL); }
            run_binding(c,item,b,e,&target); break;
        }
        if(mouse && (key&KM_KEY_CODE)>=KM_KEY_MOUSE_BASE && ((key&KM_KEY_CODE)-KM_KEY_MOUSE_BASE)>>12==KM_MOUSE_MOVE) { to_pane(c,p,e); break; }
        if(!default_table(c,table) || c->repeating) { /* once more in the default table */
            first=c->repeating; c->repeating=false; km_client_set_table(c,NULL);
            km_free(table); table=km_strdup(table_of(c)); continue;
        }
        /* A key after the prefix that means nothing is not typed into the program. */
        if(first || repeating) to_pane(c,p,e);
        else km_client_set_table(c,NULL);
        break;
    }
    km_free(table);
    if(c->session && c->session->current) use_now(c);
}
static bool can_type(const KmClient *c) {
    return c->session && c->session->current && !(c->flags&(KM_CLIENT_DEAD|KM_CLIENT_SUSPENDED|KM_CLIENT_EXITING));
}
/* The prompt of the client, then that of the active pane or of any other one that can be seen. */
static bool to_prompt(KmClient *c, const Event *e) {
    if(c->prompt) { KmPromptKey how=km_client_prompt_key(c,e->key,&e->mouse); if(how==KM_PROMPT_USED || how==KM_PROMPT_CLOSED) return true; }
    if(!can_type(c)) return true;
    KmWindow *w=c->session->current->window; KmPane *p=w->active;
    if(!p || !p->prompt) {
        p=NULL;
        for(size_t i=0;i<w->panes.count && !p;++i) { KmPane *other=w->panes.items[i]; if(other->prompt && other->visible) p=other; }
    }
    if(!p || !p->visible) return false;
    return km_pane_prompt_key(p,c,e->key,&e->mouse)!=KM_PROMPT_IGNORED || km_key_is_mouse(e->key);
}
/* A modal pane that Escape or C-c closes. */
static bool cancels_pane(KmPane *p, KmKey key) {
    if(!p || p!=p->window->modal || !p->close_on_cancel || (key!=27 && key!=('c'|KM_KEY_CTRL))) return false;
    km_window_remove_pane(p->window,p); return true;
}
/* What gets a key before the key tables, even while a command waits. Popups and menus are asked again when it is
 * the key's turn, because a command before it can have opened one; prompts only if they were not asked yet. */
static bool taken(KmClient *c, const Event *e, bool prompts) {
    if(c->flags&KM_CLIENT_READONLY) return false;
    bool focus=e->key==KM_KEY_FOCUS_IN || e->key==KM_KEY_FOCUS_OUT; /* the terminal's focus is news for others too */
    if(!focus && c->message) { if(c->message_ignore_keys) return true; km_client_clear_message(c); }
    bool timer=(e->key&KM_KEY_CODE)==KM_KEY_MOUSE_CODE(KM_MOUSE_DOUBLE_CLICK,0,0); KmWindow *w=c->session->current->window;
    if(timer && (c->overlay || w->menu)) return true; /* they have had both presses */
    if(km_overlay_key(c,e->key,&e->mouse)) return !focus;
    if(!focus) {
        KmPane *p=w->active; if(ends_dead_pane(p,e->key) || cancels_pane(p,e->key)) return true;
        if(p && p->capture_keys && !p->closed && !p->mode && !km_key_is_mouse(e->key)) { to_pane(c,p,e); return true; }
    }
    if(km_menu_key(c,e->key,&e->mouse)) return !focus;
    return prompts && to_prompt(c,e) && !focus;
}
static bool offer_key(KmItem *i, void *data) {
    Event *e=data; if(can_type(i->client) && !taken(i->client,e,true)) return false;
    km_free(e); return true;
}
static KmResult queued_key(KmItem *i, void *data) {
    Event *e=data; KmClient *c=i->client;
    if(can_type(c) && !taken(c,e,i->offer!=NULL) && can_type(c)) handle(c,i,e);
    km_free(e); return KM_DONE;
}
void km_client_key(KmClient *c, KmKey key, const KmMouse *m) {
    if(!can_type(c)) return;
    Event now={.key=key}; if(m) now.mouse=*m;
    if(taken(c,&now,true)) return;
    /* After earlier commands, which may change what this key means. */
    Event *e=km_alloc(sizeof(*e)); *e=now; km_queue_append_key(c,queued_key,offer_key,e);
}
static KmResult sent_key(KmItem *i, void *data) {
    Event *e=data; if(can_type(e->to) && !taken(e->to,e,true) && can_type(e->to)) handle(e->to,i,e);
    km_client_unref(e->to); km_free(e); return KM_DONE;
}
/* What the key does comes before the commands that follow send-keys. */
void km_client_key_after(KmClient *c, KmItem *item, KmKey key) {
    Event now={.key=key}; if(!can_type(c) || taken(c,&now,true)) return;
    Event *e=km_alloc(sizeof(*e)); *e=now; e->to=km_client_ref(c); km_queue_insert_callback(item,"key",sent_key,e);
}
/* Pasted text goes into a popup, a menu or a prompt until something in it ends that. Returns what was used. */
static size_t paste_on_top(KmClient *c, const char *text, size_t n, bool prompts) {
    size_t used=0;
    while(used<n && can_type(c)) {
        if(c->overlay) { used+=km_overlay_paste(c,text+used,n-used); continue; }
        uint32_t code; int size=km_utf8_decode(text+used,n-used,&code); if(size<1) { size=1; code=(uint32_t)KM_KEY_BYTE(text[used]); }
        Event e={.key=code};
        if(code==0x7f || code==8) e.key=KM_KEY_BACKSPACE;
        else if(code<0x20 && code!='\t' && code!='\r' && code!=27) e.key=(KmKey)(code?code>26?code+'@':code+'a'-1:' ')|KM_KEY_CTRL;
        if(!km_menu_key(c,e.key,NULL) && !(prompts && to_prompt(c,&e))) break;
        used+=(size_t)size;
    }
    return used;
}
/* What is left waits for its turn behind the keys that came before it, such as the one for the mark at its start. The
 * marks are keys, so only the text itself is here. */
typedef struct { size_t n; char text[]; } Pasted;
static bool take_from(Pasted *p, KmClient *c, bool prompts) {
    size_t used=paste_on_top(c,p->text,p->n,prompts); p->n-=used; memmove(p->text,p->text+used,p->n); return !p->n;
}
static bool may_paste(const KmClient *c) { return c->session && c->session->current && can_type(c) && !(c->flags&KM_CLIENT_READONLY); }
static bool offer_paste(KmItem *i, void *data) {
    if(may_paste(i->client) && !take_from(data,i->client,true)) return false;
    km_free(data); return true;
}
static KmResult queued_paste(KmItem *i, void *data) {
    Pasted *p=data; KmClient *c=i->client;
    if(may_paste(c) && !take_from(p,c,i->offer!=NULL) && may_paste(c) && c->session->current->window->active) km_pane_write(c->session->current->window->active,p->text,p->n);
    km_free(p); return KM_DONE;
}
void km_client_paste(KmClient *c, const void *bytes, size_t n) {
    if(!may_paste(c) || !n) return;
    Pasted *p=km_alloc(sizeof(*p)+n); p->n=n; memcpy(p->text,bytes,n);
    if(take_from(p,c,true)) km_free(p); else km_queue_append_key(c,queued_paste,offer_paste,p);
}
