/* SPDX-License-Identifier: ISC */
/*
 * The rules for finding a target follow cmd-find.c in tmux 3.8a.
 *
 * Copyright (c) 2007 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "queue.h"
#include <fnmatch.h>
#include <limits.h>
#include <string.h>
#include <strings.h>

/* A target while it is being found. Until the end the window can be known without its place, and an
 * index without a window. */
typedef struct {
    unsigned flags; KmScope current;
    KmSession *session; KmWinlink *place; KmWindow *window; KmPane *pane; int index;
} Find;

/* ---- What exists. Pointers here may be out of date, so they are only compared until found. */
static KmPane *each_pane(bool (*match)(const KmPane *, const void *), const void *data) {
    for(size_t w=0;w<km_server.windows.count;++w) {
        const KmWindow *window=km_server.windows.items[w];
        for(size_t p=0;p<window->panes.count;++p)
            if(match(window->panes.items[p],data)) return window->panes.items[p];
    }
    return NULL;
}
static bool listed(const KmList *list, const void *item) {
    return item && km_list_index(list,item)<list->count;
}
bool km_target_valid(const KmScope *scope) {
    return listed(&km_server.sessions,scope->session) && listed(&scope->session->places,scope->winlink) &&
           scope->winlink->window && listed(&scope->winlink->window->panes,scope->pane);
}
bool km_target_marked(KmScope *out) {
    for(size_t i=0;km_server.marked && i<km_server.sessions.count;++i) {
        KmSession *session=km_server.sessions.items[i];
        if(!listed(&session->places,km_server.marked_place)) continue;
        KmScope scope={.session=session,.winlink=km_server.marked_place,.pane=km_server.marked};
        if(!km_target_valid(&scope)) return false;
        *out=scope; return true;
    }
    return false;
}
/* "$1", "@2" or "%3" */
static bool parse_id(const char *text, uint32_t *id) {
    int64_t value;
    if(!km_number(text+1,0,UINT32_MAX,&value,NULL)) return false;
    *id=(uint32_t)value; return true;
}
static KmPane *pane_by_text(const char *text) {
    uint32_t id;
    return *text=='%' && parse_id(text,&id)?km_pane_by_id(id):NULL;
}
static KmWindow *window_by_text(const char *text) {
    uint32_t id;
    return parse_id(text,&id)?km_window_by_id(id):NULL;
}

/* ---- The best guess */
static bool on_terminal(const KmPane *pane, const void *tty) { return pane->io && !strcmp(pane->tty,tty); }
/* The pane in which a client was started. */
static KmPane *inside_pane(KmClient *client) {
    if(!client) return NULL;
    KmPane *pane=client->ttyname && *client->ttyname?each_pane(on_terminal,client->ttyname):NULL;
    if(!pane && client->environ) {
        const char *name=km_environ_get(client->environ,"TMUX_PANE");
        if(name) pane=pane_by_text(name);
    }
    return pane;
}
KmClient *km_target_best_client(const KmSession *session) {
    KmClient *best=NULL;
    if(session && !session->attached) session=NULL;
    for(size_t i=0;i<km_server.clients.count;++i) {
        KmClient *client=km_server.clients.items[i];
        if(!client->session || (session && client->session!=session)) continue;
        if(!best || client->activity_point>best->activity_point) best=client;
    }
    return best;
}
static bool better(const KmSession *session, const KmSession *than, unsigned flags) {
    if(!than) return true;
    if((flags&KM_FIND_PREFER_UNATTACHED) && !session->attached!=!than->attached) return !session->attached;
    return session->activity_point>than->activity_point;
}
static bool usable(const KmSession *session) {
    return session->current && session->current->window && session->current->window->active;
}
/* window NULL: any session. */
static KmSession *best_session(const KmWindow *window, unsigned flags) {
    KmSession *best=NULL;
    for(size_t i=0;i<km_server.sessions.count;++i) {
        KmSession *session=km_server.sessions.items[i];
        if(window && !km_window_place_in(window,session)) continue;
        if(usable(session) && better(session,best,flags)) best=session;
    }
    return best;
}
/* The current place if it shows the window, else the first one that does. */
static KmWinlink *place_of(const KmSession *session, const KmWindow *window) {
    if(session->current && session->current->window==window) return session->current;
    for(size_t i=0;i<session->places.count;++i) {
        KmWinlink *place=session->places.items[i];
        if(place->window==window) return place;
    }
    return NULL;
}
static bool find_place(Find *f) {
    KmWinlink *place=place_of(f->session,f->window);
    if(!place) return false;
    f->place=place; f->index=place->index; return true;
}
static bool find_session_of_window(Find *f) {
    f->session=best_session(f->window,f->flags);
    return f->session && find_place(f);
}
static void use_place(Find *f, KmWinlink *place) {
    f->place=place; f->index=place->index; f->window=place->window;
}
static KmScope current_of(KmSession *session) {
    return (KmScope){.session=session,.winlink=session->current,.pane=session->current->window->active};
}
bool km_target_from_window(KmWindow *window, KmScope *out) {
    Find f={.window=window}; *out=(KmScope){0};
    if(!window || !find_session_of_window(&f)) return false;
    *out=(KmScope){.session=f.session,.winlink=f.place,.pane=window->active}; return true;
}
bool km_target_from_pane(KmPane *pane, KmScope *out) {
    if(!pane || !km_target_from_window(pane->window,out)) { *out=(KmScope){0}; return false; }
    out->pane=pane; return true;
}
bool km_target_best(KmClient *client, unsigned flags, KmScope *out) {
    KmSession *session=NULL; *out=(KmScope){0};
    if(client && client->session && client->session->current) session=client->session;
    else {
        KmPane *pane=inside_pane(client);
        /* The pane can be left over from a window that is in no session any more. */
        if(pane) session=best_session(pane->window,flags);
        if(!session) session=best_session(NULL,flags);
    }
    if(!session) return false;
    *out=current_of(session); return true;
}
bool km_target_from_mouse(const KmMouse *mouse, bool pane, KmScope *out) {
    KmSession *session=NULL; *out=(KmScope){0};
    if(!mouse->valid || !mouse->session) return false;
    for(size_t i=0;i<km_server.sessions.count && !session;++i) {
        KmSession *s=km_server.sessions.items[i];
        if(s->id==mouse->session-1) session=s;
    }
    if(!session) return false;
    KmWinlink *place=session->current; KmWindow *window=NULL;
    if(mouse->window) {
        window=km_window_by_id(mouse->window-1);
        if(!window) return false;
        place=km_window_place_in(window,session);
    }
    if(!place) {
        if(pane || !(place=session->current)) return false;
    }
    KmPane *at=place->window->active;
    if(pane) {
        if(mouse->pane) at=km_pane_by_id(mouse->pane-1);
        if(!at || at->window!=place->window) return false;
        if(place->window->modal && at!=place->window->modal) return false;
    }
    *out=(KmScope){.session=session,.winlink=place,.pane=at};
    return at!=NULL;
}

/* ---- Names */
static const char *const window_words[][2]={{"{start}","^"},{"{last}","!"},{"{end}","$"},{"{next}","+"},{"{previous}","-"}};
static const char *const pane_words[][2]={{"{last}","!"},{"{next}","+"},{"{previous}","-"},{"{top}","top"},
    {"{bottom}","bottom"},{"{left}","left"},{"{right}","right"},{"{top-left}","top-left"},{"{top-right}","top-right"},
    {"{bottom-left}","bottom-left"},{"{bottom-right}","bottom-right"}};
static const char *translate(const char *const (*words)[2], size_t count, const char *text) {
    for(size_t i=0;text && i<count;++i) if(!strcmp(text,words[i][0])) return words[i][1];
    return text;
}
typedef enum { EXACT, PREFIX, PATTERN } Match;
static bool matches(Match how, const char *text, const char *name) {
    if(how==EXACT) return !strcmp(text,name);
    return how==PREFIX?!strncmp(text,name,strlen(text)):!fnmatch(text,name,0);
}
static bool find_session(Find *f, const char *text) {
    if(*text=='$') return (f->session=km_session_by_id(text))!=NULL;
    if((f->session=km_session_find(text))) return true;
    KmClient *client=km_target_client(NULL,text,true);
    if(client && client->session) { f->session=client->session; return true; }
    if(f->flags&KM_FIND_EXACT_SESSION) return false;
    for(Match how=PREFIX;how<=PATTERN;++how) {
        KmSession *found=NULL;
        for(size_t i=0;i<km_server.sessions.count;++i) {
            KmSession *session=km_server.sessions.items[i];
            if(!matches(how,text,session->name)) continue;
            if(found) return false;
            found=session;
        }
        if(found) { f->session=found; return true; }
    }
    return false;
}
/* "+", "-3": the number, 1 if there is none; 0 if it is wrong. */
static int parse_step(const char *text) {
    int64_t n=1;
    return text[1] && !km_number(text+1,1,INT_MAX,&n,NULL)?0:(int)n;
}
static size_t stepped(size_t at, size_t count, int step, bool back) {
    size_t n=(size_t)step%count;
    return (at+(back?count-n:n))%count;
}
/* Needs the session. */
static bool find_window_in_session(Find *f, const char *text) {
    const KmList *places=&f->session->places; KmWinlink *current=f->session->current;
    bool exact=f->flags&KM_FIND_EXACT_WINDOW;
    if(!current) return false;
    /* If only an index is found, the window stays the current one. */
    f->place=current; f->window=current->window;
    if(*text=='@') {
        f->window=window_by_text(text);
        return f->window && find_place(f);
    }
    bool offset=*text=='+' || *text=='-';
    if(!exact && offset) {
        int step=parse_step(text); bool back=*text=='-';
        if(!step) return false;
        if(f->flags&KM_FIND_WINDOW_INDEX) {
            if(back?step>current->index:INT_MAX-current->index<step) return false;
            f->index=current->index+(back?-step:step); return true;
        }
        use_place(f,places->items[stepped(km_list_index(places,current),places->count,step,back)]);
        return true;
    }
    if(!exact && text[0] && !text[1] && strchr("!^$",*text)) {
        KmWinlink *place=*text=='!'?km_session_last(f->session):*text=='^'?places->items[0]:km_list_last(places);
        f->place=place;
        if(place) use_place(f,place);
        return place!=NULL;
    }
    int64_t index;
    if(!offset && km_number(text,0,INT_MAX,&index,NULL)) {
        f->place=km_session_place(f->session,(int)index);
        if(f->place) { use_place(f,f->place); return true; }
        if(f->flags&KM_FIND_WINDOW_INDEX) { f->index=(int)index; return true; }
    }
    for(Match how=EXACT;how<=(exact?EXACT:PATTERN);++how) {
        f->place=NULL;
        for(size_t i=0;i<places->count;++i) {
            KmWinlink *place=places->items[i];
            if(!matches(how,text,place->window->name)) continue;
            if(f->place) return false;
            f->place=place;
        }
        if(f->place) { use_place(f,f->place); return true; }
    }
    return false;
}
static bool find_window(Find *f, const char *text, bool only) {
    if(*text=='@') {
        f->window=window_by_text(text);
        return f->window && find_session_of_window(f);
    }
    f->session=f->current.session;
    if(find_window_in_session(f,text)) return true;
    if(only || !find_session(f,text) || !f->session->current) return false;
    f->place=f->session->current; f->window=f->place->window;
    if(!(f->flags&KM_FIND_WINDOW_INDEX)) f->index=f->place->index;
    return true;
}
static KmPane *pane_at_edge(KmWindow *window, const char *text) {
    static const struct { const char *name; int x,y; } edges[]={{"top",0,-1},{"bottom",0,1},{"left",-1,0},{"right",1,0},
        {"top-left",-1,-1},{"top-right",1,-1},{"bottom-left",-1,1},{"bottom-right",1,1}};
    int right=(int)window->cols-1,top=0,bottom=(int)window->rows-1;
    int64_t status=km_options_number(window->options,"pane-border-status");
    if(status==KM_BORDER_STATUS_TOP) ++top; else if(status==KM_BORDER_STATUS_BOTTOM) --bottom;
    for(size_t i=0;i<KM_COUNT(edges);++i) if(!strcasecmp(text,edges[i].name))
        return km_window_pane_at(window,edges[i].x?edges[i].x<0?0:right:(int)window->cols/2,
                                 edges[i].y?edges[i].y<0?top:bottom:(int)window->rows/2);
    return NULL;
}
/* Needs the window. */
static bool find_pane_in_window(Find *f, const char *text) {
    static const struct { const char *name; int dx,dy; } sides[]={{"{up-of}",0,-1},{"{down-of}",0,1},{"{left-of}",-1,0},{"{right-of}",1,0}};
    KmWindow *window=f->window; const KmList *panes=&window->panes;
    if(*text=='%') {
        f->pane=pane_by_text(text);
        return f->pane && f->pane->window==window;
    }
    if(!strcmp(text,"!")) {
        f->pane=window->last.count?window->last.items[0]:NULL;
        return f->pane!=NULL;
    }
    for(size_t i=0;i<KM_COUNT(sides);++i) if(!strcmp(text,sides[i].name))
        return window->active && (f->pane=km_window_neighbour(window,window->active,sides[i].dx,sides[i].dy));
    if(*text=='+' || *text=='-') {
        int step=parse_step(text);
        if(!step) return false;
        if(listed(panes,window->active)) {
            f->pane=panes->items[stepped(km_list_index(panes,window->active),panes->count,step,*text=='-')];
            return true;
        }
    }
    int64_t index;
    if(km_number(text,0,INT_MAX,&index,NULL)) for(size_t i=0;i<panes->count;++i)
        if(km_window_pane_index(window,panes->items[i])==(int)index) { f->pane=panes->items[i]; return true; }
    return (f->pane=pane_at_edge(window,text))!=NULL;
}
static bool find_pane(Find *f, const char *text, bool only) {
    if(*text=='%') {
        f->pane=pane_by_text(text);
        if(!f->pane) return false;
        f->window=f->pane->window;
        return find_session_of_window(f);
    }
    f->session=f->current.session; use_place(f,f->current.winlink);
    if(find_pane_in_window(f,text)) return true;
    if(only || !find_window(f,text,false)) return false;
    f->pane=f->window->active; return true;
}
static bool find_pane_in_session(Find *f, const char *text) {
    if(*text=='%') {
        f->pane=pane_by_text(text);
        if(!f->pane) return false;
        f->window=f->pane->window;
        return find_place(f);
    }
    if(!f->session->current) return false;
    use_place(f,f->session->current);
    return find_pane_in_window(f,text);
}

/* ---- The whole target */
static KM_PRINTF(3,4) bool fail(KmItem *item, unsigned flags, const char *format, ...) {
    if(!(flags&KM_FIND_QUIET)) {
        va_list args; va_start(args,format);
        char *text=km_vprintf(format,args);
        va_end(args); km_item_error(item,"%s",text); km_free(text);
    }
    return false;
}
/* Resolves the parts of session:window.pane; any may be NULL, but not all. */
static bool find_parts(Find *f, KmItem *item, const char *session, const char *window, bool window_only,
                       const char *pane, bool pane_only) {
    if(session) {
        if(!find_session(f,session)) return fail(item,f->flags,"can't find session: %s",session);
        if(!window && !pane) {
            if(!f->session->current) return fail(item,f->flags,"can't find session: %s",session);
            f->place=f->session->current; f->index=-1;
            f->window=f->place->window; f->pane=f->window->active; return true;
        }
    }
    if(window) {
        if(!(session?find_window_in_session(f,window):find_window(f,window,window_only)))
            return fail(item,f->flags,"can't find window: %s",window);
        if(!pane) {
            if(f->place) f->pane=f->place->window->active; /* there may be only an index */
            return true;
        }
    }
    if(!(window?find_pane_in_window(f,pane):session?find_pane_in_session(f,pane):find_pane(f,pane,pane_only)))
        return fail(item,f->flags,"can't find pane: %s",pane);
    return true;
}
static bool find(Find *f, KmItem *item, const char *text, KmTargetType type) {
    KmScope at;
    if((f->flags&KM_FIND_DEFAULT_MARKED) && km_target_marked(&at)) f->current=at;
    else {
        if(item) f->current=km_item_current(item);
        if(!km_target_valid(&f->current) && !km_target_best(item?item->client:NULL,f->flags,&f->current))
            return fail(item,f->flags,"no current target");
    }
    if(!text || !*text) at=f->current;
    else if(!strcmp(text,"@") || !strcmp(text,"{active}") || !strcmp(text,"{current}")) {
        KmClient *client=item->client;
        /* tmux reports this one even if it should be quiet. */
        if(!client || !client->session || !client->session->current) return fail(item,0,"no current client");
        at=current_of(client->session);
    } else if(!strcmp(text,"=") || !strcmp(text,"{mouse}")) {
        if(!(type==KM_TARGET_PANE && km_target_from_mouse(&item->mouse,true,&at)) &&
           !km_target_from_mouse(&item->mouse,false,&at)) return fail(item,f->flags,"no mouse target");
    } else if(!strcmp(text,"~") || !strcmp(text,"{marked}")) {
        if(!km_target_marked(&at)) return fail(item,f->flags,"no marked target");
    } else {
        char *copy=km_strdup(text),*colon=strchr(copy,':');
        if(colon) *colon++=0;
        char *period=strchr(colon?colon:copy,'.');
        if(period) *period++=0;
        const char *session=NULL,*window=colon,*pane=period;
        if(colon) session=copy;
        else if(period) window=copy;
        else if(*copy=='$') session=copy;
        else if(*copy=='@') window=copy;
        else if(*copy=='%' || type==KM_TARGET_PANE) pane=copy;
        else if(type==KM_TARGET_WINDOW) window=copy;
        else session=copy;
        if(session && *session=='=') { ++session; f->flags|=KM_FIND_EXACT_SESSION; }
        if(window && *window=='=') { ++window; f->flags|=KM_FIND_EXACT_WINDOW; }
        if(session && !*session) session=NULL;
        window=translate(window_words,KM_COUNT(window_words),window && *window?window:NULL);
        pane=translate(pane_words,KM_COUNT(pane_words),pane && *pane?pane:NULL);
        if(session || window || pane) {
            bool ok=pane && (f->flags&KM_FIND_WINDOW_INDEX)?fail(item,f->flags,"can't specify pane here"):
                    find_parts(f,item,session,window,colon!=NULL,pane,period!=NULL);
            km_free(copy); return ok;
        }
        km_free(copy); at=f->current;
    }
    f->session=at.session; f->place=at.winlink; f->pane=at.pane;
    f->window=at.winlink?at.winlink->window:NULL;
    /* Somewhere in the current session is not a wish for its index. */
    f->index=f->place && !(f->flags&KM_FIND_WINDOW_INDEX)?f->place->index:-1;
    return true;
}
static bool resolve(KmItem *item, const char *text, KmTargetType type, unsigned flags, KmScope *out, int *index) {
    if(flags&KM_FIND_CANFAIL) flags|=KM_FIND_QUIET;
    Find f={.flags=flags,.index=-1};
    bool ok=find(&f,item,text,type);
    *out=(KmScope){.session=f.session,.winlink=f.place,.pane=f.pane};
    if(index) *index=f.index;
    if(ok) return true;
    if(flags&KM_FIND_CANFAIL) return true; /* with whatever was found */
    *out=(KmScope){0}; return false;
}
bool km_target_find(KmItem *item, const char *text, KmTargetType type, unsigned flags, KmScope *out) {
    return resolve(item,text,type,flags,out,NULL);
}
bool km_target_window_index(KmItem *item, const char *text, KmScope *out, int *index) {
    return resolve(item,text,KM_TARGET_WINDOW,KM_FIND_WINDOW_INDEX,out,index);
}

/* ---- Clients */
static KmClient *current_client(KmItem *item, bool quiet) {
    KmClient *client=item?item->client:NULL,*found=NULL;
    if(client && client->session) return client;
    KmPane *pane=inside_pane(client);
    KmSession *session=best_session(pane?pane->window:NULL,0);
    if(session) found=km_target_best_client(session);
    if(!found && item && !quiet) km_item_error(item,"no current client");
    return found;
}
KmClient *km_target_client(KmItem *item, const char *text, bool quiet) {
    if(!text) return current_client(item,quiet);
    size_t length=strlen(text);
    if(length && text[length-1]==':') --length;
    char *name=km_strndup(text,length); KmClient *found=NULL;
    for(size_t i=0;i<km_server.clients.count && !found;++i) {
        KmClient *client=km_server.clients.items[i]; const char *tty=client->ttyname;
        if(!client->session) continue;
        if((client->name && !strcmp(name,client->name)) ||
           (tty && *tty && (!strcmp(name,tty) || (!strncmp(tty,"/dev/",5) && !strcmp(name,tty+5))))) found=client;
    }
    if(!found && !quiet) km_item_error(item,"can't find client: %s",name);
    km_free(name); return found;
}
