/* SPDX-License-Identifier: MIT */
#ifndef KMUX_LINKS_H
#define KMUX_LINKS_H
#include "base.h"
/* OSC 8 hyperlinks of one screen. Cells hold only the number. All tables together keep
 * the newest 4999 links, so an old number may no longer be found. */
typedef struct KmLinks KmLinks;
KmLinks *km_links_new(void);
KmLinks *km_links_ref(KmLinks *);   /* grids that share cells share the table */
void km_links_free(KmLinks *);
void km_links_reset(KmLinks *);
/* id may be "". Links without one are never the same link, even with the same address.
 * Returns 0 if the address is too long. */
uint32_t km_links_put(KmLinks *, const char *uri, const char *id);
/* external is unique across the server, for sending to a client's terminal. Any of the
 * three may be NULL. */
bool km_links_get(const KmLinks *, uint32_t link, const char **uri, const char **id,
                  const char **external);
#endif
