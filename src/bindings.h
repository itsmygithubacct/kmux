/* SPDX-License-Identifier: MIT */
#ifndef KMUX_BINDINGS_H
#define KMUX_BINDINGS_H
#include "command.h"
#include "keys.h"

/* What each key does. A key is looked up in one table: "prefix" after the prefix key, "root"
 * without it, "copy-mode" in copy mode, or any other the user makes. */
typedef struct {
    KmKey key;                   /* without KM_KEY_FLAGS */
    char *table,*note;           /* note may be NULL */
    bool repeat;                 /* bind-key -r */
    KmCommandList *commands;
} KmBinding;
void km_bindings_init(void);     /* the defaults, before any configuration is read */
bool km_bindings_table(const char *name); /* is there such a table? */
size_t km_bindings_tables(void);
const char *km_bindings_table_name(size_t); /* in order of name */
KmBinding *km_bindings_find(const char *table, KmKey); /* NULL if there is none */
const KmBinding *km_bindings_default(const char *table, KmKey); /* what it was before any configuration, or NULL */
size_t km_bindings_count(const char *table);
KmBinding *km_bindings_at(const char *table, size_t); /* in order of key */
/* What bind-key does. False with tmux's error, such as "unknown key: x". */
bool km_bindings_bind(const KmArgs *, const KmParseInput *, char **error);
/* Takes the list. commands NULL only changes the note and repeat of a key that is bound. */
void km_bindings_add(const char *table, KmKey, const char *note, bool repeat, KmCommandList *commands);
void km_bindings_remove(const char *table, KmKey);
void km_bindings_remove_table(const char *table);
/* Back to the default, or gone if it has none. */
void km_bindings_reset(const char *table, KmKey);
void km_bindings_reset_table(const char *table);
/* Called when a table is gone, so that clients leave it. */
void km_bindings_on_remove(void (*)(const char *table));
#endif
