/* SPDX-License-Identifier: MIT */
#include "args.h"
#include "command.h"
#include "utf8.h"
#include <ctype.h>
#include <string.h>

typedef struct {
    unsigned char name; unsigned times;
    bool optional;        /* first given without its optional value */
    KmStrings values;
} Flag;
typedef struct { KmArg arg; char *text; /* commands as text, once asked for */ } Value;
struct KmArgs { Flag *flags; size_t flag_count; Value *values; unsigned count; };

static void free_arg(KmArg *arg) {
    km_free(arg->string);
    if(arg->commands) km_commands_free(arg->commands);
    *arg=(KmArg){0};
}
void km_args_free(KmArgs *a) {
    if(!a) return;
    for(size_t i=0;i<a->flag_count;++i) km_strings_free(&a->flags[i].values);
    for(unsigned i=0;i<a->count;++i) { free_arg(&a->values[i].arg); km_free(a->values[i].text); }
    km_free(a->flags); km_free(a->values); km_free(a);
}

static Flag *find_flag(const KmArgs *a, char name) {
    for(size_t i=0;i<a->flag_count;++i)
        if(a->flags[i].name==(unsigned char)name) return &a->flags[i];
    return NULL;
}
/* Takes ownership of value, which may be NULL. */
static void add_flag(KmArgs *a, char name, char *value, bool optional) {
    Flag *flag=find_flag(a,name);
    if(!flag) {
        /* Kept in order, because that is how they are printed. */
        size_t at=0;
        while(at<a->flag_count && a->flags[at].name<(unsigned char)name) ++at;
        a->flags=km_realloc(a->flags,a->flag_count+1,sizeof(*a->flags));
        flag=a->flags+at;
        memmove(flag+1,flag,(a->flag_count-at)*sizeof(*flag));
        ++a->flag_count;
        *flag=(Flag){.name=(unsigned char)name,.optional=optional};
    }
    ++flag->times;
    if(value) km_strings_take(&flag->values,value);
}
static void add_value(KmArgs *a, KmArg arg) {
    a->values=km_realloc(a->values,(size_t)a->count+1,sizeof(*a->values));
    a->values[a->count++]=(Value){.arg=arg};
}

/* One argument such as -abc or -tvalue. Returns 1 if the flags end here, 0 to go on, -1 on error. */
static int parse_flags(KmArgs *a, const char *allowed, KmArg *values, unsigned count, unsigned *at, char **error) {
    const char *text=values[*at].string;
    if(!text || text[0]!='-' || !text[1]) return 1;
    ++*at;
    if(!strcmp(text,"--")) return 1;
    for(++text;*text;) {
        char name=*text++;
        if(name=='?') return -1; /* no message: the caller prints the usage */
        const char *found=strchr(allowed,name);
        if(!isalnum((unsigned char)name)) { *error=km_printf("invalid flag -%c",name); return -1; }
        if(!found) { *error=km_printf("unknown flag -%c",name); return -1; }
        if(found[1]!=':') { add_flag(a,name,NULL,false); continue; }
        bool optional=found[2]==':';
        if(*text) { add_flag(a,name,km_strdup(text),false); return 0; }
        const char *next=NULL;
        if(*at<count) {
            next=values[*at].string;
            if(!next) { *error=km_printf("-%c argument must be a string",name); return -1; }
        }
        if(optional && (!next || (next[0]=='-' && (next[1]=='-' || isalpha((unsigned char)next[1]))))) {
            add_flag(a,name,NULL,true); return 0;
        }
        if(!next) { *error=km_printf("-%c expects an argument",name); return -1; }
        add_flag(a,name,values[*at].string,false);
        values[(*at)++].string=NULL;
        return 0;
    }
    return 0;
}
KmArgs *km_args_parse(const KmArgSpec *spec, KmArg *values, unsigned count, char **error) {
    KmArgs *a=km_alloc(sizeof(*a));
    unsigned at=1; int end=0;
    *error=NULL;
    while(at<count && !end) end=parse_flags(a,spec->flags,values,count,&at,error);
    if(end<0) goto fail;
    for(;at<count;++at) {
        KmArgKind kind=spec->kind?spec->kind(a,a->count):KM_ARG_STRING;
        if(kind==KM_ARG_STRING && values[at].commands) {
            *error=km_printf("argument %u must be \"string\"",a->count+1); goto fail;
        }
        if(kind==KM_ARG_COMMANDS && !values[at].commands) {
            *error=km_printf("argument %u must be { commands }",a->count+1); goto fail;
        }
        add_value(a,values[at]); values[at]=(KmArg){0};
    }
    if(spec->least!=-1 && a->count<(unsigned)spec->least) {
        *error=km_printf("too few arguments (need at least %u)",(unsigned)spec->least); goto fail;
    }
    if(spec->most!=-1 && a->count>(unsigned)spec->most) {
        *error=km_printf("too many arguments (need at most %u)",(unsigned)spec->most); goto fail;
    }
    for(unsigned i=0;i<count;++i) free_arg(&values[i]);
    return a;
fail:
    for(unsigned i=0;i<count;++i) free_arg(&values[i]);
    km_args_free(a);
    return NULL;
}

static char *replace_all(const char *text, char *const *with, unsigned count) {
    char *out=km_strdup(text);
    for(unsigned i=0;i<count;++i) {
        char *next=km_template_replace(out,with[i],i+1);
        km_free(out); out=next;
    }
    return out;
}
KmArgs *km_args_copy_with(const KmArgs *from, char *const *with, unsigned count) {
    KmArgs *a=km_alloc(sizeof(*a));
    for(size_t i=0;i<from->flag_count;++i) {
        const Flag *flag=&from->flags[i];
        /* tmux forgets here that an optional value was missing, which shows only in how the copy
         * is printed. */
        if(!flag->values.count) for(unsigned n=0;n<flag->times;++n) add_flag(a,(char)flag->name,NULL,false);
        for(size_t n=0;n<flag->values.count;++n)
            add_flag(a,(char)flag->name,replace_all(flag->values.items[n],with,count),false);
    }
    for(unsigned i=0;i<from->count;++i) {
        const KmArg *arg=&from->values[i].arg;
        add_value(a,arg->commands?(KmArg){.commands=km_commands_copy(arg->commands,with,count)}
                                 :(KmArg){.string=replace_all(arg->string,with,count)});
    }
    return a;
}
KmArgs *km_args_copy(const KmArgs *from) { return km_args_copy_with(from,NULL,0); }

unsigned km_args_has(const KmArgs *a, char name) {
    const Flag *flag=find_flag(a,name);
    return flag?flag->times:0;
}
unsigned km_args_values(const KmArgs *a, char name) {
    const Flag *flag=find_flag(a,name);
    return flag?(unsigned)flag->values.count:0;
}
const char *km_args_value(const KmArgs *a, char name, unsigned index) {
    const Flag *flag=find_flag(a,name);
    return flag && index<flag->values.count?flag->values.items[index]:NULL;
}
const char *km_args_get(const KmArgs *a, char name) {
    unsigned count=km_args_values(a,name);
    return count?km_args_value(a,name,count-1):NULL;
}
unsigned km_args_count(const KmArgs *a) { return a->count; }
const char *km_args_string(const KmArgs *a, unsigned index) {
    if(index>=a->count) return NULL;
    Value *value=&a->values[index];
    if(!value->arg.commands) return value->arg.string;
    if(!value->text) value->text=km_commands_print(value->arg.commands,false);
    return value->text;
}
KmCommandList *km_args_commands(const KmArgs *a, unsigned index) {
    return index<a->count?a->values[index].arg.commands:NULL;
}

bool km_args_number(const KmArgs *a, char name, int64_t low, int64_t high, int64_t *out, char **error) {
    const char *text=km_args_get(a,name),*problem;
    if(!text) { *error=km_strdup("missing"); return false; }
    if(!km_number(text,low,high,out,&problem)) { *error=km_strdup(problem); return false; }
    return true;
}
bool km_size_parse(const char *text, int64_t low, int64_t high, int64_t full, int64_t *out, char **error) {
    size_t n=strlen(text);
    const char *problem=NULL;
    int64_t value=0;
    if(!n) problem="empty";
    else if(text[n-1]=='%') {
        char *number=km_strndup(text,n-1);
        if(km_number(number,0,1000,&value,&problem)) {
            if(__builtin_mul_overflow(full,value,&value)) problem="too large";
            else {
                value/=100;
                if(value<low) problem="too small"; else if(value>high) problem="too large";
            }
        }
        km_free(number);
    } else km_number(text,low,high,&value,&problem);
    if(problem) { *error=km_strdup(problem); return false; }
    *out=value; return true;
}
bool km_args_size(const KmArgs *a, char name, int64_t low, int64_t high, int64_t full, int64_t *out, char **error) {
    if(!km_args_has(a,name)) { *error=km_strdup("missing"); return false; }
    const char *text=km_args_get(a,name);
    if(!text) { *error=km_strdup("empty"); return false; }
    return km_size_parse(text,low,high,full,out,error);
}

static void add_word(KmBuf *out, const char *word) {
    if(km_buf_length(out)) km_buf_add_byte(out,' ');
    km_buf_add_string(out,word);
}
char *km_args_print(const KmArgs *a) {
    KmBuf out={0};
    for(size_t i=0;i<a->flag_count;++i) {
        const Flag *flag=&a->flags[i];
        if(flag->optional || flag->values.count) continue;
        if(!km_buf_length(&out)) km_buf_add_byte(&out,'-');
        for(unsigned n=0;n<flag->times;++n) km_buf_add_byte(&out,flag->name);
    }
    bool open=false; /* the last flag could take the next value for its own */
    for(size_t i=0;i<a->flag_count;++i) {
        const Flag *flag=&a->flags[i];
        char name[]={'-',(char)flag->name,0};
        if(!flag->optional && !flag->values.count) continue;
        open=flag->optional;
        if(flag->optional) { add_word(&out,name); continue; }
        for(size_t n=0;n<flag->values.count;++n) {
            char *word=km_quote(flag->values.items[n]);
            add_word(&out,name); add_word(&out,word);
            km_free(word);
        }
    }
    if(open) add_word(&out,"--");
    for(unsigned i=0;i<a->count;++i) {
        const KmArg *arg=&a->values[i].arg;
        char *word;
        if(arg->commands) {
            char *text=km_commands_print(arg->commands,false);
            word=km_printf("{ %s }",text); km_free(text);
        } else word=km_quote(arg->string);
        add_word(&out,word); km_free(word);
    }
    return km_buf_take(&out);
}

/* Backslash escapes for control characters, bad UTF-8 and the backslash itself. */
static void escape(KmBuf *out, const char *s, bool double_quoted) {
    static const char controls[]="\n\r\b\a\v\t\f",letters[]="nrbavtf";
    for(size_t left=strlen(s);left;) {
        uint32_t code; const char *control;
        int n=(unsigned char)*s<0x80?1:km_utf8_decode(s,left,&code);
        unsigned char c=(unsigned char)*s;
        if(n>1) { km_buf_add(out,s,(size_t)n); s+=n; left-=(size_t)n; continue; }
        if(c>=0x80) km_buf_printf(out,"\\%03o",c);
        else if((control=strchr(controls,c))) { km_buf_add_byte(out,'\\'); km_buf_add_byte(out,(uint8_t)letters[control-controls]); }
        else if(c<32 || c==127) km_buf_printf(out,"\\%03o",c);
        else {
            if(c=='\\' || (double_quoted && (c=='"' ||
               (c=='$' && (isalpha((unsigned char)s[1]) || s[1]=='_' || s[1]=='{'))))) km_buf_add_byte(out,'\\');
            km_buf_add_byte(out,c);
        }
        ++s; --left;
    }
}
char *km_quote(const char *s) {
    if(!*s) return km_strdup("''");
    char quote=0;
    if(strpbrk(s," #';${}%")) quote='"'; else if(strchr(s,'"')) quote='\'';
    if(!s[1] && *s!=' ' && (quote || *s=='~')) return km_printf("\\%c",*s);
    KmBuf out={0};
    if(quote) km_buf_add_byte(&out,(uint8_t)quote);
    /* A leading tilde would become a home directory, except between single quotes. */
    if(*s=='~' && quote!='\'') km_buf_add_byte(&out,'\\');
    escape(&out,s,quote=='"');
    if(quote) km_buf_add_byte(&out,(uint8_t)quote);
    return km_buf_take(&out);
}

char *km_template_replace(const char *format, const char *text, unsigned index) {
    KmBuf out={0};
    bool replaced=false;
    while(*format) {
        char quote=0;
        if(format[0]=='%' && format[1]>='1' && format[1]<='9' && (unsigned)(format[1]-'0')==index) format+=2;
        else if(format[0]=='%' && format[1]=='%' && !replaced) { replaced=true; quote='\''; format+=2; }
        else { km_buf_add_byte(&out,(uint8_t)*format++); continue; }
        if(*format=='%') { quote='"'; ++format; }
        for(const char *p=text;*p;++p) {
            if(quote=='\'' && *p=='\'') { km_buf_add_string(&out,"'\\''"); continue; }
            if(quote=='"' && strchr("\"\\$;~",*p)) km_buf_add_byte(&out,'\\');
            km_buf_add_byte(&out,(uint8_t)*p);
        }
    }
    return km_buf_take(&out);
}
