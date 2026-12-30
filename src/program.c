/* SPDX-License-Identifier: ISC */
/* What a program finds when it starts follows spawn.c and job.c of tmux 3.8a:
 *
 * Copyright (c) 2019 Nicholas Marriott <nicholas.marriott@gmail.com>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF MIND, USE, DATA OR PROFITS, WHETHER
 * IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING
 * OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */
#define _GNU_SOURCE
#include "program.h"
#include "model.h"
#include <errno.h>
#include <fcntl.h>
#include <pty.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static const char *home_folder(void) {
    const char *home=getenv("HOME"); if(home && *home) return home;
    struct passwd *pw=getpwuid(getuid()); return pw?pw->pw_dir:NULL;
}
static struct winsize size_of(unsigned cols, unsigned rows, unsigned width, unsigned height) {
    return (struct winsize){.ws_row=(unsigned short)rows,.ws_col=(unsigned short)cols,.ws_xpixel=(unsigned short)width,.ws_ypixel=(unsigned short)height};
}
void km_program_size(int fd, unsigned cols, unsigned rows, unsigned width, unsigned height) {
    struct winsize size=size_of(cols,rows,width,height); if(fd>=0) ioctl(fd,TIOCSWINSZ,&size);
}
static void prepare_terminal(const KmProgram *p) {
    struct termios now; if(tcgetattr(0,&now)<0) _exit(1);
    if(p->keys) memcpy(now.c_cc,p->keys->c_cc,sizeof(now.c_cc));
    KmKey erase=(KmKey)km_options_number(km_server.options,"backspace");
    now.c_cc[VERASE]=erase>=0x7f?0177:(cc_t)erase; now.c_iflag|=IUTF8;
    if(tcsetattr(0,TCSANOW,&now)<0) _exit(1);
}
static _Noreturn void child(const KmProgram *p, const char *folder) {
    if(folder) km_environ_set(p->environ,"PWD",folder,false);
    if(p->prepare) prepare_terminal(p);
    km_signals_reset(); closefrom(3);
    char **vector=km_environ_vector(p->environ);
    clearenv(); for(char **v=vector;*v;++v) putenv(*v);
    if(p->count>1 || (p->count && p->direct)) { execvp(p->words[0],p->words); _exit(1); }
    const char *base=strrchr(p->shell,'/'); base=base && base[1]?base+1:p->shell;
    if(p->count) execl(p->shell,base,"-c",p->words[0],(char *)NULL);
    else { char *login=km_printf("-%s",base); execl(p->shell,login,(char *)NULL); }
    _exit(1);
}
int km_program_start(const KmProgram *p, pid_t *pid, char tty[64]) {
    int back=open(".",O_PATH|O_DIRECTORY|O_CLOEXEC); const char *folder=NULL,*places[]={p->folder,home_folder(),"/"};
    for(size_t i=0;i<KM_COUNT(places) && !folder;++i) if(places[i] && !chdir(places[i])) folder=places[i];
    struct winsize size=size_of(p->cols,p->rows,p->width,p->height);
    sigset_t all,old; sigfillset(&all); sigprocmask(SIG_BLOCK,&all,&old);
    int fd=-1; *pid=forkpty(&fd,tty,NULL,&size);
    if(!*pid) child(p,folder);
    int saved=errno; sigprocmask(SIG_SETMASK,&old,NULL);
    if(back>=0) { if(fchdir(back)<0 && chdir("/")<0) km_log("cannot go back to the first folder"); close(back); }
    errno=saved; return *pid<0?-1:fd;
}
