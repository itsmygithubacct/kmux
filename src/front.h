/* SPDX-License-Identifier: MIT */
#ifndef KMUX_FRONT_H
#define KMUX_FRONT_H
#include "base.h"
/* The client process: everything a kmux command does outside the server. Returns the exit
 * status. flags are KM_CLIENT_*; path is the socket. */
int km_front_run(int argc, char **argv, unsigned flags, const char *features, char *path);
#endif
