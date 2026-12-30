/* SPDX-License-Identifier: MIT */
#ifndef KMUX_ENVIRON_H
#define KMUX_ENVIRON_H
#include "base.h"
#include "types.h"
/* Environment variables, by name. A name can be recorded as unset, which hides the
 * global value; and as hidden, which keeps it from programs. */
KmEnviron *km_environ_new(void);
void km_environ_free(KmEnviron *);
void km_environ_copy(const KmEnviron *from, KmEnviron *to);
bool km_environ_find(const KmEnviron *, const char *name, const char **value /* NULL if unset */, bool *hidden);
const char *km_environ_get(const KmEnviron *, const char *name); /* NULL if absent or unset */
void km_environ_set(KmEnviron *, const char *name, const char *value, bool hidden);
void km_environ_put(KmEnviron *, const char *assignment, bool hidden); /* "NAME=value" */
void km_environ_clear(KmEnviron *, const char *name);   /* record as unset */
void km_environ_remove(KmEnviron *, const char *name);
/* update-environment: patterns from the option, values from the client. */
void km_environ_update(const char *const *patterns, size_t count, const KmEnviron *from, KmEnviron *to);
void km_environ_each(const KmEnviron *, void (*)(void *, const char *name, const char *value, bool hidden), void *);
char **km_environ_vector(const KmEnviron *);            /* for exec, without hidden ones; free each and all */
#endif
