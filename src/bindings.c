/* SPDX-License-Identifier: MIT */
#include "bindings.h"
#include "bindings_default.h"
#include <string.h>

/* Bindings are kept in order of key. A table remembers what it had after the defaults were made. */
typedef struct { char *name; KmList now,defaults; } Table;
static KmList tables;               /* in order of name */
static void (*removed)(const char *table);

void km_bindings_on_remove(void (*callback)(const char *)) { removed=callback; }
static size_t locate_table(const char *name, bool *found) {
    size_t at=0; int order=1;
    while(at<tables.count && (order=strcmp(((Table *)tables.items[at])->name,name))<0) ++at;
    *found=at<tables.count && !order;
    return at;
}
static Table *table_named(const char *name) {
    bool found; size_t at=locate_table(name,&found);
    return found?tables.items[at]:NULL;
}
static size_t locate(const KmList *list, KmKey key, bool *found) {
    size_t low=0,high=list->count; *found=false;
    while(low<high) {
        size_t middle=(low+high)/2; KmKey other=((KmBinding *)list->items[middle])->key;
        if(key==other) { *found=true; return middle; }
        if(key<other) high=middle; else low=middle+1;
    }
    return low;
}
static KmBinding *in_list(const KmList *list, KmKey key) {
    bool found; size_t at=locate(list,key&~KM_KEY_FLAGS,&found);
    return found?list->items[at]:NULL;
}
static void free_binding(KmBinding *binding) {
    km_commands_free(binding->commands); km_free(binding->note); km_free(binding);
}
static void free_table(Table *table) {
    km_list_remove(&tables,table);
    for(size_t i=0;i<table->now.count;++i) free_binding(table->now.items[i]);
    for(size_t i=0;i<table->defaults.count;++i) free_binding(table->defaults.items[i]);
    km_list_free(&table->now); km_list_free(&table->defaults);
    km_free(table->name); km_free(table);
}

bool km_bindings_table(const char *name) { return table_named(name)!=NULL; }
size_t km_bindings_tables(void) { return tables.count; }
const char *km_bindings_table_name(size_t at) { return at<tables.count?((Table *)tables.items[at])->name:NULL; }
KmBinding *km_bindings_find(const char *name, KmKey key) {
    Table *table=table_named(name);
    return table?in_list(&table->now,key):NULL;
}
const KmBinding *km_bindings_default(const char *name, KmKey key) {
    Table *table=table_named(name);
    return table?in_list(&table->defaults,key):NULL;
}
size_t km_bindings_count(const char *name) { Table *table=table_named(name); return table?table->now.count:0; }
KmBinding *km_bindings_at(const char *name, size_t at) {
    Table *table=table_named(name);
    return table && at<table->now.count?table->now.items[at]:NULL;
}

void km_bindings_add(const char *name, KmKey key, const char *note, bool repeat, KmCommandList *commands) {
    bool found; size_t at=locate_table(name,&found);
    if(!found) { Table *added=km_alloc(sizeof(*added)); added->name=km_strdup(name); km_list_insert(&tables,at,added); }
    Table *table=tables.items[at];
    key&=~KM_KEY_FLAGS;
    KmBinding *binding=in_list(&table->now,key);
    if(!commands) {
        if(binding && note) { char *copy=km_strdup(note); km_free(binding->note); binding->note=copy; }
        if(binding && repeat) binding->repeat=true;
        return;
    }
    KmBinding *added=km_alloc(sizeof(*added));
    *added=(KmBinding){.key=key,.table=table->name,.note=note?km_strdup(note):NULL,.repeat=repeat,.commands=commands};
    at=locate(&table->now,key,&found);
    if(binding) { table->now.items[at]=added; free_binding(binding); }
    else km_list_insert(&table->now,at,added);
}
void km_bindings_remove(const char *name, KmKey key) {
    Table *table=table_named(name); KmBinding *binding=table?in_list(&table->now,key):NULL;
    if(!binding) return;
    km_list_remove(&table->now,binding); free_binding(binding);
    if(!table->now.count && !table->defaults.count) free_table(table);
}
void km_bindings_remove_table(const char *name) {
    Table *table=table_named(name);
    if(!table) return;
    char *copy=km_strdup(name); /* name may be the table's own */
    free_table(table);
    if(removed) removed(copy);
    km_free(copy);
}
void km_bindings_reset(const char *name, KmKey key) {
    Table *table=table_named(name); KmBinding *binding=table?in_list(&table->now,key):NULL;
    if(!binding) return;
    KmBinding *old=in_list(&table->defaults,key);
    if(!old) { km_bindings_remove(name,key); return; }
    KmCommandList *commands=km_commands_ref(old->commands);
    km_commands_free(binding->commands); km_free(binding->note);
    binding->commands=commands; binding->note=old->note?km_strdup(old->note):NULL; binding->repeat=old->repeat;
}
void km_bindings_reset_table(const char *name) {
    Table *table=table_named(name);
    if(!table) return;
    if(!table->defaults.count) { km_bindings_remove_table(name); return; }
    /* From the end, because a binding without a default goes away. */
    for(size_t i=table->now.count;i;--i) km_bindings_reset(name,((KmBinding *)table->now.items[i-1])->key);
}

bool km_bindings_bind(const KmArgs *args, const KmParseInput *input, char **error) {
    const char *name=km_args_string(args,0),*table=km_args_get(args,'T'),*note=km_args_get(args,'N');
    unsigned count=km_args_count(args); bool repeat=km_args_has(args,'r');
    KmKey key=km_key_parse(name); KmCommandList *commands=NULL;
    *error=NULL;
    if(key==KM_KEY_NONE || key==KM_KEY_UNKNOWN) { *error=km_printf("unknown key: %s",name); return false; }
    if(!table) table=km_args_has(args,'n')?"root":"prefix";
    if(count==2) {
        commands=km_args_commands(args,1); const char *text=km_args_string(args,1);
        if(commands) commands=km_commands_ref(commands);
        else if(!(commands=km_parse_text(text,strlen(text),input,error))) return false;
    } else if(count>2) {
        KmArg *values=km_alloc((count-1)*sizeof(*values));
        for(unsigned i=1;i<count;++i) {
            values[i-1].commands=km_args_commands(args,i);
            if(!values[i-1].commands) values[i-1].string=(char *)(uintptr_t)km_args_string(args,i); /* only read */
        }
        commands=km_parse_arguments(values,count-1,input,error);
        km_free(values);
        if(!commands) return false;
    }
    km_bindings_add(table,key,note,repeat,commands);
    return true;
}
void km_bindings_init(void) {
    static const KmParseInput plain={.flags=KM_PARSE_ONE_GROUP};
    for(size_t i=0;i<km_default_binding_count;++i) {
        const char *text=km_default_bindings[i]; char *error=NULL;
        KmCommandList *list=km_parse_text(text,strlen(text),&plain,&error);
        if(!list || !km_bindings_bind(km_commands_at(list,0)->args,&plain,&error)) km_fatal("bad default key: %s: %s",text,error);
        km_commands_free(list);
    }
    for(size_t t=0;t<tables.count;++t) {
        Table *table=tables.items[t];
        for(size_t i=0;i<table->now.count;++i) {
            KmBinding *copy=km_alloc(sizeof(*copy)); *copy=*(KmBinding *)table->now.items[i];
            if(copy->note) copy->note=km_strdup(copy->note);
            km_commands_ref(copy->commands);
            km_list_add(&table->defaults,copy);
        }
    }
}
