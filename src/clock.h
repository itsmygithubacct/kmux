/* SPDX-License-Identifier: MIT */
#ifndef KMUX_CLOCK_H
#define KMUX_CLOCK_H
#include "mode.h"
/* Big digits, five by five cells. The clock shows the time with them and display-panes the pane numbers. */
extern const KmMode km_clock_mode,km_panes_mode;
enum { KM_BIG_SIZE=5, KM_BIG_STEP=6 /* columns to the next one */ };
/* Puts the cell wherever a digit, a colon or one of A, P and M has a dot. False if there is no such sign. */
bool km_big_sign(KmScreen *, unsigned x, unsigned y, char sign, const KmCell *);
#endif
