/* SPDX-License-Identifier: MIT */
#ifndef KMUX_SORT_H
#define KMUX_SORT_H
#include "bindings.h"
#include "model.h"

/* Lists of what there is, in the order of -O and of the loops in formats. Free each list with
 * km_list_free(); the items are not copies. */
typedef enum { KM_SORT_NONE, KM_SORT_ACTIVITY, KM_SORT_CREATION, KM_SORT_INDEX, KM_SORT_MODIFIER,
               KM_SORT_NAME, KM_SORT_ORDER, KM_SORT_SIZE, KM_SORT_Z } KmSortOrder;
typedef struct { KmSortOrder order; bool reversed; } KmSort; /* zero: as they are */
KmSortOrder km_sort_order(const char *); /* KM_SORT_NONE if it is not one */
const char *km_sort_name(KmSortOrder);   /* "" for KM_SORT_NONE */

KmList km_sorted_buffers(const KmSort *);           /* KmBuffer */
KmList km_sorted_clients(const KmSort *);           /* KmClient, attached ones */
KmList km_sorted_sessions(const KmSort *);          /* KmSession */
KmList km_sorted_places(const KmSession * /* NULL: all */, const KmSort *); /* KmWinlink */
KmList km_sorted_panes(const KmSession *, const KmWindow *, const KmSort *); /* KmPane; both NULL: all */
KmList km_sorted_bindings(const char *table /* NULL: all */, const KmSort *); /* KmBinding */
bool km_sort_places_differ(const KmWinlink *, const KmWinlink *, KmSortOrder); /* not equal in this order */
int km_pane_level(const KmPane *);                  /* 0 is the top; tiled panes share the last one */
#endif
