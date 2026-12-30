/* SPDX-License-Identifier: ISC */
/* The rules, and the texts for the log, are those of format.c in tmux 3.8a:
 *
 * Copyright (c) 2011 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#define _GNU_SOURCE /* localtime_r */
#include "format.h"
#include "args.h"
#include "colour.h"
#include "environ.h"
#include "format_text.h"
#include "options.h"
#include "style.h"
#include "utf8.h"
#include <libgen.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

enum { MAX_DEPTH=100, MAX_TIME=100 /* ms, for one text with all that is in it */, MAX_PAUSE=20 /* ms */, TIME_CHECK=10000 /* loops */,
       MAX_WIDTH=10000, MAX_REPEAT=10000, MAX_REPEAT_SIZE=65536, MAX_DIGITS=100, CYCLE_PERIOD=100 /* ms */ };

static const KmFormatHost none; static const KmFormatHost *host=&none;
void km_format_host(const KmFormatHost *h) { host=h?h:&none; }

/* Variables. */
typedef struct { char *name,*value; int64_t time; /* if not 0, instead of the value */ } Variable;
typedef struct { Variable *items; size_t count; } Variables; /* by name */
struct KmFormat {
    KmScope scope; KmClient *client; unsigned flags; char kind;
    Variables own,merged; const Variables *inherited; /* what a loop gets from the format around it */
    void (*print)(void *, const char *); void *print_data;
    const char *only;            /* the one variable that is wanted, or NULL */
};
static Variable *variable_find(const Variables *v, const char *name, size_t *at) {
    size_t low=0,high=v->count;
    while(low<high) {
        size_t middle=(low+high)/2; int c=strcmp(v->items[middle].name,name);
        if(!c) return &v->items[middle];
        if(c<0) low=middle+1; else high=middle;
    }
    if(at) *at=low;
    return NULL;
}
static void variable_set(Variables *v, const char *name, char *takes, int64_t time) {
    size_t at; Variable *old=variable_find(v,name,&at);
    if(!old) {
        v->items=km_realloc(v->items,v->count+1,sizeof *v->items);
        memmove(v->items+at+1,v->items+at,(v->count++-at)*sizeof *v->items);
        old=&v->items[at]; old->name=km_strdup(name);
    } else km_free(old->value);
    old->value=takes; old->time=time;
}
static void variables_free(Variables *v) {
    for(size_t i=0;i<v->count;++i) { km_free(v->items[i].name); km_free(v->items[i].value); }
    km_free(v->items);
}
static const Variable *extra(const KmFormat *f, const char *name) {
    const Variable *v=variable_find(&f->own,name,NULL);
    if(!v) v=variable_find(&f->merged,name,NULL);
    return v || !f->inherited?v:variable_find(f->inherited,name,NULL);
}

KmFormat *km_format_new(const KmScope *scope) {
    KmFormat *f=km_alloc(sizeof *f);
    if(scope) { f->scope=*scope; f->client=scope->client; }
    return f;
}
void km_format_set_buffer(KmFormat *f, const struct KmBuffer *buffer) { f->scope.buffer=buffer; }
void km_format_free(KmFormat *f) {
    if(!f) return;
    variables_free(&f->own); variables_free(&f->merged); km_free(f);
}
void km_format_set_flags(KmFormat *f, unsigned flags) { f->flags|=flags; }
void km_format_no_jobs(KmFormat *f) { f->flags|=KM_FORMAT_NO_JOBS; }
void km_format_set_kind(KmFormat *f, char kind) { f->kind=kind; }
void km_format_set_client(KmFormat *f, KmClient *client) { f->client=client; }
void km_format_on_log(KmFormat *f, void (*print)(void *, const char *), void *data) { f->print=print; f->print_data=data; }
void km_format_add(KmFormat *f, const char *name, const char *value, ...) {
    va_list values; if(!km_format_wants(f,name)) return;
    va_start(values,value); variable_set(&f->own,name,km_vprintf(value,values),0); va_end(values);
}
void km_format_add_time(KmFormat *f, const char *name, int64_t seconds) {
    variable_set(&f->own,name,seconds?NULL:km_strdup("0"),seconds);
}
static void copy_all(Variables *to, const Variables *from) {
    for(size_t i=0;i<from->count;++i) {
        const Variable *v=&from->items[i];
        variable_set(to,v->name,v->value?km_strdup(v->value):NULL,v->time);
    }
}
void km_format_merge(KmFormat *f, const KmFormat *from) {
    if(!from) return;
    if(from->inherited) copy_all(&f->merged,from->inherited);
    copy_all(&f->merged,&from->merged); copy_all(&f->merged,&from->own);
}
static char *variable_text(const Variable *v) {
    return v->time?km_printf("%lld",(long long)v->time):km_strdup(v->value);
}
void km_format_each(const KmFormat *f, void (*visit)(void *, const char *, const char *), void *data) {
    Variables all={0};
    if(f->inherited) copy_all(&all,f->inherited);
    copy_all(&all,&f->merged); copy_all(&all,&f->own);
    for(size_t i=0;i<all.count;++i) {
        char *text=variable_text(&all.items[i]); visit(data,all.items[i].name,text); km_free(text);
    }
    variables_free(&all);
}
bool km_format_true(const char *text) { return text && *text && strcmp(text,"0"); }

/* One expansion, and what is inside it. */
enum { EXPAND_TIME=1, EXPAND_NO_JOBS=2, EXPAND_NO_CYCLE=4 };
typedef struct { uint64_t last,used,work; } Clock; /* shared by all that is in one text */
typedef struct { KmFormat *format; Clock *clock; unsigned flags,depth; uint64_t start; bool have_time; struct tm time; } State;
static char *expand(State *, const char *);

static bool logging(const State *s) { return s->format->print || km_log_level()>0; }
static void KM_PRINTF(2,3) say(const State *s, const char *format, ...) {
    va_list values;
    if(!logging(s)) return;
    va_start(values,format);
    char *text=km_vprintf(format,values); va_end(values);
    km_log("format: %s",text);
    if(s->format->print) {
        /* The depth shows as spaces, up to ten. */
        char *line=km_printf("#%*s%s",s->depth<10?(int)s->depth:10,"",text);
        s->format->print(s->format->print_data,line); km_free(line);
    }
    km_free(text);
}
/* False if it takes too long. With a counter it looks at the clock only now and then. */
static bool in_time(const State *s, unsigned *counter) {
    if(counter && ++*counter%TIME_CHECK) return true;
    /* tmux takes all the time that has passed. But on a busy machine the server may only have had to wait, and that would
     * leave an empty status line. So a long pause between two looks counts little, and then only what the server did
     * itself. That alone is not enough: in a virtual machine the time that the host took counts as its work. */
    Clock *k=s->clock; uint64_t now=km_now_ms(),pause=now-k->last; k->last=now; k->used+=pause<MAX_PAUSE?pause:MAX_PAUSE;
    if(k->used<MAX_TIME) return true;
    uint64_t used=km_work_ms()-k->work;
    if(used<MAX_TIME) return true;
    say(s,"reached time limit (%llu)",(unsigned long long)used);
    return false;
}
static bool escapes(char c) { return c && strchr(",#{}:",c); } /* what can follow a # as itself */

/* Text parts. */
static const char *skip(const State *s, const char *text, const char *end) {
    int depth=0; unsigned counter=0;
    if(s && !in_time(s,NULL)) return NULL;
    for(;*text;++text) {
        if(s && !in_time(s,&counter)) return NULL;
        /* Inside #{} nothing else counts, and formats are mostly that. */
        if(depth) { text+=strcspn(text,"#}"); if(!*text) break; }
        if(*text=='#' && text[1]=='{') ++depth;
        if(*text=='#' && escapes(text[1])) { ++text; continue; }
        if(*text=='}') --depth;
        if(!depth && strchr(end,*text)) return text;
    }
    return NULL;
}
const char *km_format_skip(const char *text, const char *end) { return skip(NULL,text,end); }
/* "#," becomes "," and so on, but not inside #{}. */
static char *unescape(const State *s, const char *text, size_t n) {
    KmBuf out={0}; int depth=0; unsigned counter=0;
    for(size_t i=0;i<n;++i) {
        if(!in_time(s,&counter)) { km_buf_free(&out); return km_strdup(""); }
        bool more=i+1<n;
        if(text[i]=='#' && more && text[i+1]=='{') ++depth;
        if(!depth && text[i]=='#' && more && escapes(text[i+1])) { km_buf_add_byte(&out,(uint8_t)text[++i]); continue; }
        if(text[i]=='}') --depth;
        km_buf_add_byte(&out,(uint8_t)text[i]);
    }
    return km_buf_take(&out);
}
/* The # of each escape goes away, for the format of a time. */
static char *strip(const State *s, const char *text) {
    KmBuf out={0}; int depth=0; unsigned counter=0;
    for(;*text;++text) {
        if(!in_time(s,&counter)) { km_buf_free(&out); return km_strdup(""); }
        if(*text=='#' && text[1]=='{') ++depth;
        /* strchr() finds the end of the text too, so a # there also goes. */
        if(*text=='#' && strchr(",#{}:",text[1])) { if(depth) km_buf_add_byte(&out,'#'); continue; }
        if(*text=='}') --depth;
        km_buf_add_byte(&out,(uint8_t)*text);
    }
    return km_buf_take(&out);
}
static char *expand_part(State *s, const char *text, size_t n) {
    char *part=km_strndup(text,n),*out=expand(s,part);
    km_free(part);
    return out;
}
/* "left,right". */
static bool choose(State *s, const char *text, char **left, char **right, bool expanded) {
    const char *comma=skip(s,text,",");
    if(!comma) return false;
    *left=expanded?expand_part(s,text,(size_t)(comma-text)):km_strndup(text,(size_t)(comma-text));
    *right=expanded?expand(s,comma+1):km_strdup(comma+1);
    return true;
}

/* Modifiers. */
typedef struct { char name[3]; unsigned count; char **arguments; } Modifier;
typedef struct { Modifier *items; size_t count; } Modifiers;
static void modifier_add(Modifiers *m, const char *name, size_t size, char **takes, unsigned count) {
    m->items=km_realloc(m->items,m->count+1,sizeof *m->items);
    Modifier *new=&m->items[m->count++];
    *new=(Modifier){.count=count,.arguments=takes};
    memcpy(new->name,name,size);
}
static void modifiers_free(Modifiers *m) {
    for(size_t i=0;i<m->count;++i) {
        for(unsigned j=0;j<m->items[i].count;++j) km_free(m->items[i].arguments[j]);
        km_free(m->items[i].arguments);
    }
    km_free(m->items); *m=(Modifiers){0};
}
static bool ends(char c) { return c==';' || c==':'; }
static bool punctuation(char c) { return c>' ' && c<0x7f && !(c>='0' && c<='9') && !((c|32)>='a' && (c|32)<='z'); }
static char *argument(State *s, const char *text, size_t n) {
    char *raw=unescape(s,text,n),*out=expand(s,raw);
    km_free(raw);
    return out;
}
/* Modifiers are separated by ; and end with a colon: "l", "=10", "=/10/...", "s/a/b/i", "==".
 * Without a colon the text has none. */
static Modifiers modifiers_parse(State *s, const char **text) {
    static const char pairs[][3]={"||","&&","!!","!=","==","<=",">="};
    const char *at=*text,*end; Modifiers list={0};
    while(*at && *at!=':') {
        if(*at==';') ++at;
        if(!*at) break;
        if(strchr("labdnwETSWPOVL!<>A",*at) && ends(at[1])) { modifier_add(&list,at++,1,NULL,0); continue; }
        size_t pair=0;
        while(pair<KM_COUNT(pairs) && strncmp(pairs[pair],at,2)) ++pair;
        if(pair<KM_COUNT(pairs) && ends(at[2])) { modifier_add(&list,at,2,NULL,0); at+=2; continue; }
        if(!strchr("ImCLNPSOVst=pReqWcA",*at)) break;
        if(ends(at[1])) { modifier_add(&list,at++,1,NULL,0); continue; }
        const char *name=at; char **arguments=NULL; unsigned count=0;
        if(!punctuation(at[1]) || at[1]=='-') { /* one argument as it is */
            if(!(end=skip(s,at+1,":;"))) break;
            arguments=km_alloc(sizeof *arguments); arguments[count++]=argument(s,at+1,(size_t)(end-at-1));
            modifier_add(&list,name,1,arguments,count); at=end;
            continue;
        }
        const char last[]={at[1],';',':',0};
        ++at;
        do {
            if(*at==*last && ends(at[1])) { ++at; break; }
            if(!(end=skip(s,at+1,last))) break;
            ++at;
            arguments=km_realloc(arguments,count+1,sizeof *arguments);
            arguments[count++]=argument(s,at,(size_t)(end-at));
            at=end;
        } while(!ends(*at));
        modifier_add(&list,name,1,arguments,count);
    }
    if(*at==':') *text=at+1; else modifiers_free(&list);
    return list;
}

/* What the modifiers of one #{} ask for. */
typedef struct {
    bool literal,character,base,directory,length,width,expand,expand_time,invert,truth,repeat;
    bool colour,colour_fg,colour_bg,capability,feature,environment; char name_exists;
    bool quote_shell,quote_single,quote_style,quote_argument;
    bool time; char time_kind; char *time_format;
    const char *loops[6]; /* flags of each loop that is there, in the order of loop_kinds */
    unsigned cycle; int64_t limit,pad; const char *marker;
    const Modifier *compare,*search,*calculate,*logic;
} Wanted;
static const char loop_kinds[]="SWPLOV"; /* the first of them counts */
static int64_t number(const char *text, int64_t low, int64_t high, int64_t otherwise) {
    int64_t n; const char *why;
    return km_number(text,low,high,&n,&why)?n:otherwise;
}
static void want(Wanted *w, const Modifier *m, State *s) {
    const char *flags=m->count?m->arguments[0]:"";
#define FLAG(c) (strchr(flags,c)!=NULL)
    if(m->name[1]) {
        if(!strcmp(m->name,"||") || !strcmp(m->name,"&&")) w->logic=m;
        else if(!strcmp(m->name,"!!")) w->truth=true;
        else w->compare=m;
        return;
    }
    switch(*m->name) {
        case 'm': case '<': case '>': w->compare=m; break;
        case '!': w->invert=true; break;
        case 'C': w->search=m; break;
        case '=':
            if(!m->count) break;
            w->limit=number(flags,-MAX_WIDTH,MAX_WIDTH,0);
            if(m->count>1) w->marker=m->arguments[1];
            break;
        case 'p': if(m->count) w->pad=number(flags,-MAX_WIDTH,MAX_WIDTH,0); break;
        case 'A': w->cycle=m->count?(unsigned)number(flags,1,100,1):w->cycle?w->cycle:1; break;
        case 'w': w->width=true; break;
        case 'n': w->length=true; break;
        case 'e': if(m->count>=1 && m->count<=3) w->calculate=m; break;
        case 'l': w->literal=true; break;
        case 'a': w->character=true; break;
        case 'b': w->base=true; break;
        case 'd': w->directory=true; break;
        case 'c': w->colour=true; w->colour_fg|=FLAG('f'); w->colour_bg|=FLAG('b'); break;
        case 'I': w->feature|=FLAG('f'); w->capability|=FLAG('c'); w->environment|=FLAG('e'); break;
        case 't':
            w->time=true;
            if(FLAG('p')) w->time_kind='p';
            else if(FLAG('r')) { if(w->time_kind!='p') w->time_kind='r'; }
            else if(FLAG('d')) { if(!w->time_kind) w->time_kind='d'; }
            else if(m->count>1 && FLAG('f')) { km_free(w->time_format); w->time_format=strip(s,m->arguments[1]); }
            break;
        case 'q':
            if(!m->count) w->quote_shell=true;
            else if(FLAG('s')) w->quote_single=true;
            else if(FLAG('e') || FLAG('h')) w->quote_style=true;
            else if(FLAG('a')) w->quote_argument=true;
            break;
        case 'E': w->expand=true; break;
        case 'T': w->expand_time=true; break;
        case 'N':
            if(!m->count || FLAG('w')) w->name_exists='w';
            else if(FLAG('s') && !w->name_exists) w->name_exists='s';
            break;
        case 'R': w->repeat=true; break;
        default: {
            const char *kind=strchr(loop_kinds,*m->name);
            if(kind) w->loops[kind-loop_kinds]=(*kind=='O' || *kind=='V') && m->count!=1?"":flags;
        }
    }
#undef FLAG
}

/* Looks for a name. False if there is none, or it has no value. */
static bool find_raw(const KmFormat *f, const char *name, bool environment, char **text, int64_t *time) {
    static const char sets[]="vpwWsS";
    *text=NULL; *time=0;
    bool option=host->options && km_options_may_have(name);
    for(const char *kind=sets;*kind && option;++kind) {
        const KmOptions *options=host->options(&f->scope,*kind);
        if(options && (*text=km_options_text(options,name))) return true;
    }
    bool is_time=false;
    if(host->variable && (*text=host->variable(&f->scope,name,&is_time))) {
        if(is_time) {
            *time=number(*text,INT64_MIN,INT64_MAX,0); km_free(*text); *text=NULL;
        }
        return *text || *time;
    }
    if(host->known && host->known(name)) return false;
    const Variable *v=extra(f,name);
    if(v) { *time=v->time; if(!v->time) *text=km_strdup(v->value); return true; }
    if(!environment || !host->environment) return false;
    for(const char *kind="sg";*kind;++kind) {
        const KmEnviron *environ_=host->environment(&f->scope,*kind); const char *value; bool hidden;
        /* A variable that a session has unset hides the global one. */
        if(environ_ && km_environ_find(environ_,name,&value,&hidden)) {
            if(value) *text=km_strdup(value);
            return value!=NULL;
        }
    }
    return false;
}
static char *time_text(const Wanted *w, int64_t when) {
    time_t t=(time_t)when; struct tm tm; char text[512];
    switch(w->time_kind) {
        case 'r': return km_format_relative_time(when);
        case 'd': return km_printf("%lld",(long long)(km_time()-when));
        case 'p': return km_format_pretty_time(when,false);
    }
    if(!w->time_format) return km_format_full_time(when);
    return localtime_r(&t,&tm)?km_strdup(strftime(text,sizeof text,w->time_format,&tm)?text:""):NULL;
}
static char *change(char *takes, char *(*f)(const char *)) { char *out=f(takes); km_free(takes); return out; }
static char *base_name(const char *path) {
    char *copy=km_strdup(path),*out=km_strdup(basename(copy));
    km_free(copy);
    return out;
}
static char *directory(const char *path) {
    char *copy=km_strdup(path),*out=km_strdup(dirname(copy));
    km_free(copy);
    return out;
}
void km_format_only(KmFormat *f, const char *name) { f->only=name; }
bool km_format_wants(const KmFormat *f, const char *name) { return !f->only || !strcmp(f->only,name); }
const char *km_format_added(const KmFormat *f, const char *name) { const Variable *v=extra(f,name); return v?v->value:NULL; }
static char *find(const KmFormat *f, const char *name, const Wanted *w) {
    char *text; int64_t when;
    if(!find_raw(f,name,!w->time,&text,&when)) return NULL;
    if(w->time) {
        if(!when && text) when=number(text,0,INT64_MAX,0);
        km_free(text);
        return when?time_text(w,when):NULL;
    }
    if(when) text=km_printf("%lld",(long long)when);
    if(w->base) text=change(text,base_name);
    if(w->directory) text=change(text,directory);
    if(w->quote_shell) text=change(text,km_format_quote_shell);
    if(w->quote_single) text=change(text,km_format_quote_single);
    if(w->quote_style) text=change(text,km_format_quote_style);
    if(w->quote_argument) text=change(text,km_quote);
    return text;
}

/* Loops. */
typedef struct { KmScope *scopes; bool *active; size_t count; } Places;
static void place_add(void *data, const KmScope *scope, bool active) {
    Places *p=data;
    p->scopes=km_realloc(p->scopes,p->count+1,sizeof *p->scopes);
    p->active=km_realloc(p->active,p->count+1,sizeof *p->active);
    p->scopes[p->count]=*scope; p->active[p->count++]=active;
}
/* A format for one turn of a loop. */
static KmFormat *turn(const State *s, const KmScope *scope, size_t index, bool last) {
    const KmFormat *from=s->format; KmFormat *f=km_format_new(scope);
    f->client=from->client; f->flags=from->flags; f->print=from->print; f->print_data=from->print_data;
    f->inherited=from->inherited?from->inherited:&from->merged;
    km_format_add(f,"loop_index","%zu",index); km_format_add(f,"loop_last_flag","%d",last);
    return f;
}
static void turn_end(const State *s, KmBuf *out, KmFormat *f, const char *text) {
    State inside=*s; inside.format=f;
    char *part=expand(&inside,text);
    km_buf_add_string(out,part); km_free(part); km_format_free(f);
}
typedef struct { KmFormat *format; const char *prefix; } Neighbour;
static void add_user_option(void *data, KmOption *o) {
    const Neighbour *n=data;
    if(*km_option_name(o)!='@') return;
    char *name=km_printf("%s_%s",n->prefix,km_option_name(o)),*value=km_option_text(o,NULL,true);
    km_format_add(n->format,name,"%s",value); km_free(name); km_free(value);
}
static void add_neighbour(KmFormat *f, const char *prefix, const Places *all, size_t i) {
    const KmScope *scope=&all->scopes[i]; bool is_time; Neighbour n={f,prefix};
    char *index=host->variable?host->variable(scope,"window_index",&is_time):NULL,*name=km_printf("%s_window_index",prefix);
    if(index) km_format_add(f,name,"%s",index);
    km_free(index); km_free(name);
    name=km_printf("%s_window_active",prefix); km_format_add(f,name,"%d",all->active[i]); km_free(name);
    const KmOptions *options=host->options?host->options(scope,'w'):NULL;
    if(options) km_options_each(options,add_user_option,&n);
}
static void say_place(const State *s, char kind, const KmScope *scope) {
    static const char *const texts[]={"session loop: ","window loop: ","pane loop: ","client loop: "};
    static const char *const names[][2]={{"session_id"},{"window_index","window_id"},{"pane_id"},{"client_name"}};
    size_t i=(size_t)(strchr(loop_kinds,kind)-loop_kinds); char *id[2]={0}; bool is_time;
    if(!logging(s) || !host->variable) return;
    for(size_t j=0;j<2 && names[i][j];++j) id[j]=host->variable(scope,names[i][j],&is_time);
    say(s,"%s%s%s%s",texts[i],id[0]?id[0]:"",id[1]?" ":"",id[1]?id[1]:"");
    km_free(id[0]); km_free(id[1]);
}
static char *loop_places(State *s, char kind, const char *flags, const char *text) {
    const KmScope *scope=&s->format->scope; Places all={0}; KmBuf out={0}; char *every=NULL,*active=NULL;
    if(kind=='W' && !scope->session) { say(s,"window loop but no session"); return NULL; }
    if(kind=='P' && !scope->winlink && !scope->pane) { say(s,"pane loop but no window"); return NULL; }
    if(kind=='L' || !choose(s,text,&every,&active,false)) every=km_strdup(text);
    if(host->loop) host->loop(scope,kind,flags,place_add,&all);
    for(size_t i=0;i<all.count;++i) {
        say_place(s,kind,&all.scopes[i]);
        KmFormat *f=turn(s,&all.scopes[i],i,i+1==all.count);
        if(kind=='W') {
            f->kind='W';
            km_format_add(f,"window_after_active","%d",i>0 && all.active[i-1]);
            km_format_add(f,"window_before_active","%d",i+1<all.count && all.active[i+1]);
            if(i+1<all.count) add_neighbour(f,"next",&all,i+1);
            if(i>0) add_neighbour(f,"prev",&all,i-1);
        } else if(kind=='P') f->kind='P';
        else if(kind=='L') f->client=all.scopes[i].client;
        turn_end(s,&out,f,active && all.active[i]?active:every);
    }
    km_free(every); km_free(active); km_free(all.scopes); km_free(all.active);
    return km_buf_take(&out);
}
static void option_add(void *data, KmOption *o) { km_list_add(data,o); }
static char *loop_options(State *s, const char *flags, const char *text) {
    const KmScope *scope=&s->format->scope; KmList all={0}; KmBuf out={0}; size_t index=0; char kind=0;
    if(!*flags) flags="s";
    bool global=strchr(flags,'g')!=NULL;
    if(strchr(flags,'v')) kind='v';
    else if(strchr(flags,'w')) kind=global?'W':'w';
    else if(strchr(flags,'s')) kind=global?'S':'s';
    else if(strchr(flags,'p')) kind=global?0:'p';
    else if(global) kind='S';
    const KmOptions *options=kind && host->options?host->options(scope,kind):NULL;
    if(options) km_options_each(options,option_add,&all);
    for(size_t i=0;i<all.count;++i) {
        const KmOption *o=all.items[i]; const KmOptionEntry *entry=km_option_entry(o); unsigned count=0;
        bool array=entry && entry->flags&KM_OPTION_ARRAY; const char *key=NULL,*name=km_option_name(o);
        while((key=km_option_next(o,key))) ++count;
        const char *first=key=km_option_next(o,NULL);
        do {
            const char *next=key?km_option_next(o,key):NULL;
            if(key) say(s,"option loop: %s[%s]",name,key); else say(s,"option loop: %s",name);
            KmFormat *f=turn(s,scope,index++,!next && i+1==all.count);
            char *value=km_option_text(o,key,false);
            km_format_add(f,"option_name","%s",name); km_format_add(f,"option_value","%s",value); km_free(value);
            km_format_add(f,"option_is_array","%d",array);
            km_format_add(f,"option_array_key","%s",key?key:""); km_format_add(f,"option_array_index","%s",key?key:"");
            km_format_add(f,"option_array_first","%d",key?key==first:array);
            km_format_add(f,"option_array_last","%d",key?!next:array);
            km_format_add(f,"option_array_count","%u",count);
            km_format_add(f,"option_is_hook","%d",entry && entry->flags&KM_OPTION_HOOK);
            km_format_add(f,"option_is_user","%d",!entry);
            turn_end(s,&out,f,text);
            key=next;
        } while(key);
    }
    km_list_free(&all);
    return km_buf_take(&out);
}
typedef struct { const char *name,*value; bool hidden; } Pair;
typedef struct { Pair *items; size_t count; } Pairs;
static void pair_add(void *data, const char *name, const char *value, bool hidden) {
    Pairs *p=data;
    p->items=km_realloc(p->items,p->count+1,sizeof *p->items);
    p->items[p->count++]=(Pair){name,value,hidden};
}
static char *loop_environment(State *s, const char *flags, const char *text) {
    KmScope scope=s->format->scope; Pairs all={0}; KmBuf out={0};
    char kind=!*flags || !strcmp(flags,"s")?'s':!strcmp(flags,"g")?'g':!strcmp(flags,"c")?'c':0;
    if(kind=='c') scope.client=s->format->client;
    const KmEnviron *environ_=kind && host->environment?host->environment(&scope,kind):NULL;
    if(environ_) km_environ_each(environ_,pair_add,&all);
    for(size_t i=0;i<all.count;++i) {
        const Pair *p=&all.items[i];
        say(s,"environment loop: %s",p->name);
        KmFormat *f=turn(s,&s->format->scope,i,i+1==all.count);
        km_format_add(f,"environ_name","%s",p->name); km_format_add(f,"environ_value","%s",p->value?p->value:"");
        km_format_add(f,"environ_hidden","%d",p->hidden); km_format_add(f,"environ_removed","%d",!p->value);
        turn_end(s,&out,f,text);
    }
    km_free(all.items);
    return km_buf_take(&out);
}

/* Operators. */
static char *truth(bool b) { return km_strdup(b?"1":"0"); }
static bool is_true(State *s, const char *text) {
    char *out=expand(s,text); bool result=km_format_true(out);
    km_free(out);
    return result;
}
/* && and ||, up to the first operand that decides. */
static char *logic(State *s, const char *text, bool all) {
    for(;;) {
        const char *comma=skip(s,text,",");
        char *part=expand_part(s,text,comma?(size_t)(comma-text):strlen(text)); bool result=km_format_true(part);
        say(s,"operator %s has operand: %s",all?"&&":"||",part); km_free(part);
        if(result!=all || !comma) return truth(result);
        text=comma+1;
    }
}
static char *compare(State *s, const Modifier *m, const char *text) {
    char *left,*right,*result=NULL;
    if(!choose(s,text,&left,&right,true)) { say(s,"compare %s syntax error: %s",m->name,text); return NULL; }
    say(s,"compare %s left is: %s",m->name,left); say(s,"compare %s right is: %s",m->name,right);
    int c=strcmp(left,right);
    if(*m->name=='m') result=km_format_match(m->count?m->arguments[0]:"",left,right);
    else if(*m->name=='=') result=truth(!c);
    else if(*m->name=='!') result=truth(c);
    else if(*m->name=='<') result=truth(c<0 || (m->name[1] && !c));
    else result=truth(c>0 || (m->name[1] && !c));
    km_free(left); km_free(right);
    return result;
}
/* "?condition,value,condition,value,otherwise", without the ?. */
static char *condition(State *s, const char *text, const Wanted *w) {
    for(const char *at=text;;) {
        const char *comma=skip(s,at,",");
        if(!comma) { say(s,"no condition matched in '%s'; using last arg",text); return expand(s,at); }
        char *test=km_strndup(at,(size_t)(comma-at)); say(s,"condition is: %s",test);
        char *found=find(s->format,test,w);
        if(found) say(s,"condition '%s' found: %s",test,found);
        else {
            /* Not a name. If there is nothing to expand in it, it is false. */
            found=expand(s,test);
            if(!strcmp(found,test)) { *found=0; say(s,"condition '%s' not found; assuming false",test); }
        }
        bool result=km_format_true(found);
        say(s,"condition '%s' is %s",test,result?"true":"false");
        km_free(found); km_free(test);
        at=comma+1; comma=skip(s,at,",");
        if(result) return comma?expand_part(s,at,(size_t)(comma-at)):expand(s,at);
        if(!comma) { say(s,"no condition matched in '%s'; using empty string",text); return km_strdup(""); }
        at=comma+1;
    }
}
/* A side of a calculation. False if it is not a number. */
static bool side(State *s, const char *name, const char *text, bool real, double *out) {
    char *end;
    *out=strtod(text,&end);
    if(*end) say(s,"expression %s side is invalid: %s",name,text);
    if(!real) *out=km_format_whole(*out);
    return !*end;
}
static char *calculate(State *s, const Modifier *m, const char *text) {
    char *left=NULL,*right=NULL,*result=NULL; const char *why; double a,b; int operator=km_format_operator(m->arguments[0]);
    bool real=m->count>=2 && strchr(m->arguments[1],'f'); int64_t digits=real?2:0;
    if(operator<0) say(s,"expression has no valid operator: '%s'",m->arguments[0]);
    else if(m->count>=3 && !km_number(m->arguments[2],-MAX_DIGITS,MAX_DIGITS,&digits,&why))
        say(s,"expression precision %s: %s",why,m->arguments[2]);
    else if(!choose(s,text,&left,&right,true)) say(s,"expression syntax error");
    else if(side(s,"left",left,real,&a) && side(s,"right",right,real,&b)) {
        say(s,"expression left side is: %.*f",(int)digits,a); say(s,"expression right side is: %.*f",(int)digits,b);
        a=km_format_calculate(operator,a,b); result=km_printf("%.*f",(int)digits,real?a:km_format_whole(a));
        say(s,"expression result is %s",result);
    }
    km_free(left); km_free(right);
    return result?result:km_strdup("");
}
static char *repeat(State *s, const char *text) {
    char *left,*right; KmBuf out={0};
    if(!choose(s,text,&left,&right,true)) { say(s,"repeat syntax error: %s",text); return NULL; }
    int64_t times=number(right,1,MAX_REPEAT,0); size_t n=strlen(left);
    if(n && times>(int64_t)(MAX_REPEAT_SIZE/n)) { say(s,"repeat is too long: %s",text); times=0; }
    while(times-->0) km_buf_add(&out,left,n);
    km_free(left); km_free(right);
    return km_buf_take(&out);
}

/* One of several texts, a different one every 100 ms. */
static char *cycle(State *s, const char *text, unsigned count) {
    /* Not inside #(), which would run again each time. */
    if(!(s->format->flags&KM_FORMAT_STATUS) || s->flags&EXPAND_NO_CYCLE) return km_strdup("");
    size_t frames=1;
    for(const char *c=text;*c;++c) frames+=*c==',';
    size_t index=(size_t)(s->start/(count*CYCLE_PERIOD)%frames);
    if(frames>1 && s->format->client && host->animate) host->animate(s->format->client);
    while(index--) text=strchr(text,',')+1;
    return km_strndup(text,strcspn(text,","));
}
static char *colour(State *s, const char *text, const Wanted *w) {
    char *name=expand(s,text),*out=NULL; int32_t c=km_colour_parse(name); bool background=w->colour_bg;
    if(!w->colour_fg && !background) {
        if(c!=KM_COLOUR_NONE && (c=km_colour_to_rgb(c))!=KM_COLOUR_NONE) out=km_printf("%06x",(unsigned)c&0xffffff);
    } else if(!strcasecmp(name,"none")) out=km_strdup("\033[0m");
    else if(c!=KM_COLOUR_NONE) {
        int base=background?40:30;
        if(host->client_colour) c=host->client_colour(&s->format->scope,c);
        if(c==KM_COLOUR_DEFAULT || c==KM_COLOUR_TERMINAL || c&KM_COLOUR_THEME) out=km_printf("\033[%dm",base+9);
        else if(c&KM_COLOUR_RGB) out=km_printf("\033[%d;2;%d;%d;%dm",base+8,c>>16&0xff,c>>8&0xff,c&0xff);
        else if(c&KM_COLOUR_256) out=km_printf("\033[%d;5;%dm",base+8,c&0xff);
        else if(c<8) out=km_printf("\033[%dm",base+c);
        else if(c>=90 && c<=97) out=km_printf("\033[%dm",base+c-30);
    }
    km_free(name);
    return out?out:km_strdup("");
}
static char *terminal(const State *s, const char *name, const Wanted *w) {
    const KmScope *scope=&s->format->scope; const char *value;
    if(!scope->client || !host->attached || !host->attached(scope)) return km_strdup("");
    if(w->environment) {
        const KmEnviron *environ_=host->environment?host->environment(scope,'c'):NULL;
        value=environ_?km_environ_get(environ_,name):NULL;
        return km_strdup(value?value:"");
    }
    return truth(host->terminal && host->terminal(scope,w->feature?'f':'c',name));
}
static char *name_exists(State *s, char kind, const char *text) {
    if(kind=='w' && !s->format->scope.session) { say(s,"window name but no session"); return NULL; }
    char *name=expand(s,text); bool found=host->name_exists && host->name_exists(&s->format->scope,kind,name);
    km_free(name);
    return truth(found);
}
static char *search(State *s, const Modifier *m, const char *text) {
    char *pattern=expand(s,text); const char *flags=m->count?m->arguments[0]:""; unsigned line=0;
    if(!s->format->scope.pane) say(s,"search '%s' but no pane",pattern);
    else {
        bool is_time; char *id=logging(s) && host->variable?host->variable(&s->format->scope,"pane_id",&is_time):NULL;
        say(s,"search '%s' pane %s",pattern,id?id:""); km_free(id);
        if(host->search) line=host->search(&s->format->scope,pattern,strchr(flags,'r')!=NULL,strchr(flags,'i')!=NULL);
    }
    km_free(pattern);
    return km_printf("%u",line);
}

/* The value before the modifiers that change any text. NULL ends the whole expansion. */
static char *value_of(State *s, const char *text, const Wanted *w) {
    char *value;
    if(w->capability || w->feature || w->environment) return terminal(s,text,w);
    if(w->cycle) { value=cycle(s,text,w->cycle); say(s,"cycle '%s' is: %s",text,value); return value; }
    if(w->literal) { say(s,"literal string is '%s'",text); return unescape(s,text,strlen(text)); }
    if(w->character) {
        value=expand(s,text); int64_t c=number(value,32,126,0); km_free(value);
        return c?km_printf("%c",(char)c):km_strdup("");
    }
    if(w->colour) return colour(s,text,w);
    for(size_t i=0;i<KM_COUNT(w->loops);++i) {
        if(!w->loops[i]) continue;
        return loop_kinds[i]=='O'?loop_options(s,w->loops[i],text):loop_kinds[i]=='V'?loop_environment(s,w->loops[i],text):
               loop_places(s,loop_kinds[i],w->loops[i],text);
    }
    if(w->name_exists) return name_exists(s,w->name_exists,text);
    if(w->search) return search(s,w->search,text);
    if(w->repeat) return repeat(s,text);
    if(w->invert) return truth(!is_true(s,text));
    if(w->truth) return truth(is_true(s,text));
    if(w->logic) return logic(s,text,*w->logic->name=='&');
    if(w->compare) return compare(s,w->compare,text);
    if(*text=='?') return condition(s,text+1,w);
    if(w->calculate) return calculate(s,w->calculate,text);
    if(strstr(text,"#{")) { say(s,"expanding inner format '%s'",text); return expand(s,text); }
    if((value=find(s->format,text,w))) { say(s,"format '%s' found: %s",text,value); return value; }
    say(s,"format '%s' not found",text);
    return km_strdup("");
}
/* Cuts to a width and marks that something is missing. */
static char *limited(char *takes, int64_t limit, const char *marker) {
    char *out=limit>0?km_styled_trim_left(takes,(unsigned)limit):km_styled_trim_right(takes,(unsigned)-limit);
    if(marker && strcmp(out,takes)) {
        char *marked=limit>0?km_printf("%s%s",out,marker):km_printf("%s%s",marker,out);
        km_free(out); out=marked;
    }
    km_free(takes);
    return out;
}
/* Puts the value of #{key} into out. False ends the whole expansion. */
static bool replace(State *s, const char *key, size_t n, KmBuf *out) {
    char *copy=km_strndup(key,n),*value,*new; const char *text=copy; Wanted w={0};
    Modifiers list=modifiers_parse(s,&text);
    for(size_t i=0;i<list.count;++i) {
        const Modifier *m=&list.items[i];
        say(s,"modifier %zu is %s",i,m->name);
        for(unsigned j=0;j<m->count;++j) say(s,"modifier %zu argument %u: %s",i,j,m->arguments[j]);
        want(&w,m,s);
    }
    value=value_of(s,text,&w);
    if(!value) say(s,"failed %s",copy);
    else {
        if(w.expand || w.expand_time) {
            State inside=*s;
            if(!w.expand) inside.flags|=EXPAND_TIME;
            new=expand(&inside,value); km_free(value); value=new;
        }
        for(size_t i=0;i<list.count;++i) {
            const Modifier *m=&list.items[i];
            if(strcmp(m->name,"s") || m->count<2) continue;
            char *pattern=expand(s,m->arguments[0]),*with=expand(s,m->arguments[1]);
            new=km_format_substitute(value,pattern,with,m->count>2 && strchr(m->arguments[2],'i')!=NULL);
            say(s,"substitute '%s' to '%s': %s",pattern,with,new);
            km_free(value); value=new; km_free(pattern); km_free(with);
        }
        if(w.limit) { value=limited(value,w.limit,w.marker); say(s,"applied length limit %d: %s",(int)w.limit,value); }
        if(w.pad) {
            new=w.pad>0?km_utf8_pad(value,(unsigned)w.pad):km_utf8_rpad(value,(unsigned)-w.pad);
            km_free(value); value=new; say(s,"applied padding width %d: %s",(int)w.pad,value);
        }
        if(w.length) {
            new=km_printf("%zu",strlen(value)); km_free(value); value=new;
            say(s,"replacing with length: %s",value);
        }
        if(w.width) {
            new=km_printf("%u",km_styled_width(value)); km_free(value); value=new;
            say(s,"replacing with width: %s",value);
        }
        km_buf_add_string(out,value); say(s,"replaced '%s' with '%s'",copy,value);
    }
    bool good=value!=NULL;
    km_free(value); km_free(copy); km_free(w.time_format); modifiers_free(&list);
    return good;
}
static char *job(State *s, const char *command) {
    KmFormat *f=s->format;
    if(f->flags&KM_FORMAT_NO_JOBS || s->flags&EXPAND_NO_JOBS || !host->job) {
        say(s,"#() is disabled");
        return km_strdup("");
    }
    /* Neither the command nor its output may run others, or change all the time. */
    State inside=*s; inside.flags=EXPAND_NO_JOBS|EXPAND_NO_CYCLE;
    char *expanded=expand(&inside,command);
    char *output=host->job(&f->scope,&(KmFormatJob){.command=command,.expanded=expanded,.kind=f->kind,.client=f->client,
        .now=f->flags&KM_FORMAT_NOW,.status=f->flags&KM_FORMAT_STATUS});
    char *result=output?expand(&inside,output):km_strdup("");
    km_free(expanded); km_free(output); say(s,"#() result: %s",result);
    return result;
}
static const char *alias(char c) {
    switch(c) {
        case 'D': return "pane_id"; case 'F': return "window_flags"; case 'H': return "host";
        case 'I': return "window_index"; case 'P': return "pane_index"; case 'S': return "session_name";
        case 'T': return "pane_title"; case 'W': return "window_name"; case 'h': return "host_short";
    }
    return NULL;
}
/* What follows a #. *at is after it; false ends the expansion. */
static bool expand_hash(State *s, const char **at, const char **style_end, KmBuf *out) {
    const char *text=*at,*end; char c=*text++; size_t n;
    if(c=='(') {
        int depth=1;
        for(end=text;*end;++end) { if(*end=='(') ++depth; else if(*end==')' && !--depth) break; }
        if(!*end) return false;
        char *command=km_strndup(text,(size_t)(end-text)); say(s,"found #(): %s",command);
        char *result=job(s,command);
        km_buf_add_string(out,result); km_free(result); km_free(command); *at=end+1;
        return true;
    }
    if(c=='{') {
        if(!(end=skip(s,text-2,"}"))) return false;
        say(s,"found #{}: %.*s",(int)(end-text),text);
        *at=end+1;
        return replace(s,text,(size_t)(end-text),out);
    }
    if(c=='[' || c=='#') {
        /* #s before a [ are for km_styled_draw(), which needs to know if it is a style. */
        n=1+strspn(*at,"#"); end=text-2+n;
        if(*end=='[') {
            *style_end=skip(s,text-2,"]"); say(s,"found #*%zu[",n);
            km_buf_add(out,text-2,n+1); *at=end+1;
            return true;
        }
        for(size_t i=0;i<n/2;++i) km_buf_add_byte(out,'#');
        *at=n%2?end-1:end;
        return true;
    }
    *at=text;
    if(c=='}' || c==',') { say(s,"found #%c",c); km_buf_add_byte(out,(uint8_t)c); return true; }
    const char *name=!*style_end || text>*style_end?alias(c):NULL; /* #F is no name inside #[] */
    if(!name) { km_buf_add_byte(out,'#'); km_buf_add_byte(out,(uint8_t)c); return true; }
    say(s,"found #%c: %s",c,name);
    return replace(s,name,strlen(name),out);
}
static char *expand(State *s, const char *text) {
    char timed[8192]; const char *style_end=NULL; KmBuf out={0};
    if(!*text || !in_time(s,NULL)) return km_strdup("");
    if(s->depth==MAX_DEPTH) { say(s,"reached loop limit (%u)",MAX_DEPTH); return km_strdup(""); }
    ++s->depth;
    say(s,"expanding format: %s",text);
    if(s->flags&EXPAND_TIME && strchr(text,'%')) {
        if(!s->have_time) { time_t now=time(NULL); s->have_time=localtime_r(&now,&s->time)!=NULL; }
        /* Like tmux this stays one level deeper for the rest of the text. */
        if(!strftime(timed,sizeof timed,text,&s->time)) { say(s,"format is too long"); return km_strdup(""); }
        if(strcmp(timed,text)) say(s,"after time expanded: %s",timed);
        text=timed;
    }
    while(*text) {
        size_t n=strcspn(text,"#");
        km_buf_add(&out,text,n); text+=n;
        if(!*text || !*++text || !expand_hash(s,&text,&style_end,&out)) break;
    }
    char *result=km_buf_take(&out);
    say(s,"result is: %s",result);
    --s->depth;
    return result;
}

static char *start(KmFormat *f, const char *text, unsigned flags) {
    uint64_t now=km_now_ms(); Clock clock={.last=now,.work=km_work_ms()}; State s={.format=f,.clock=&clock,.flags=flags,.start=now};
    return text?expand(&s,text):km_strdup("");
}
char *km_format_expand(KmFormat *f, const char *text) { return start(f,text,0); }
char *km_format_expand_time(KmFormat *f, const char *text) { return start(f,text,EXPAND_TIME); }
char *km_format_text(const KmScope *scope, const char *text) {
    KmFormat *f=km_format_new(scope); char *out=km_format_expand(f,text);
    km_format_free(f);
    return out;
}
