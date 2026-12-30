/* SPDX-License-Identifier: MIT */
#include "command.h"
#include <string.h>

struct KmCommandList { unsigned references,group; KmCommand **items; size_t count,capacity; };

static unsigned next_group=1;

KmCommandList *km_commands_new(void) {
    KmCommandList *list=km_alloc(sizeof(*list));
    list->references=1; list->group=next_group++;
    return list;
}
KmCommandList *km_commands_ref(KmCommandList *list) { ++list->references; return list; }
void km_command_free(KmCommand *command) {
    if(!command) return;
    km_args_free(command->args); km_free(command->file); km_free(command);
}
void km_commands_free(KmCommandList *list) {
    if(!list || --list->references) return;
    for(size_t i=0;i<list->count;++i) km_command_free(list->items[i]);
    km_free(list->items); km_free(list);
}
static void add(KmCommandList *list, KmCommand *command) {
    if(list->count==list->capacity) {
        list->capacity=list->capacity?list->capacity*2:4;
        list->items=km_realloc(list->items,list->capacity,sizeof(*list->items));
    }
    list->items[list->count++]=command;
}
void km_commands_append(KmCommandList *list, KmCommand *command) {
    command->group=list->group;
    add(list,command);
}
void km_commands_join(KmCommandList *list, KmCommandList *from) {
    for(size_t i=0;i<from->count;++i) add(list,from->items[i]);
    from->count=0;
    /* What is appended later must not end up in the group of the commands just added. */
    list->group=next_group++;
}
void km_commands_join_group(KmCommandList *list, KmCommandList *from) {
    for(size_t i=0;i<from->count;++i) km_commands_append(list,from->items[i]);
    from->count=0;
}
KmCommandList *km_commands_copy(const KmCommandList *from, char *const *with, unsigned count) {
    KmCommandList *list=km_commands_new();
    for(size_t i=0;i<from->count;++i) {
        const KmCommand *old=from->items[i];
        if(i && old->group!=from->items[i-1]->group) list->group=next_group++;
        KmCommand *command=km_alloc(sizeof(*command));
        *command=(KmCommand){.entry=old->entry,.args=km_args_copy_with(old->args,with,count),
                             .file=old->file?km_strdup(old->file):NULL,.line=old->line};
        km_commands_append(list,command);
    }
    return list;
}
size_t km_commands_count(const KmCommandList *list) { return list->count; }
KmCommand *km_commands_at(const KmCommandList *list, size_t index) {
    return index<list->count?list->items[index]:NULL;
}

char *km_command_print(const KmCommand *command) {
    char *args=km_args_print(command->args);
    char *out=*args?km_printf("%s %s",command->entry->name,args):km_strdup(command->entry->name);
    km_free(args);
    return out;
}
char *km_commands_print(const KmCommandList *list, bool escaped) {
    KmBuf out={0};
    for(size_t i=0;i<list->count;++i) {
        if(i) km_buf_add_string(&out,escaped?" \\; ":list->items[i]->group!=list->items[i-1]->group?" ;; ":" ; ");
        char *text=km_command_print(list->items[i]);
        km_buf_add_string(&out,text); km_free(text);
    }
    return km_buf_take(&out);
}

const KmCommandEntry *km_command_find(const char *name, char **error) {
    size_t n=strlen(name),matches=0;
    const KmCommandEntry *found=NULL;
    /* An alias later in the table still wins over an ambiguous prefix. */
    for(size_t i=0;i<km_command_count;++i) {
        const KmCommandEntry *entry=km_command_table[i];
        if(entry->alias && !strcmp(entry->alias,name)) return entry;
        if(strncmp(entry->name,name,n)) continue;
        found=entry; ++matches;
        if(!entry->name[n]) break;
    }
    if(matches==1) return found;
    if(!matches) { *error=km_printf("unknown command: %s",name); return NULL; }
    KmBuf names={0};
    for(size_t i=0;i<km_command_count;++i) {
        if(strncmp(km_command_table[i]->name,name,n)) continue;
        if(km_buf_length(&names)) km_buf_add_string(&names,", ");
        km_buf_add_string(&names,km_command_table[i]->name);
    }
    *error=km_printf("ambiguous command: %s, could be: %s",name,km_buf_string(&names));
    km_buf_free(&names);
    return NULL;
}

KmCommand *km_command_new(KmArg *values, unsigned count, const char *file, unsigned line, char **error) {
    if(!count || !values[0].string) *error=km_strdup("no command");
    else {
        const KmCommandEntry *entry=km_command_find(values[0].string,error);
        if(entry) {
            char *problem;
            KmArgs *args=km_args_parse(&entry->args,values,count,&problem);
            if(!args) {
                *error=problem?km_printf("command %s: %s",entry->name,problem)
                              :km_printf("usage: %s %s",entry->name,entry->usage);
                km_free(problem);
                return NULL;
            }
            KmCommand *command=km_alloc(sizeof(*command));
            *command=(KmCommand){.entry=entry,.args=args,.file=file?km_strdup(file):NULL,.line=line};
            return command;
        }
    }
    for(unsigned i=0;i<count;++i) {
        km_free(values[i].string);
        if(values[i].commands) km_commands_free(values[i].commands);
        values[i]=(KmArg){0};
    }
    return NULL;
}
