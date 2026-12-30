/* SPDX-License-Identifier: MIT */
#ifndef KMUX_PROGRAM_H
#define KMUX_PROGRAM_H
#include "environ.h"
#include <sys/types.h>
#include <termios.h>

/* Starts a program on a terminal of its own, for a pane or a popup. */
typedef struct {
    char *const *words; size_t count;   /* one is for the shell, more are run as they are, none is a login shell */
    bool direct;                        /* one word is a program too */
    const char *shell;                  /* its whole path */
    const char *folder;                 /* if it cannot be used, the home folder or / is */
    KmEnviron *environ;                 /* PWD is set in it; it stays the caller's */
    const struct termios *keys;         /* control characters of this terminal, may be NULL */
    bool prepare;                       /* set erase from the option backspace, and UTF-8 */
    unsigned cols,rows,width,height;    /* width and height in pixels, or 0 */
} KmProgram;
/* The descriptor of the terminal, or -1 with errno. tty gets its name and may be NULL. */
int km_program_start(const KmProgram *, pid_t *, char tty[64]);
void km_program_size(int fd, unsigned cols, unsigned rows, unsigned width, unsigned height);
#endif
