/* SPDX-License-Identifier: MIT */
#ifndef KMUX_LINKS_H
#define KMUX_LINKS_H
#include "base.h"
/* OSC 8 hyperlinks of one screen. Cells hold only the number. */
typedef struct KmLinks KmLinks;
KmLinks *km_links_new(void);
KmLinks *km_links_ref(KmLinks *);   /* grids that share cells share the table */
void km_links_free(KmLinks *);
void km_links_reset(KmLinks *);
uint32_t km_links_put(KmLinks *, const char *uri, const char *id); /* id may be "" */
/* external is unique across the server, for sending to a client's terminal. */
bool km_links_get(const KmLinks *, uint32_t link, const char **uri, const char **id,
                  const char **external);
#endif
