/* SPDX-License-Identifier: MIT */
#ifndef KMUX_VARIABLES_H
#define KMUX_VARIABLES_H
#include "buffers.h"
#include "model.h"

/* What #{pane_id} and the other names mean, and the loops, options, jobs and searches of formats. */
void km_variables_init(void); /* gives them to format.h; call once, before the first format */
/* For km_item_format(): mouse_x, mouse_word and so on. Adds nothing if the event is not valid. */
void km_variables_add_mouse(KmFormat *, const KmMouse *, const KmClient *);
/* buffer_name and so on for another buffer than the newest. */
void km_variables_add_buffer(KmFormat *, const KmBuffer *);
void km_variables_client_gone(const KmClient *); /* drops its #(...) */
char *km_window_name_from(const char *command); /* "exec /bin/vi x" gives "vi" */
bool km_mouse_position(const KmPane *, const KmMouse *, bool last, unsigned *x, unsigned *y); /* false if outside */
char *km_grid_word_at(const KmGrid *, unsigned x, unsigned row);  /* NULL on a separator */
char *km_grid_line_at(const KmGrid *, unsigned row);

/* variables_jobs.c */
char *km_format_job(const KmScope *, const char *command, bool now);
#endif
