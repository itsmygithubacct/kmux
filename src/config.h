/* SPDX-License-Identifier: MIT */
#ifndef KMUX_CONFIG_H
#define KMUX_CONFIG_H
#include "queue.h"
/* Configuration files, at the start and for source-file. */
typedef struct {
    KmItem *after;               /* its commands run right after this one; NULL: the server's queue */
    KmClient *client;            /* for formats in %if; may be NULL */
    const KmScope *current;      /* may be NULL */
    bool quiet;                  /* a missing file is no error */
    bool parse_only,verbose;     /* source-file -n and -v */
} KmConfigLoad;
/* False and *error if the file cannot be read or has a mistake; then nothing is run. */
bool km_config_file(const char *path, const KmConfigLoad *, char **error);
bool km_config_text(const char *text, size_t, const char *name, const KmConfigLoad *, char **error);
/* What a parser needs to know about variables, formats and aliases. */
KmParseInput km_config_parse_input(KmConfigLoad *, const char *file);
void km_config_start(KmClient *first); /* reads km_server.config_files; the client waits */
void km_config_add_error(const char *, ...) KM_PRINTF(1,2);
void km_config_show_errors(KmSession *); /* once somebody is there to see them */
#endif
