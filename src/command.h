/* SPDX-License-Identifier: MIT */
#ifndef KMUX_COMMAND_H
#define KMUX_COMMAND_H
#include "args.h"
#include "types.h"

/* The command language: text to a list of commands. Running them is in queue.h. */
typedef enum { KM_DONE, KM_FAILED=-1, KM_WAIT=1, KM_STOP=2 } KmResult;
typedef enum { KM_TARGET_NONE, KM_TARGET_SESSION, KM_TARGET_WINDOW, KM_TARGET_PANE } KmTargetType;
enum { KM_FIND_PREFER_UNATTACHED=1, KM_FIND_QUIET=2, KM_FIND_WINDOW_INDEX=4,
       KM_FIND_DEFAULT_MARKED=8, KM_FIND_EXACT_SESSION=0x10, KM_FIND_EXACT_WINDOW=0x20,
       KM_FIND_CANFAIL=0x40 };
typedef struct { char flag; KmTargetType type; unsigned flags; } KmTargetSpec;
enum { KM_CMD_START_SERVER=1, KM_CMD_READONLY=2, KM_CMD_AFTER_HOOK=4,
       KM_CMD_CLIENT_CFLAG=8, KM_CMD_CLIENT_TFLAG=0x10, KM_CMD_CLIENT_CANFAIL=0x20 };
typedef struct KmCommand KmCommand;
typedef struct KmCommandEntry {
    const char *name,*alias; /* alias may be NULL */
    KmArgSpec args;
    const char *usage;       /* without the name, as list-commands prints it */
    KmTargetSpec source,target;
    unsigned flags;
    KmResult (*run)(KmCommand *, KmItem *);
} KmCommandEntry;
/* All commands, sorted by name. Defined in command_table.c. */
extern const KmCommandEntry *const km_command_table[];
extern const size_t km_command_count;

struct KmCommand { const KmCommandEntry *entry; KmArgs *args; char *file; unsigned line; unsigned group;
                   bool verbose; /* parsed with KM_PARSE_VERBOSE; source-file passes it on */ };
/* Counted, because a key binding can be removed by the command it runs. Commands from one line
 * share a group: if one fails, the rest of the group is skipped. */
KmCommandList *km_commands_new(void);
KmCommandList *km_commands_ref(KmCommandList *);
void km_commands_free(KmCommandList *);
void km_commands_append(KmCommandList *, KmCommand *);        /* takes ownership */
void km_commands_join(KmCommandList *, KmCommandList *from);  /* moves; from is left empty */
void km_commands_join_group(KmCommandList *, KmCommandList *from); /* the same, into one group */
/* With %1 to %9 and %% replaced in all arguments, see km_template_replace(). */
KmCommandList *km_commands_copy(const KmCommandList *, char *const *with, unsigned count);
size_t km_commands_count(const KmCommandList *);
KmCommand *km_commands_at(const KmCommandList *, size_t);
/* " ; " between commands and " ;; " between groups, or if escaped " \\; " everywhere. */
char *km_commands_print(const KmCommandList *, bool escaped);
/* Takes ownership of what is inside values. */
KmCommand *km_command_new(KmArg *values, unsigned count, const char *file, unsigned line, char **error);
void km_command_free(KmCommand *);
char *km_command_print(const KmCommand *);
/* Exact name, alias or unique prefix. *error is "unknown command: x" or
 * "ambiguous command: x, could be: a, b". */
const KmCommandEntry *km_command_find(const char *, char **error);

typedef struct {
    const char *file; unsigned line;       /* file may be NULL */
    enum { KM_PARSE_ONLY=1,                /* check, do not set variables */
           KM_PARSE_NO_ALIAS=2,
           KM_PARSE_ONE_GROUP=4,           /* set for text that is not a file */
           KM_PARSE_VERBOSE=8 } flags;     /* call print */
    void *data;
    char *(*expand)(void *data, const char *format);        /* %if and friends */
    char *(*variable)(void *data, const char *name);        /* $NAME and ${NAME}; NULL if unset */
    void (*assign)(void *data, const char *name, const char *value, bool hidden);
    char *(*alias)(void *data, const char *name);           /* command-alias; NULL if none */
    void (*print)(void *data, const char *text);            /* source-file -v, one line per group */
} KmParseInput;
/* NULL and *error (with "file:line: " if a file is given) if the text is wrong. An empty
 * text gives an empty list. */
KmCommandList *km_parse_text(const char *text, size_t length, const KmParseInput *, char **error);
/* Arguments that came from a command line: a trailing ; separates commands. The values stay the
 * caller's. Any callback may be NULL. */
KmCommandList *km_parse_arguments(KmArg *values, unsigned count, const KmParseInput *, char **error);
#endif
