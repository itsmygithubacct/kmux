/* SPDX-License-Identifier: MIT */
#ifndef KMUX_JSON_H
#define KMUX_JSON_H
#include "base.h"

/* The part of JSON that tmux accepts, for layouts and display-message -j. The top is an object,
 * arrays hold only objects, numbers are 64-bit integers, there is no null and no empty string.
 * Escapes in strings are checked but stay as they are. */
typedef struct KmJson KmJson;
typedef enum { KM_JSON_STRING, KM_JSON_NUMBER, KM_JSON_BOOLEAN, KM_JSON_OBJECT, KM_JSON_ARRAY } KmJsonType;
KmJson *km_json_parse(const char *, char **error);       /* *error is tmux's text */
void km_json_free(KmJson *);
char *km_json_print(const KmJson *);                     /* keys sorted, no spaces */

const KmJson *km_json_find(const KmJson *object, const char *key); /* NULL if missing */
/* The first and next member of an array, NULL at the end. */
const KmJson *km_json_first(const KmJson *array);
const KmJson *km_json_next(const KmJson *member);
/* A value of one type. If it is missing or has another type, *error is tmux's text. */
bool km_json_string(const KmJson *object, const char *key, const char **out, char **error);
bool km_json_number(const KmJson *object, const char *key, int64_t *out, char **error);
bool km_json_boolean(const KmJson *object, const char *key, bool *out, char **error);
const KmJson *km_json_object(const KmJson *object, const char *key, char **error);
const KmJson *km_json_array(const KmJson *object, const char *key, char **error);
#endif
