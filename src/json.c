/* SPDX-License-Identifier: ISC
 *
 * Follows json.c of tmux 3.8a.
 * Copyright (c) 2026 Dane Jensen <dhcjensen@gmail.com>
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
#include "json.h"
#include <ctype.h>
#include <errno.h>
#include <search.h>
#include <stdlib.h>
#include <string.h>

enum { DEPTH_MAXIMUM=200, CONTEXT=8 }; /* objects in objects; bytes of input in an error */

struct KmJson {
    KmJsonType type;
    char *key,*text;         /* key NULL in an array */
    int64_t number;          /* also a boolean */
    KmJson *first,*last,*next;
    void *keys;              /* tree of the same children, for objects */
};

typedef enum { OPEN_OBJECT, CLOSE_OBJECT, OPEN_ARRAY, CLOSE_ARRAY, COMMA, COLON, QUOTE, VALUE, END } Kind;
typedef struct { Kind kind; size_t offset,length; } Token;
typedef struct {
    const char *text; char **error;
    Token *tokens; size_t count,capacity,at;
    unsigned depth;
} Parser;

static void fail(Parser *p, const char *reason, size_t offset) {
    const char *at=p->text+offset;
    if(!p->error) return;
    if(!*at) { *p->error=km_strdup(reason); return; }
    *p->error=km_printf("%s: %.*s%s",reason,CONTEXT,at,strnlen(at,CONTEXT+1)>CONTEXT?"...":"");
}

/* Tokens. The whole text is split before any of it is parsed, so an error here comes first. */

static bool is_escape(const char *s, size_t *length) {
    if(*s && strchr("\"\\/bfnrt",*s)) { *length=1; return true; }
    if(*s!='u') return false;
    for(int i=1;i<=4;++i) if(!isxdigit((unsigned char)s[i])) return false;
    *length=5; return true;
}
static size_t string_length(const char *s) {
    size_t n=0,escape;
    while(s[n]!='"') {
        if((unsigned char)s[n]<0x20) return 0;
        if(s[n++]!='\\') continue;
        if(!is_escape(s+n,&escape)) return 0;
        n+=escape;
    }
    return n;
}
static size_t word_length(const char *s) {
    size_t n=0;
    do { if(!s[n++]) return 0; } while(!strchr("]},",s[n]) && !isspace((unsigned char)s[n]));
    return s[n]?n:0;
}
static bool add_token(Parser *p, Kind kind, size_t offset, size_t length) {
    if(p->count==p->capacity) {
        p->capacity=p->capacity?p->capacity*2:256;
        p->tokens=km_realloc(p->tokens,p->capacity,sizeof(*p->tokens));
    }
    p->tokens[p->count++]=(Token){kind,offset,length};
    return true;
}
static bool split_tokens(Parser *p) {
    static const char marks[]="{}[],:\"";
    bool quoted=false; size_t at=0,last=0;
    while(p->text[at]) {
        const char *s=p->text+at,*mark=strchr(marks,*s);
        if(!quoted && strchr(" \t\n\r",*s)) { last=at++; continue; }
        last=at;
        Kind kind=mark && (!quoted || *s=='"')?(Kind)(mark-marks):VALUE;
        size_t length=1;
        if(kind==VALUE) {
            Kind before=p->count?p->tokens[p->count-1].kind:END;
            length=before==QUOTE?string_length(s):before==COLON?word_length(s):0;
            if(!length) { fail(p,"tokenization error",at); return false; }
        }
        add_token(p,kind,at,length);
        if(kind==QUOTE) quoted=!quoted;
        at+=length;
    }
    return add_token(p,END,last,0);
}

/* Values. Each function starts at the first token of its value and ends after the last. */

static KmJson *new_node(KmJsonType type) { KmJson *j=km_alloc(sizeof(*j)); j->type=type; return j; }
static void keep_node(void *node) { (void)node; }
void km_json_free(KmJson *j) {
    if(!j) return;
    if(j->keys) tdestroy(j->keys,keep_node);
    for(KmJson *child=j->first,*next;child;child=next) { next=child->next; km_json_free(child); }
    km_free(j->key); km_free(j->text); km_free(j);
}
static int compare_keys(const void *a, const void *b) {
    return strcmp(((const KmJson *)a)->key,((const KmJson *)b)->key);
}
static void add_child(KmJson *parent, KmJson *child) {
    if(parent->last) parent->last->next=child; else parent->first=child;
    parent->last=child;
    if(parent->type==KM_JSON_OBJECT && !tsearch(child,&parent->keys,compare_keys)) km_fatal("out of memory");
}
static const Token *here(const Parser *p) { return &p->tokens[p->at]; }
static char *parse_quoted(Parser *p, const char *problem) {
    const Token *t=here(p);
    /* The last token is END, so this stops before the end of the list. */
    if(t[0].kind!=QUOTE || t[1].kind!=VALUE || t[2].kind!=QUOTE) { fail(p,problem,t->offset); return NULL; }
    p->at+=3;
    return km_strndup(p->text+t[1].offset,t[1].length);
}
static KmJson *parse_word(Parser *p) {
    const Token *t=here(p); const char *s=p->text+t->offset;
    bool negative=*s=='-',digits=isdigit((unsigned char)s[negative]);
    KmJson *j=new_node(digits?KM_JSON_NUMBER:KM_JSON_BOOLEAN);
    if(digits) {
        char *end; errno=0;
        j->number=strtoll(s,&end,10);
        bool good=!errno && end==s+t->length && (s[negative]!='0' || t->length==1u+negative);
        errno=0;
        if(good) { ++p->at; return j; }
        fail(p,"invalid number",t->offset);
    } else {
        j->number=t->length==4 && !strncmp(s,"true",4);
        if(j->number || (t->length==5 && !strncmp(s,"false",5))) { ++p->at; return j; }
        fail(p,"invalid boolean",t->offset);
    }
    km_json_free(j);
    return NULL;
}
static KmJson *parse_object(Parser *);
static KmJson *parse_array(Parser *p) {
    KmJson *array=new_node(KM_JSON_ARRAY);
    ++p->at;
    while(here(p)->kind!=CLOSE_ARRAY) {
        if(here(p)->kind!=OPEN_OBJECT) { fail(p,"invalid array member",here(p)->offset); goto bad; }
        KmJson *member=parse_object(p);
        if(!member) goto bad;
        add_child(array,member);
        const Token *t=here(p);
        if(t->kind==COMMA && t[1].kind!=CLOSE_ARRAY) ++p->at;
        else if(t->kind!=CLOSE_ARRAY) { fail(p,"invalid array",t->offset); goto bad; }
    }
    ++p->at;
    return array;
bad:
    km_json_free(array);
    return NULL;
}
static KmJson *parse_value(Parser *p) {
    KmJson *j;
    switch(here(p)->kind) {
    case QUOTE: {
        char *text=parse_quoted(p,"invalid string");
        if(!text) return NULL;
        j=new_node(KM_JSON_STRING); j->text=text;
        return j;
    }
    case VALUE: return parse_word(p);
    case OPEN_OBJECT: return parse_object(p);
    case OPEN_ARRAY: return parse_array(p);
    default: fail(p,"unexpected value when parsing object",here(p)->offset); return NULL;
    }
}
static KmJson *parse_object(Parser *p) {
    if(p->depth==DEPTH_MAXIMUM) { fail(p,"parse depth exceeded",here(p)->offset); return NULL; }
    ++p->depth; ++p->at;
    KmJson *object=new_node(KM_JSON_OBJECT);
    while(here(p)->kind!=CLOSE_OBJECT) {
        char *key=parse_quoted(p,"invalid key"); const char *problem=NULL;
        if(!key) goto bad;
        if(km_json_find(object,key)) problem="duplicate key";
        else if(here(p)->kind!=COLON) problem="missing colon";
        if(problem) { fail(p,problem,here(p)->offset); km_free(key); goto bad; }
        ++p->at;
        KmJson *value=parse_value(p);
        if(!value) { km_free(key); goto bad; }
        value->key=key;
        add_child(object,value);
        const Token *t=here(p);
        if(t->kind==COMMA && t[1].kind!=CLOSE_OBJECT) ++p->at;
        else if(t->kind!=CLOSE_OBJECT) { fail(p,"invalid object",t->offset); goto bad; }
    }
    ++p->at; --p->depth;
    return object;
bad:
    km_json_free(object);
    return NULL;
}
KmJson *km_json_parse(const char *text, char **error) {
    Parser p={.text=text,.error=error}; KmJson *j=NULL;
    if(!*text) { fail(&p,"empty input",0); return NULL; }
    if(split_tokens(&p)) {
        if(here(&p)->kind!=OPEN_OBJECT) fail(&p,"expected object",here(&p)->offset);
        else if((j=parse_object(&p)) && here(&p)->kind!=END) {
            fail(&p,"unexpected trailing data",here(&p)->offset);
            km_json_free(j); j=NULL;
        }
    }
    km_free(p.tokens);
    return j;
}

static int compare_order(const void *a, const void *b) {
    return compare_keys(*(const KmJson *const *)a,*(const KmJson *const *)b);
}
static void print_node(KmBuf *out, const KmJson *j) {
    size_t count=0; bool object=j->type==KM_JSON_OBJECT;
    switch(j->type) {
    case KM_JSON_STRING: km_buf_printf(out,"\"%s\"",j->text); return;
    case KM_JSON_NUMBER: km_buf_printf(out,"%lld",(long long)j->number); return;
    case KM_JSON_BOOLEAN: km_buf_add_string(out,j->number?"true":"false"); return;
    default: break;
    }
    for(const KmJson *child=j->first;child;child=child->next) ++count;
    const KmJson **list=km_alloc(count*sizeof(*list)); size_t i=0;
    for(const KmJson *child=j->first;child;child=child->next) list[i++]=child;
    if(object) qsort(list,count,sizeof(*list),compare_order);
    km_buf_add_byte(out,object?'{':'[');
    for(i=0;i<count;++i) {
        if(i) km_buf_add_byte(out,',');
        if(object) km_buf_printf(out,"\"%s\":",list[i]->key);
        print_node(out,list[i]);
    }
    km_buf_add_byte(out,object?'}':']');
    km_free(list);
}
char *km_json_print(const KmJson *j) { KmBuf out={0}; print_node(&out,j); return km_buf_take(&out); }

const KmJson *km_json_find(const KmJson *object, const char *key) {
    if(object->type!=KM_JSON_OBJECT) return NULL;
    KmJson wanted={.key=(char *)key};
    void *found=tfind(&wanted,&object->keys,compare_keys);
    return found?*(KmJson *const *)found:NULL;
}
const KmJson *km_json_first(const KmJson *array) { return array->type==KM_JSON_ARRAY?array->first:NULL; }
const KmJson *km_json_next(const KmJson *member) { return member->next; }
static const KmJson *find_type(const KmJson *object, const char *key, KmJsonType type, char **error) {
    static const char *const names[]={"a string","a number","a boolean","an object","an array"};
    const KmJson *j=km_json_find(object,key);
    if(j && j->type==type) return j;
    if(error) *error=j?km_printf("key \"%s\" expected %s",key,names[type]):km_printf("key \"%s\" not found",key);
    return NULL;
}
bool km_json_string(const KmJson *object, const char *key, const char **out, char **error) {
    const KmJson *j=find_type(object,key,KM_JSON_STRING,error);
    if(j) *out=j->text;
    return j;
}
bool km_json_number(const KmJson *object, const char *key, int64_t *out, char **error) {
    const KmJson *j=find_type(object,key,KM_JSON_NUMBER,error);
    if(j) *out=j->number;
    return j;
}
bool km_json_boolean(const KmJson *object, const char *key, bool *out, char **error) {
    const KmJson *j=find_type(object,key,KM_JSON_BOOLEAN,error);
    if(j) *out=j->number;
    return j;
}
const KmJson *km_json_object(const KmJson *object, const char *key, char **error) {
    return find_type(object,key,KM_JSON_OBJECT,error);
}
const KmJson *km_json_array(const KmJson *object, const char *key, char **error) {
    return find_type(object,key,KM_JSON_ARRAY,error);
}
