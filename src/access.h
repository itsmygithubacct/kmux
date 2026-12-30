/* SPDX-License-Identifier: MIT */
#ifndef KMUX_ACCESS_H
#define KMUX_ACCESS_H
#include "queue.h"

/* Who may use the server besides its owner and root, see server-access. An entry for a user wins over one
 * for the client's group. */
typedef struct { uint32_t id; bool group; } KmAccessId;
bool km_access_join(KmClient *);   /* false if it may not. Makes it read-only if the entry says so. */
bool km_access_known(KmAccessId);
void km_access_allow(KmAccessId);
void km_access_deny(KmAccessId);   /* clients that are not allowed any more have to leave */
void km_access_write(KmAccessId, bool); /* or read-only; for an entry that exists */
void km_access_print(KmItem *);
#endif
