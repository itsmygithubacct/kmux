/* SPDX-License-Identifier: MIT */
#ifndef KMUX_OPTIONS_H
#define KMUX_OPTIONS_H
#include "command.h"
#include "style.h"
#include "types.h"

typedef enum { KM_OPTION_STRING, KM_OPTION_NUMBER, KM_OPTION_KEY, KM_OPTION_COLOUR, KM_OPTION_FLAG,
               KM_OPTION_CHOICE, KM_OPTION_COMMAND } KmOptionType;
enum { KM_SCOPE_SERVER=1, KM_SCOPE_SESSION=2, KM_SCOPE_WINDOW=4, KM_SCOPE_PANE=8 };
enum { KM_OPTION_ARRAY=1, KM_OPTION_HOOK=2, KM_OPTION_STYLE=4 };
typedef struct {
    const char *name,*alternative; KmOptionType type; unsigned scope,flags;
    int64_t low,high; const char *const *choices;
    const char *default_text; int64_t default_number; const char *const *default_array;
    const char *separator,*pattern,*unit,*help;
} KmOptionEntry;
/* Every option and hook of tmux 3.8a, sorted by name. Defined in options_table.c. */
extern const KmOptionEntry km_option_table[];
extern const size_t km_option_count;

typedef struct KmOption KmOption;
/* One set of options. Values that are not set here come from the parent. */
KmOptions *km_options_new(KmOptions *parent);
void km_options_free(KmOptions *);
void km_options_defaults(KmOptions *, unsigned scope);
void km_options_set_parent(KmOptions *, KmOptions *);

/* Lookups by the exact name. Asking for the wrong type is a bug and aborts. */
const char *km_options_string(const KmOptions *, const char *name);
int64_t km_options_number(const KmOptions *, const char *name); /* also key, colour, flag, choice */
/* The word chosen for a KM_OPTION_CHOICE. */
const char *km_option_choice(const KmOptions *, const char *name);
KmCommandList *km_options_command(const KmOptions *, const char *name);
/* Expands formats in the style with this scope. Cached if the text has none. */
bool km_options_style(KmOptions *, const char *name, const KmScope *, KmStyle *out);

KmOption *km_options_get(const KmOptions *, const char *name);      /* here or in a parent */
KmOption *km_options_get_only(const KmOptions *, const char *name); /* here */
const char *km_option_name(const KmOption *);
const KmOptionEntry *km_option_entry(const KmOption *);             /* NULL for an @user option */
char *km_option_text(const KmOption *, int index, bool numeric);    /* index -1 for a whole option */
/* Array items in order. Returns the next index above previous, or -1. Start with -1. */
int km_option_next(const KmOption *, int previous);
const char *km_option_item(const KmOption *, int index);
KmCommandList *km_option_item_command(const KmOption *, int index);
void km_options_each(const KmOptions *, void (*visit)(void *, KmOption *), void *data); /* by name */

/* As set-option does it. name may be a unique prefix and may end in [index]. value NULL toggles a
 * flag. Errors are tmux's: "invalid option: x", "ambiguous option: x", "value is invalid: x"... */
bool km_options_set(KmOptions *, const char *name, const char *value, bool append, char **error);
void km_options_set_number(KmOptions *, const char *name, int64_t);
bool km_options_unset(KmOptions *, const char *name, char **error);
/* Which table an option name belongs to, for -s, -g, -w and -p. */
const KmOptionEntry *km_option_match(const char *text, int *index, bool *ambiguous);
/* Called after any change, so the server can apply it. */
void km_options_on_change(void (*)(KmOptions *, const char *name));
#endif
