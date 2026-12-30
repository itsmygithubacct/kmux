/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "tty.h"
#include "tty_codes.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const KmTtyCodeInfo km_tty_codes[KM_TTYC_COUNT]={
#define KM_TTY_CODE(code,type,name,place) {#name,KM_TTY_##type,place},
    KM_TTY_CODES(KM_TTY_CODE)
#undef KM_TTY_CODE
};

/* Compiled entries, as term(5) describes them. All numbers are little endian. */
enum { MAGIC_16=0432, MAGIC_32=01036, ENTRY_MAX=32768 };
typedef struct { const uint8_t *data; size_t size,at; bool bad; } Reader;
/* One of the two parts of an entry: the standard capabilities or the extended ones. */
typedef struct {
    const uint8_t *flags,*numbers,*offsets; unsigned flag_count,number_count,string_count;
    const char *table; size_t table_size; unsigned number_size;
} Part;

static const uint8_t *take(Reader *r, size_t n) {
    if(r->bad || n>r->size-r->at) { r->bad=true; return NULL; }
    const uint8_t *p=r->data+r->at; r->at+=n; return p;
}
static void align(Reader *r) { if(r->at&1 && r->at<r->size) ++r->at; }
static int read_short(const uint8_t *p) { return (int16_t)(p[0]|p[1]<<8); }
static unsigned take_count(Reader *r) {
    const uint8_t *p=take(r,2); int n=p?read_short(p):0;
    if(n<0) r->bad=true;
    return n<0?0:(unsigned)n;
}
/* A string that starts inside the table and ends inside it, or NULL. */
static const char *table_string(const char *table, size_t size, int offset) {
    if(offset<0 || (size_t)offset>=size || !memchr(table+offset,0,size-(size_t)offset)) return NULL;
    return table+offset;
}
static int part_number(const Part *p, unsigned i) {
    const uint8_t *n=p->numbers+i*p->number_size;
    if(p->number_size==2) return read_short(n);
    return (int)((uint32_t)n[0]|(uint32_t)n[1]<<8|(uint32_t)n[2]<<16|(uint32_t)n[3]<<24);
}
static const char *part_string(const Part *p, unsigned i) {
    return table_string(p->table,p->table_size,read_short(p->offsets+i*2));
}
static void take_values(Reader *r, Part *p, unsigned extra_offsets) {
    p->flags=take(r,p->flag_count); align(r);
    p->numbers=take(r,(size_t)p->number_count*p->number_size);
    p->offsets=take(r,((size_t)p->string_count+extra_offsets)*2);
    p->table=(const char *)take(r,p->table_size);
}

static void add_capability(KmStrings *out, const KmTtyCodeInfo *code, const Part *p, int i) {
    if(i<0) return;
    unsigned at=(unsigned)i;
    if(code->type==KM_TTY_FLAG) {
        if(at<p->flag_count && p->flags[at]<=1) km_strings_take(out,km_printf("%s=%d",code->name,p->flags[at]));
    } else if(code->type==KM_TTY_NUMBER) {
        int n=at<p->number_count?part_number(p,at):-1;
        if(n>=0) km_strings_take(out,km_printf("%s=%d",code->name,n));
    } else {
        const char *s=at<p->string_count?part_string(p,at):NULL;
        if(s) km_strings_take(out,km_printf("%s=%s",code->name,s));
    }
}
/* Position of an extended capability within its type, or -1. */
static int find_extended(const Part *p, const char *names, size_t size, const KmTtyCodeInfo *code) {
    unsigned first=code->type==KM_TTY_FLAG?0:code->type==KM_TTY_NUMBER?p->flag_count:p->flag_count+p->number_count;
    unsigned count=code->type==KM_TTY_FLAG?p->flag_count:code->type==KM_TTY_NUMBER?p->number_count:p->string_count;
    for(unsigned i=0;i<count;++i) {
        const char *name=table_string(names,size,read_short(p->offsets+(p->string_count+first+i)*2));
        if(name && !strcmp(name,code->name)) return (int)i;
    }
    return -1;
}
/* 1 if it is a usable entry, 0 if not, -1 for a hardcopy terminal. */
static int parse_entry(const uint8_t *data, size_t size, KmStrings *out) {
    enum { GENERIC=6, HARDCOPY=7, CLEAR=5, HOME=12, CURSOR_DOWN=11, CURSOR_ADDRESS=10 };
    Reader r={data,size,0,false};
    const uint8_t *magic=take(&r,2); Part standard={0},extended={0};
    if(!magic || (read_short(magic)!=MAGIC_16 && read_short(magic)!=MAGIC_32)) return 0;
    standard.number_size=extended.number_size=read_short(magic)==MAGIC_16?2:4;
    unsigned names=take_count(&r);
    standard.flag_count=take_count(&r); standard.number_count=take_count(&r);
    standard.string_count=take_count(&r); standard.table_size=take_count(&r);
    take(&r,names);
    take_values(&r,&standard,0);
    if(r.bad) return 0;
#define HAS_STRING(i) ((i)<standard.string_count && part_string(&standard,i))
#define HAS_FLAG(i) ((i)<standard.flag_count && standard.flags[i]==1)
    /* setupterm() refuses these two kinds. */
    if(HAS_FLAG(GENERIC) && !((HAS_STRING(CURSOR_ADDRESS) || (HAS_STRING(CURSOR_DOWN) && HAS_STRING(HOME))) &&
                              HAS_STRING(CLEAR))) return 0;
    if(HAS_FLAG(HARDCOPY)) return -1;

    /* A damaged extended part does not spoil the standard one. */
    const char *extended_names=NULL; size_t names_size=0;
    align(&r);
    if(r.size-r.at>=10) {
        extended.flag_count=take_count(&r); extended.number_count=take_count(&r);
        extended.string_count=take_count(&r); take_count(&r); extended.table_size=take_count(&r);
        take_values(&r,&extended,extended.flag_count+extended.number_count+extended.string_count);
        if(!r.bad) {
            /* The names are in the same table, after the values. */
            size_t base=0;
            for(unsigned i=0;i<extended.string_count;++i) {
                const char *s=part_string(&extended,i);
                if(s) base+=strlen(s)+1;
            }
            if(base<extended.table_size) { extended_names=extended.table+base; names_size=extended.table_size-base; }
        }
    }
    for(int i=0;i<KM_TTYC_COUNT;++i) {
        const KmTtyCodeInfo *code=&km_tty_codes[i];
        if(code->place<0) {
            if(extended_names) add_capability(out,code,&extended,find_extended(&extended,extended_names,names_size,code));
        } else if(code->type==KM_TTY_FLAG && !HAS_FLAG((unsigned)code->place))
            km_strings_take(out,km_printf("%s=0",code->name)); /* a standard flag is never missing, only off */
        else add_capability(out,code,&standard,code->place);
    }
    return 1;
#undef HAS_STRING
#undef HAS_FLAG
}

static bool read_file(const char *path, KmBuf *out) {
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NONBLOCK|O_NOCTTY); struct stat st; ssize_t n;
    if(fd<0) return false;
    if(fstat(fd,&st)<0 || !S_ISREG(st.st_mode)) { close(fd); return false; }
    km_buf_clear(out);
    while(km_buf_length(out)<=ENTRY_MAX) {
        n=read(fd,km_buf_reserve(out,4096),4096);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) break;
        out->end+=(size_t)n;
    }
    close(fd);
    return km_buf_length(out)>0 && km_buf_length(out)<=ENTRY_MAX;
}
typedef struct { const char *term; KmBuf file; KmStrings *out; bool any; int result; } Search;
static bool look_in(Search *s, const char *folder) {
    struct stat st; char path[PATH_MAX];
    if(!*folder || stat(folder,&st)<0) return false;
    s->any=true;
    for(int hex=0;hex<2;++hex) {
        /* Systems that ignore case in file names use the code of the first letter. */
        int n=hex?snprintf(path,sizeof(path),"%s/%02x/%s",folder,(unsigned char)*s->term,s->term)
                 :snprintf(path,sizeof(path),"%s/%c/%s",folder,*s->term,s->term);
        if(n<0 || (size_t)n>=sizeof(path) || !read_file(path,&s->file)) continue;
        s->result=parse_entry(km_buf_data(&s->file),km_buf_length(&s->file),s->out);
        if(s->result) return true;
    }
    return false;
}
static bool look_in_defaults(Search *s) {
    static const char *const folders[]={"/etc/terminfo","/lib/terminfo","/usr/share/terminfo","/usr/lib/terminfo",
        "/usr/local/share/terminfo","/usr/local/lib/terminfo","/usr/share/lib/terminfo","/usr/pkg/share/terminfo"};
    for(size_t i=0;i<KM_COUNT(folders);++i) if(look_in(s,folders[i])) return true;
    return false;
}
static bool look_everywhere(Search *s) {
    const char *env=getenv("TERMINFO");
    if(env && look_in(s,env)) return true;
    if((env=getenv("HOME")) && *env) {
        char *own=km_printf("%s/.terminfo",env); bool found=look_in(s,own);
        km_free(own); if(found) return true;
    }
    for(env=getenv("TERMINFO_DIRS");env;) {
        const char *end=strchrnul(env,':'); char *folder=km_strndup(env,(size_t)(end-env));
        /* An empty item means the usual folders. */
        bool found=*folder?look_in(s,folder):look_in_defaults(s);
        km_free(folder); if(found) return true;
        env=*end?end+1:NULL;
    }
    return look_in_defaults(s);
}
int km_terminfo_read(const char *term, KmStrings *capabilities, char **error) {
    Search s={.term=term,.out=capabilities}; bool found=false;
    if(!*term || *term=='.' || strchr(term,'/') || strlen(term)>=256) s.any=true;
    else found=look_everywhere(&s);
    km_buf_free(&s.file);
    if(found && s.result==1) return 0;
    if(error) {
        if(found) *error=km_printf("can't use hardcopy terminal: %s",term);
        else if(s.any) *error=km_printf("missing or unsuitable terminal: %s",term);
        else *error=km_strdup("can't find terminfo database");
    }
    return -1;
}

/* Parameterised strings: a small stack language. Strings come from files and options, so
 * the stack, the widths and the size of the result are all limited. */
enum { STACK_MAX=20, WIDTH_MAX=255, RESULT_MAX=32*1024*1024 };
typedef struct { const char *text; int number; } Value; /* text is NULL for a number */
typedef struct {
    Value stack[STACK_MAX]; unsigned depth;
    const Value *next,*end; /* parameters that an empty stack yields, for termcap style strings */
} Stack;
static void push(Stack *s, Value v) { if(s->depth<STACK_MAX) s->stack[s->depth++]=v; }
static void push_number(Stack *s, int n) { push(s,(Value){NULL,n}); }
static Value pop(Stack *s) {
    if(s->depth) return s->stack[--s->depth];
    return s->next<s->end?*s->next++:(Value){NULL,0};
}
static int pop_number(Stack *s) { Value v=pop(s); return v.text?0:v.number; }

/* From after %t or %e to after the end of the part that must not run. */
static const char *skip_branch(const char *p, bool stop_at_else) {
    for(int level=0;*p;++p) {
        if(*p!='%' || !*++p) { if(!*p) return p; continue; }
        if(*p=='?') ++level;
        else if(*p==';') { if(!level--) return p+1; }
        else if(*p=='e' && !level && stop_at_else) return p+1;
        else if(*p=='\'' && p[1] && p[2]) p+=2;
    }
    return p;
}
static int calculate(char op, int a, int b) {
    unsigned x=(unsigned)a,y=(unsigned)b; /* wraps instead of overflowing */
    switch(op) {
        case '+': return (int)(x+y); case '-': return (int)(x-y); case '*': return (int)(x*y);
        case '/': return !b || (a==INT_MIN && b==-1)?0:a/b;
        case 'm': return !b || b==-1?0:a%b;
        case '&': return a&b; case '|': return a|b; case '^': return a^b;
        case '=': return a==b; case '<': return a<b; case '>': return a>b;
        case 'A': return a && b; default: return a || b;
    }
}
/* %[[:]flags][width[.precision]] and one of d o x X s. Returns the last character used. */
static const char *print_value(KmBuf *out, const char *p, Stack *stack) {
    char format[24]="%"; size_t n=1; int width=-1,precision=-1;
    if(*p==':') ++p;
    for(;*p && strchr("-+# ",*p);++p) if(n<6) format[n++]=*p;
    if(*p>='0' && *p<='9') {
        if(*p=='0') format[n++]='0';
        for(width=0;*p>='0' && *p<='9';++p) width=width<WIDTH_MAX?width*10+(*p-'0'):width;
    }
    if(*p=='.') for(++p,precision=0;*p>='0' && *p<='9';++p) precision=precision<WIDTH_MAX?precision*10+(*p-'0'):precision;
    if(!*p) return p-1;
    if(!strchr("doxXs",*p)) return p; /* unknown: ignored */
    if(width>WIDTH_MAX) width=WIDTH_MAX;
    if(precision>WIDTH_MAX) precision=WIDTH_MAX;
    if(width>=0) n+=(size_t)snprintf(format+n,sizeof(format)-n,"%d",width);
    if(precision>=0) n+=(size_t)snprintf(format+n,sizeof(format)-n,".%d",precision);
    format[n]=*p;
    Value v=pop(stack);
    /* The formats are made here from checked parts, and the argument always has the right type. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#pragma GCC diagnostic ignored "-Wformat-security"
    if(*p=='s') { if(v.text) km_buf_printf(out,format,v.text); else km_buf_printf(out,"%d",v.number); }
    else km_buf_printf(out,format,v.text?0:v.number);
#pragma GCC diagnostic pop
    return p;
}
static size_t expand(KmBuf *out, const char *p, Value *params, unsigned count) {
    Stack stack={.next=params,.end=params}; int variables[52]={0}; size_t before=km_buf_length(out);
    /* Termcap style strings use the parameters in order without naming them. */
    if(!strstr(p,"%p")) stack.end=params+count;
    for(;*p;++p) {
        if(km_buf_length(out)-before>RESULT_MAX) break;
        if(*p!='%') { km_buf_add_byte(out,(uint8_t)*p); continue; }
        if(!*++p) break;
        int a,b;
        switch(*p) {
            case '%': km_buf_add_byte(out,'%'); break;
            case 'c': a=pop_number(&stack)&0xff; km_buf_add_byte(out,(uint8_t)(a?a:0200)); break;
            case 'l': { Value v=pop(&stack); push_number(&stack,v.text?(int)strnlen(v.text,INT_MAX):0); break; }
            case 'p':
                if(p[1]>='1' && p[1]<='9') { a=*++p-'1'; push(&stack,(unsigned)a<count?params[a]:(Value){NULL,0}); }
                break;
            case 'P': case 'g':
                a=p[1]; a=a>='a' && a<='z'?a-'a':a>='A' && a<='Z'?a-'A'+26:-1;
                if(a<0) break;
                if(*p++=='P') variables[a]=pop_number(&stack); else push_number(&stack,variables[a]);
                break;
            case '\'': if(p[1] && p[2]=='\'') { push_number(&stack,(unsigned char)p[1]); p+=2; } break;
            case '{':
                for(a=0,b=0;p[1]>='0' && p[1]<='9';++p) if(b++<9) a=a*10+(p[1]-'0');
                if(p[1]=='}') ++p;
                push_number(&stack,a); break;
            case '+': case '-': case '*': case '/': case 'm': case '&': case '|': case '^':
            case '=': case '<': case '>': case 'A': case 'O':
                /* "%-5d" would be a subtraction: flags need a colon in front. */
                b=pop_number(&stack); a=pop_number(&stack); push_number(&stack,calculate(*p,a,b)); break;
            case '!': push_number(&stack,!pop_number(&stack)); break;
            case '~': push_number(&stack,~pop_number(&stack)); break;
            case 'i': for(unsigned i=0;i<2 && i<count;++i) if(!params[i].text && params[i].number<INT_MAX) ++params[i].number; break;
            case '?': case ';': break;
            case 't': if(!pop_number(&stack)) p=skip_branch(p+1,true)-1; break;
            case 'e': p=skip_branch(p+1,false)-1; break;
            default: p=print_value(out,p,&stack); break;
        }
    }
    return km_buf_length(out)-before;
}
size_t km_terminfo_expand(KmBuf *out, const char *format, const int *numbers, unsigned count) {
    Value params[9]={{NULL,0}};
    if(count>9) count=9;
    for(unsigned i=0;i<count;++i) params[i].number=numbers[i];
    return expand(out,format,params,count);
}
/* Whether each of so many parameters is used, and as a string. Otherwise ncurses, and so tmux, do not use the string at all. */
static bool takes_strings(const char *p, unsigned count) {
    unsigned seen=0,last=0;
    for(;*p;++p) {
        if(*p!='%') continue;
        if(!*++p) break;
        if(*p=='p' && p[1]>='1' && p[1]<='9') { last=(unsigned)(*++p-'0'); if(last>count) return false; continue; }
        while(*p && strchr(":-+# .0123456789",*p)) ++p;
        if(!*p) break;
        if((*p=='s' || *p=='l') && last) seen|=1u<<(last-1);
    }
    return seen==(1u<<count)-1;
}
size_t km_terminfo_expand_strings(KmBuf *out, const char *format, const char *const *strings, unsigned count) {
    Value params[9]={{NULL,0}};
    if(count>9) count=9;
    if(!takes_strings(format,count)) return 0;
    for(unsigned i=0;i<count;++i) params[i].text=strings[i];
    return expand(out,format,params,count);
}
