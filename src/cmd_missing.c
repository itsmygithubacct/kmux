/* SPDX-License-Identifier: MIT */
#include "cmd.h"

/* Commands that are not written yet, so that the program links. */
#define MISSING(run_) KmResult run_(KmCommand *command, KmItem *item) { \
    km_item_error(item,"%s: not implemented in kmux yet",command->entry->name); return KM_FAILED; }
MISSING(km_cmd_delete_buffer)
MISSING(km_cmd_list_buffers)
MISSING(km_cmd_load_buffer)
MISSING(km_cmd_paste_buffer)
MISSING(km_cmd_save_buffer)
MISSING(km_cmd_set_buffer)
MISSING(km_cmd_show_buffer)
