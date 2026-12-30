/* SPDX-License-Identifier: MIT */
#include "options.h"
#include "colour.h"
#include "keys.h"
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

typedef union { char *text; int64_t number; KmCommandList *commands; } Value;
typedef struct { char *key; Value value; } Item;
struct KmOption {
    KmOptions *owner; char *name; const KmOptionEntry *entry;
    Value value; Item *items; size_t count; /* arrays have items instead of a value */
    bool cached; KmStyle style;
    void *data; void (*release)(void *); unsigned fired; int64_t fired_time;
};
struct KmOptions { KmOption **items; size_t count; KmOptions *parent; }; /* by name */

static void (*changed)(KmOptions *, const char *);
void km_options_on_change(void (*f)(KmOptions *, const char *)) { changed=f; }
static void tell(KmOptions *options, const char *name) { if(changed) changed(options,name); }

static _Noreturn void bug(const char *name, const char *what) {
    km_log("option %s: %s",name,what); fprintf(stderr,"option %s: %s\n",name,what); abort();
}
static bool holds_text(const KmOptionEntry *e) { return !e || e->type==KM_OPTION_STRING; }
static bool holds_commands(const KmOptionEntry *e) { return e && e->type==KM_OPTION_COMMAND; }
static bool holds_number(const KmOptionEntry *e) { return !holds_text(e) && !holds_commands(e); }
static bool is_array(const KmOption *o) { return o->entry && o->entry->flags&KM_OPTION_ARRAY; }

const KmOptionEntry *km_option_find(const char *name) {
    for(size_t i=0;i<km_option_count;++i) if(!strcmp(km_option_table[i].name,name)) return &km_option_table[i];
    return NULL;
}
static const char *real_name(const char *name) {
    for(size_t i=0;km_option_spellings[i][0];++i)
        if(!strcmp(km_option_spellings[i][0],name)) return km_option_spellings[i][1];
    return name;
}

/* Keys. */
static bool key_number(const char *key, unsigned *n) {
    int64_t value; const char *why;
    if(!*key || key[strspn(key,"0123456789")] || !km_number(key,0,UINT32_MAX,&value,&why)) return false;
    *n=(unsigned)value;
    return true;
}
/* NULL if it cannot be a key: empty or a number that is too large. */
static char *key_clean(const char *key) {
    unsigned n;
    if(key_number(key,&n)) return km_printf("%u",n);
    return key[strspn(key,"0123456789")]?km_strdup(key):NULL;
}
static int key_compare(const char *a, const char *b) {
    unsigned m=0,n=0; bool first=key_number(a,&m),second=key_number(b,&n);
    if(first && second) return m<n?-1:m>n;
    return first?-1:second?1:strcmp(a,b);
}
/* Where the key is, or belongs. */
static size_t key_find(const KmOption *o, const char *key, bool *found) {
    size_t low=0,high=o->count;
    while(low<high) {
        size_t middle=(low+high)/2; int c=key_compare(o->items[middle].key,key);
        if(!c) { *found=true; return middle; }
        if(c<0) low=middle+1; else high=middle;
    }
    *found=false;
    return low;
}
static Item *item_get(const KmOption *o, const char *key) {
    bool found=false; char *clean=is_array(o)?key_clean(key):NULL;
    size_t at=clean?key_find(o,clean,&found):0;
    km_free(clean);
    return found?&o->items[at]:NULL;
}

static void value_free(const KmOptionEntry *entry, Value *value) {
    if(holds_text(entry)) km_free(value->text);
    else if(holds_commands(entry) && value->commands) km_commands_free(value->commands);
    *value=(Value){0};
}
static void array_clear(KmOption *o) {
    for(size_t i=0;i<o->count;++i) { value_free(o->entry,&o->items[i].value); km_free(o->items[i].key); }
    km_free(o->items); o->items=NULL; o->count=0;
}
/* Puts the value in the place of what was there. */
static void item_put(KmOption *o, const char *clean, Value value) {
    bool found; size_t at=key_find(o,clean,&found);
    if(found) value_free(o->entry,&o->items[at].value);
    else {
        o->items=km_realloc(o->items,o->count+1,sizeof *o->items);
        memmove(o->items+at+1,o->items+at,(o->count++-at)*sizeof *o->items);
        o->items[at].key=km_strdup(clean);
    }
    o->items[at].value=value;
}
static KmCommandList *parse_commands(const char *text, char **error) {
    KmParseInput in={.flags=KM_PARSE_ONE_GROUP}; char *why=NULL;
    KmCommandList *list=km_parse_text(text,strlen(text),&in,&why);
    if(error) *error=why; else km_free(why);
    return list;
}
static bool fail(char **error, char *message) {
    if(error) *error=message; else km_free(message);
    return false;
}
static bool array_set(KmOption *o, const char *key, const char *value, bool append, char **error) {
    char *clean=key_clean(key); Value new={0}; bool found;
    if(!clean) return fail(error,km_printf("bad array key: %s",key));
    size_t at=key_find(o,clean,&found);
    if(holds_commands(o->entry)) {
        char *why=NULL;
        if(!(new.commands=parse_commands(value,&why))) { km_free(clean); return fail(error,why); }
    } else if(holds_text(o->entry)) new.text=km_printf("%s%s",found && append?o->items[at].value.text:"",value);
    else if((new.number=km_colour_parse(value))==KM_COLOUR_NONE) {
        km_free(clean); return fail(error,km_printf("bad colour: %s",value));
    }
    item_put(o,clean,new); km_free(clean);
    return true;
}
static bool array_add(KmOption *o, const char *value, char **error) {
    /* The first number that is free. Numbers come first and in order. */
    unsigned free_number=0,n; char key[16];
    for(size_t i=0;i<o->count && key_number(o->items[i].key,&n) && n==free_number;++i) ++free_number;
    snprintf(key,sizeof key,"%u",free_number);
    return array_set(o,key,value,false,error);
}
/* Adds each part of the text. An empty separator keeps the text whole. */
static bool array_assign(KmOption *o, const char *text, char **error) {
    const char *separator=o->entry->separator?o->entry->separator:" ,";
    if(!*separator) return !*text || array_add(o,text,error);
    while(*text) {
        size_t n=strcspn(text,separator);
        if(n) {
            char *part=km_strndup(text,n); bool ok=array_add(o,part,error);
            km_free(part);
            if(!ok) return false;
        }
        text+=n+(text[n]!=0);
    }
    return true;
}

/* Sets. */
KmOptions *km_options_new(KmOptions *parent) {
    KmOptions *options=km_alloc(sizeof *options);
    options->parent=parent;
    return options;
}
KmOptions *km_options_parent(const KmOptions *options) { return options->parent; }
void km_options_set_parent(KmOptions *options, KmOptions *parent) { options->parent=parent; }
static void option_free(KmOption *o) {
    array_clear(o);
    if(!is_array(o)) value_free(o->entry,&o->value);
    if(o->data && o->release) o->release(o->data);
    km_free(o->name); km_free(o);
}
void km_options_free(KmOptions *options) {
    if(!options) return;
    for(size_t i=0;i<options->count;++i) option_free(options->items[i]);
    km_free(options->items); km_free(options);
}
static size_t find(const KmOptions *options, const char *name, bool *found) {
    size_t low=0,high=options->count;
    while(low<high) {
        size_t middle=(low+high)/2; int c=strcmp(options->items[middle]->name,name);
        if(!c) { *found=true; return middle; }
        if(c<0) low=middle+1; else high=middle;
    }
    *found=false;
    return low;
}
KmOption *km_options_get_only(const KmOptions *options, const char *name) {
    bool found; size_t at=find(options,name,&found);
    if(!found) at=find(options,real_name(name),&found);
    return found?options->items[at]:NULL;
}
KmOption *km_options_get(const KmOptions *options, const char *name) {
    for(;options;options=options->parent) {
        KmOption *o=km_options_get_only(options,name);
        if(o) return o;
    }
    return NULL;
}
static void option_remove(KmOption *o) {
    KmOptions *options=o->owner; bool found; size_t at=find(options,o->name,&found);
    memmove(options->items+at,options->items+at+1,(--options->count-at)*sizeof *options->items);
    option_free(o);
}
/* Without a value yet, in the place of one with this name. */
static KmOption *option_add(KmOptions *options, const char *name, const KmOptionEntry *entry) {
    bool found; KmOption *o=km_options_get_only(options,name);
    if(o) option_remove(o);
    o=km_alloc(sizeof *o); o->owner=options; o->name=km_strdup(name); o->entry=entry;
    size_t at=find(options,name,&found);
    options->items=km_realloc(options->items,options->count+1,sizeof *options->items);
    memmove(options->items+at+1,options->items+at,(options->count++-at)*sizeof *options->items);
    return options->items[at]=o;
}
static KmOption *option_default(KmOptions *options, const KmOptionEntry *entry) {
    KmOption *o=option_add(options,entry->name,entry); char key[16];
    if(is_array(o)) {
        if(!entry->default_array) array_assign(o,entry->default_text,NULL);
        else for(unsigned i=0;entry->default_array[i];++i) {
            snprintf(key,sizeof key,"%u",i); array_set(o,key,entry->default_array[i],false,NULL);
        }
    } else if(holds_text(entry)) o->value.text=km_strdup(entry->default_text);
    else if(holds_commands(entry)) o->value.commands=parse_commands(entry->default_text,NULL);
    else o->value.number=entry->default_number;
    return o;
}
void km_options_defaults(KmOptions *options, unsigned scope) {
    for(size_t i=0;i<km_option_count;++i)
        if(km_option_table[i].scope&scope) option_default(options,&km_option_table[i]);
}

/* Values. */
static KmOption *expect(const KmOptions *options, const char *name, bool (*holds)(const KmOptionEntry *)) {
    KmOption *o=km_options_get(options,name);
    if(!o) bug(name,"missing");
    if(!holds(o->entry) || is_array(o)) bug(name,"wrong type");
    return o;
}
const char *km_options_string(const KmOptions *options, const char *name) { return expect(options,name,holds_text)->value.text; }
int64_t km_options_number(const KmOptions *options, const char *name) { return expect(options,name,holds_number)->value.number; }
KmCommandList *km_options_command(const KmOptions *options, const char *name) {
    return expect(options,name,holds_commands)->value.commands;
}
const char *km_option_name(const KmOption *o) { return o->name; }
const KmOptionEntry *km_option_entry(const KmOption *o) { return o->entry; }

static char *value_text(const KmOptionEntry *entry, const Value *value, bool numeric) {
    if(holds_text(entry)) return km_strdup(value->text);
    switch(entry->type) {
        case KM_OPTION_COMMAND: return value->commands?km_commands_print(value->commands,false):km_strdup("");
        case KM_OPTION_KEY: return km_strdup(km_key_name((KmKey)value->number,false));
        case KM_OPTION_COLOUR: return km_strdup(km_colour_name((int32_t)value->number));
        case KM_OPTION_CHOICE: return km_strdup(entry->choices[value->number]);
        case KM_OPTION_FLAG: if(!numeric) return km_strdup(value->number?"on":"off"); /* fall through */
        default: return km_printf("%lld",(long long)value->number);
    }
}
char *km_option_default_text(const KmOptionEntry *entry) {
    if(holds_text(entry) || holds_commands(entry)) return km_strdup(entry->default_text?entry->default_text:"");
    return value_text(entry,&(Value){.number=entry->default_number},false);
}
char *km_option_text(const KmOption *o, const char *key, bool numeric) {
    if(!is_array(o)) return value_text(o->entry,&o->value,numeric);
    if(key) { const Item *item=item_get(o,key); return item?value_text(o->entry,&item->value,numeric):km_strdup(""); }
    KmBuf out={0};
    for(size_t i=0;i<o->count;++i) {
        char *text=value_text(o->entry,&o->items[i].value,numeric);
        if(i) km_buf_add_byte(&out,' ');
        km_buf_add_string(&out,text); km_free(text);
    }
    return km_buf_take(&out);
}
const char *km_option_next(const KmOption *o, const char *previous) {
    size_t at=0;
    if(previous) { bool found; at=key_find(o,previous,&found); if(found) ++at; }
    return at<o->count?o->items[at].key:NULL;
}
bool km_option_has(const KmOption *o, const char *key) { return item_get(o,key)!=NULL; }
const char *km_option_item(const KmOption *o, const char *key) {
    const Item *item=item_get(o,key);
    return item && holds_text(o->entry)?item->value.text:NULL;
}
int64_t km_option_item_number(const KmOption *o, const char *key, int64_t missing) {
    const Item *item=item_get(o,key);
    return item && holds_number(o->entry)?item->value.number:missing;
}
KmCommandList *km_option_item_command(const KmOption *o, const char *key) {
    const Item *item=item_get(o,key);
    return item && holds_commands(o->entry)?item->value.commands:NULL;
}
void km_options_each(const KmOptions *options, void (*visit)(void *, KmOption *), void *data) {
    for(size_t i=0;i<options->count;++i) if(km_option_listed(options->items[i])) visit(data,options->items[i]);
}
bool km_option_listed(const KmOption *o) {
    if(!o->entry || !(o->entry->flags&KM_OPTION_OWN) || o->owner->parent) return true;
    char *now=km_option_text(o,NULL,false),*first=km_option_default_text(o->entry); bool same=!strcmp(now,first);
    km_free(now); km_free(first); return !same;
}

/* Names. */
/* Splits "name[key]". NULL if that is wrong. */
static char *split(const char *text, char **key) {
    const char *open=strchr(text,'['),*close=open?strchr(open,']'):NULL;
    *key=NULL;
    if(!*text) return NULL;
    if(!open) return km_strdup(text);
    if(!close || close[1] || close==open+1) return NULL;
    char *raw=km_strndup(open+1,(size_t)(close-open-1));
    *key=key_clean(raw); km_free(raw);
    return *key?km_strndup(text,(size_t)(open-text)):NULL;
}
static int compare_names(const void *a, const void *b) { return strcmp(*(const char *const *)a,*(const char *const *)b); }
bool km_options_may_have(const char *text) {
    /* The table is not sorted, so the names are sorted here the first time. */
    static const char **names; static size_t count;
    if(!names) {
        while(km_option_spellings[count][0]) ++count;
        names=km_alloc((km_option_count+count)*sizeof *names);
        for(size_t i=0;i<count;++i) names[i]=km_option_spellings[i][0];
        for(size_t i=0;i<km_option_count;++i) names[count++]=km_option_table[i].name;
        qsort(names,count,sizeof *names,compare_names);
    }
    if(*text=='@' || strchr(text,'[')) return true;
    return bsearch(&text,names,count,sizeof *names,compare_names)!=NULL;
}
char *km_options_text(const KmOptions *options, const char *text) {
    char *key,*name=split(text,&key),*result=NULL;
    const KmOption *o=name?km_options_get(options,name):NULL;
    if(o) result=km_option_text(o,key,true);
    km_free(name); km_free(key);
    return result;
}
char *km_option_match(const char *text, char **key, bool *ambiguous) {
    char *parsed=split(text,key); const KmOptionEntry *found=NULL;
    *ambiguous=!parsed; /* tmux says so for a name it cannot split, because it has not set this */
    if(!parsed || *parsed=='@') return parsed;
    const char *name=real_name(parsed); size_t n=strlen(name);
    for(size_t i=0;i<km_option_count;++i) {
        const KmOptionEntry *entry=&km_option_table[i];
        if(!strcmp(entry->name,name)) { found=entry; *ambiguous=false; break; }
        /* Like tmux, two prefixes end the search even if the whole name comes later. */
        if(!(entry->flags&KM_OPTION_OWN) && !strncmp(entry->name,name,n)) {
            if(found) { *ambiguous=true; found=NULL; break; }
            found=entry;
        }
    }
    km_free(parsed);
    if(!found) { km_free(*key); *key=NULL; return NULL; }
    return km_strdup(found->name);
}

/* Changes. */
/* The option in this set, made with the default value if it was not there. */
static KmOption *own(KmOptions *options, const char *name) {
    KmOption *o=km_options_get_only(options,name);
    if(o) return o;
    if(*name=='@') { o=option_add(options,name,NULL); o->value.text=km_strdup(""); return o; }
    KmOption *from=km_options_get(options,name);
    if(!from) bug(name,"missing");
    return option_default(options,from->entry);
}
static void put_string(KmOptions *options, const char *name, char *takes) {
    KmOption *o=own(options,name);
    if(!holds_text(o->entry) || is_array(o)) bug(name,"not a string");
    km_free(o->value.text); o->value.text=takes; o->cached=false;
}
void km_options_set_string(KmOptions *options, const char *name, const char *value) {
    put_string(options,name,km_strdup(value)); tell(options,name);
}
static void put_number(KmOptions *options, const char *name, int64_t value) {
    KmOption *o=own(options,name);
    if(!holds_number(o->entry) || is_array(o)) bug(name,"not a number");
    o->value.number=value;
}
void km_options_set_number(KmOptions *options, const char *name, int64_t value) {
    put_number(options,name,value); tell(options,name);
}

static bool is_shell(const char *path) {
    if(*path!='/' || access(path,X_OK)) return false;
    /* A shell that is this program would start itself for ever. */
    const char *name=strrchr(path,'/')+1;
    return strcmp(name,"kmux") && strcmp(name,"tmux");
}
static bool check_text(const KmOptionEntry *entry, const char *value, char **error) {
    KmStyle style; const KmCell base=KM_CELL_DEFAULT; bool literal=!strstr(value,"#{");
    if(!strcmp(entry->name,"default-shell") && !is_shell(value))
        return fail(error,km_printf("not a suitable shell: %s",value));
    if(entry->pattern && fnmatch(entry->pattern,value,0)) return fail(error,km_printf("value is invalid: %s",value));
    km_style_from_cell(&style,&base);
    if(entry->flags&KM_OPTION_STYLE && literal && !km_style_parse(&style,&base,value))
        return fail(error,km_printf("invalid style: %s",value));
    if(entry->flags&KM_OPTION_COLOUR_TEXT && literal && !km_style_parse_colour(&style,&base,value))
        return fail(error,km_printf("invalid colour: %s",value));
    return true;
}
int km_option_choice(const KmOptionEntry *entry, const char *value, char **error) {
    for(int i=0;entry->choices[i];++i) if(!strcmp(entry->choices[i],value)) return i;
    fail(error,km_printf("unknown value: %s",value));
    return -1;
}
static bool set_flag(KmOptions *options, const char *name, const char *value, char **error) {
    int64_t flag;
    if(!value || !*value) flag=!km_options_number(options,name);
    else if(!strcmp(value,"1") || !strcasecmp(value,"on") || !strcasecmp(value,"yes")) flag=1;
    else if(!strcmp(value,"0") || !strcasecmp(value,"off") || !strcasecmp(value,"no")) flag=0;
    else return fail(error,km_printf("bad value: %s",value));
    put_number(options,name,flag);
    return true;
}
static bool set_string(KmOptions *options, const KmOptionEntry *entry, const char *name, const char *value,
                       bool append, char **error) {
    const KmOption *o=append?km_options_get_only(options,name):NULL;
    char *new=o?km_printf("%s%s%s",o->value.text,entry && entry->separator?entry->separator:"",value):km_strdup(value);
    if(entry && !check_text(entry,new,error)) {
        /* tmux has put the value here by now, so it puts the inherited one back here. */
        char *old=km_strdup(km_options_string(options,name));
        put_string(options,name,old); km_free(new);
        return false;
    }
    put_string(options,name,new);
    return true;
}
static bool set_single(KmOptions *options, const KmOptionEntry *entry, const char *value, bool append, char **error) {
    const char *name=entry->name,*why; int64_t number;
    if(!value && entry->type!=KM_OPTION_FLAG && entry->type!=KM_OPTION_CHOICE)
        return fail(error,km_strdup("empty value"));
    switch(entry->type) {
        case KM_OPTION_STRING: return set_string(options,entry,name,value,append,error);
        case KM_OPTION_FLAG: return set_flag(options,name,value,error);
        case KM_OPTION_NUMBER:
            if(!km_number(value,entry->low,entry->high,&number,&why))
                return fail(error,km_printf("value is %s: %s",why,value));
            break;
        case KM_OPTION_KEY: {
            KmKey key=km_key_parse(value);
            if(key==KM_KEY_UNKNOWN) return fail(error,km_printf("bad key: %s",value));
            number=(int64_t)key; break;
        }
        case KM_OPTION_COLOUR:
            if((number=km_colour_parse(value))==KM_COLOUR_NONE) return fail(error,km_printf("bad colour: %s",value));
            break;
        case KM_OPTION_CHOICE:
            /* Without a value the first two change places, others stay. */
            if(!value) { number=km_options_number(options,name); if(number<2) number=!number; }
            else if((number=km_option_choice(entry,value,error))<0) return false;
            break;
        default: {
            char *message=NULL; KmCommandList *list=parse_commands(value,&message);
            if(!list) return fail(error,message);
            KmOption *o=own(options,name);
            value_free(entry,&o->value); o->value.commands=list;
            return true;
        }
    }
    put_number(options,name,number);
    return true;
}
/* The full name. key is NULL without one. */
static char *resolve(const KmOptions *options, const char *text, char **key, KmOption **from, char **error) {
    bool ambiguous; char *name=km_option_match(text,key,&ambiguous);
    if(!name) { fail(error,km_printf("%s option: %s",ambiguous?"ambiguous":"invalid",text)); return NULL; }
    *from=km_options_get(options,name);
    /* A server option in a session's set, for example. The caller should have looked at the scope. */
    if(!*from && *name!='@') fail(error,km_printf("invalid option: %s",text));
    else if(*key && (*name=='@' || !is_array(*from))) fail(error,km_printf("not an array: %s",text));
    else return name;
    km_free(name); km_free(*key);
    return NULL;
}
bool km_options_set(KmOptions *options, const char *text, const char *value, bool append, char **error) {
    char *key; KmOption *from; bool ok;
    char *name=resolve(options,text,&key,&from,error);
    if(!name) return false;
    if(*name=='@')
        ok=value?set_string(options,NULL,name,value,append,error):fail(error,km_strdup("empty value"));
    else if(!is_array(from)) ok=set_single(options,from->entry,value,append,error);
    else if(!value) ok=fail(error,km_strdup("empty value"));
    else {
        KmOption *o=km_options_get_only(options,name);
        if(!o) o=option_add(options,name,from->entry);
        if(key) ok=array_set(o,key,value,append,error);
        else { if(!append) array_clear(o); ok=array_assign(o,value,error); }
    }
    if(ok) tell(options,name);
    km_free(name); km_free(key);
    return ok;
}
bool km_options_unset(KmOptions *options, const char *text, char **error) {
    char *key; KmOption *from; char *name=resolve(options,text,&key,&from,error);
    if(!name) return false;
    KmOption *o=km_options_get_only(options,name);
    if(o) {
        if(key) {
            bool found; size_t at=key_find(o,key,&found);
            if(found) {
                value_free(o->entry,&o->items[at].value); km_free(o->items[at].key);
                memmove(o->items+at,o->items+at+1,(--o->count-at)*sizeof *o->items);
            }
        } else if(o->entry && !options->parent) option_default(options,o->entry); /* a global set has everything */
        else option_remove(o);
        tell(options,name);
    }
    km_free(name); km_free(key);
    return true;
}

bool km_options_style_format(KmOptions *options, const char *name, KmFormat *format, KmStyle *out) {
    const KmCell base=KM_CELL_DEFAULT; KmOption *o=km_options_get(options,name); bool ok;
    km_style_from_cell(out,&base);
    if(!o || !holds_text(o->entry) || is_array(o)) return false;
    if(o->cached) { *out=o->style; return true; }
    bool literal=!strstr(o->value.text,"#{");
    char *text=format && !literal?km_format_expand(format,o->value.text):km_strdup(o->value.text);
    if(o->entry && o->entry->flags&KM_OPTION_COLOUR_TEXT) ok=km_style_parse_colour(out,&base,text);
    else ok=km_style_parse(out,&base,text);
    km_free(text);
    if(literal) { o->cached=true; o->style=*out; }
    return ok;
}
bool km_options_style(KmOptions *options, const char *name, const KmScope *scope, KmStyle *out) {
    KmFormat *format=km_format_new(scope);
    bool ok=km_options_style_format(options,name,format,out);
    km_format_free(format);
    return ok;
}

void *km_option_data(const KmOption *o) { return o->data; }
void km_option_set_data(KmOption *o, void *data, void (*release)(void *)) {
    if(o->data && o->release) o->release(o->data);
    o->data=data; o->release=release;
}
void km_option_fired(KmOption *o) { ++o->fired; o->fired_time=km_time(); }
unsigned km_option_fire_count(const KmOption *o) { return o->fired; }
int64_t km_option_fire_time(const KmOption *o) { return o->fired_time; }
const char *km_options_choice(const KmOptions *o, const char *name) {
    const KmOption *option=km_options_get(o,name); const KmOptionEntry *entry=option?km_option_entry(option):NULL;
    if(!entry || entry->type!=KM_OPTION_CHOICE) km_fatal("option %s is not a choice",name);
    return entry->choices[km_options_number(o,name)];
}
