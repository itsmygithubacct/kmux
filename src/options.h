/* SPDX-License-Identifier: MIT */
#ifndef KMUX_OPTIONS_H
#define KMUX_OPTIONS_H
#include "command.h"
#include "format.h"
#include "style.h"
#include "types.h"

typedef enum { KM_OPTION_STRING, KM_OPTION_NUMBER, KM_OPTION_KEY, KM_OPTION_COLOUR, KM_OPTION_FLAG,
               KM_OPTION_CHOICE, KM_OPTION_COMMAND } KmOptionType;
enum { KM_SCOPE_SERVER=1, KM_SCOPE_SESSION=2, KM_SCOPE_WINDOW=4, KM_SCOPE_PANE=8 };
enum { KM_OPTION_ARRAY=1, KM_OPTION_HOOK=2, KM_OPTION_STYLE=4,
       KM_OPTION_COLOUR_TEXT=8 /* a string that is one colour, maybe after expanding it */,
       KM_OPTION_OWN=16 /* tmux does not have it: only its whole name counts, so that short names mean what they do there */ };
typedef struct {
    const char *name,*alternative; KmOptionType type; unsigned scope,flags;
    int64_t low,high; const char *const *choices;
    const char *default_text; int64_t default_number; const char *const *default_array;
    const char *separator,*pattern,*unit,*help;
} KmOptionEntry;
/* Every option and hook of tmux 3.8a, in the order show-options prints them. In options_table.c. */
extern const KmOptionEntry km_option_table[];
extern const size_t km_option_count;
extern const char *const km_option_spellings[][2]; /* other spelling and real name; ends with NULL */
const KmOptionEntry *km_option_find(const char *name); /* exact, NULL if there is none */
char *km_option_default_text(const KmOptionEntry *);   /* not for arrays with default_array */
int km_option_choice(const KmOptionEntry *, const char *value, char **error); /* number, or -1 */

typedef struct KmOption KmOption;
/* One set of options. Values that are not set here come from the parent. */
KmOptions *km_options_new(KmOptions *parent);
void km_options_free(KmOptions *);
void km_options_defaults(KmOptions *, unsigned scope); /* every option that has this scope bit */
KmOptions *km_options_parent(const KmOptions *);
void km_options_set_parent(KmOptions *, KmOptions *);

/* Lookups by the exact name. Asking for the wrong type is a bug and aborts. */
const char *km_options_string(const KmOptions *, const char *name);
int64_t km_options_number(const KmOptions *, const char *name); /* also key, colour, flag, choice */
/* The word chosen for a KM_OPTION_CHOICE. */
const char *km_options_choice(const KmOptions *, const char *name);
KmCommandList *km_options_command(const KmOptions *, const char *name);
/* Expands formats in the style with this scope. Cached if the text has none. If the option is missing or
 * wrong the result is the default style and false. */
bool km_options_style(KmOptions *, const char *name, const KmScope *, KmStyle *out);
/* The same with the variables of this format, which may be NULL. */
bool km_options_style_format(KmOptions *, const char *name, KmFormat *, KmStyle *out);

KmOption *km_options_get(const KmOptions *, const char *name);      /* here or in a parent */
KmOption *km_options_get_only(const KmOptions *, const char *name); /* here */
const char *km_option_name(const KmOption *);
const KmOptionEntry *km_option_entry(const KmOption *);             /* NULL for an @user option */
/* Arrays have items by key: a number as in status-format[1] or any other text. Keys are in order,
 * numbers first. "01" means "1". */
char *km_option_text(const KmOption *, const char *key /* NULL for all */, bool numeric);
const char *km_option_next(const KmOption *, const char *previous); /* key; start with NULL, ends with NULL */
bool km_option_has(const KmOption *, const char *key);               /* of any type */
const char *km_option_item(const KmOption *, const char *key);      /* NULL if not there, or not text */
int64_t km_option_item_number(const KmOption *, const char *key, int64_t missing);
KmCommandList *km_option_item_command(const KmOption *, const char *key);
/* Lists leave out options that only kmux has until somebody changes them, so that they are the lists of tmux. */
bool km_option_listed(const KmOption *);
void km_options_each(const KmOptions *, void (*visit)(void *, KmOption *), void *data); /* by name, those that are listed */
/* False if no set can have an option of this name, so that formats need not look in all of them for each variable. */
bool km_options_may_have(const char *name);
/* The value of "name" or "name[key]" as formats show it, NULL if there is no such option. */
char *km_options_text(const KmOptions *, const char *name);

/* As set-option does it. name may be a unique prefix and may end in [key]. value NULL toggles a
 * flag. Errors are tmux's: "invalid option: x", "ambiguous option: x", "value is invalid: x"... */
bool km_options_set(KmOptions *, const char *name, const char *value, bool append, char **error);
void km_options_set_number(KmOptions *, const char *name, int64_t);
void km_options_set_string(KmOptions *, const char *name, const char *); /* exact name, no checks */
bool km_options_unset(KmOptions *, const char *name, char **error);
/* The full name of an option or @option, and its array key or NULL. The caller frees both. NULL if there is
 * no such option or several. */
char *km_option_match(const char *text, char **key, bool *ambiguous);
/* Called after any change, so the server can apply it. */
void km_options_on_change(void (*)(KmOptions *, const char *name));

/* For hooks. Data of the owner's choice goes with the option and is freed with it. */
void *km_option_data(const KmOption *);
void km_option_set_data(KmOption *, void *, void (*release)(void *));
void km_option_fired(KmOption *);                  /* counts, for list-hooks */
unsigned km_option_fire_count(const KmOption *);
int64_t km_option_fire_time(const KmOption *);
#endif
