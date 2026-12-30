/* SPDX-License-Identifier: ISC */
/* What panes contain, following cmd-capture-pane.c and cmd-pipe-pane.c of tmux 3.8a.
 *
 * Copyright (c) 2007 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "cmd.h"
#include "buffers.h"
#include "control.h"
#include "links.h"
#include "loop.h"
#include "mode.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <paths.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* What panes contain: capture-pane, clear-history and pipe-pane. */

/* ---- capture-pane */
/* -S and -E: a line, where 0 is the first visible one and "-" the end of everything. Only in kmux a column can follow
 * after a dot: the first cell for -S, the one after the last for -E. */
static unsigned line_argument(KmItem *item, char flag, const KmGrid *grid, bool top, unsigned *col) {
    const char *text=km_args_get(item->command->args,flag); int64_t n; unsigned history=km_grid_history(grid),last=history+km_grid_rows(grid)-1;
    if(text && !strcmp(text,"-")) return top?0:last;
    char *expanded=text?km_expand_target(item,text):NULL,*dot=expanded?strchr(expanded,'.'):NULL; int64_t x=-1;
    if(dot) *dot=0;
    bool good=expanded && km_number(expanded,INT_MIN,SHRT_MAX,&n,NULL) && (!dot || km_number(dot+1,0,KM_GRID_MAX,&x,NULL));
    km_free(expanded);
    if(!good) return top?history:last;
    if(n<0 && -n>(int64_t)history) return 0;
    int64_t row=(int64_t)history+n;
    if(row>(int64_t)last) return last;
    if(x>=0) *col=x<(int64_t)km_grid_cols(grid)?(unsigned)x:km_grid_cols(grid);
    return (unsigned)row;
}
/* -H: the addresses of the links in a row that were not printed before. */
static char *links_text(const KmGrid *grid, const KmLinks *links, unsigned row, uint32_t *seen, unsigned *count) {
    KmBuf out={0}; const char *uri; unsigned cells=km_grid_line_flags(grid,row)&KM_LINE_LINK?km_grid_line_cells(grid,row):0;
    for(unsigned x=0;x<cells;++x) {
        KmCell cell; unsigned i=0; km_grid_get(grid,x,row,&cell);
        if(!cell.link) continue;
        while(i<*count && seen[i]!=cell.link) ++i;
        if(i<*count || !km_links_get(links,cell.link,&uri,NULL,NULL)) continue;
        if(*count==km_grid_cols(grid)) break;
        seen[(*count)++]=cell.link;
        if(km_buf_length(&out)) km_buf_add_byte(&out,' ');
        km_buf_add_string(&out,uri);
    }
    return km_buf_take(&out);
}
static void add_line_flags(KmBuf *out, unsigned flags) {
    static const struct { unsigned flag; char letter; } letters[]={{KM_LINE_DEAD,'D'},{KM_LINE_LINK,'H'},{KM_LINE_OUTPUT,'O'},
        {KM_LINE_PROMPT,'P'},{KM_LINE_WRAPPED,'W'},{KM_LINE_EXTENDED,'X'}};
    bool any=false;
    for(size_t i=0;i<KM_COUNT(letters);++i) if(flags&letters[i].flag) { km_buf_add_byte(out,(uint8_t)letters[i].letter); any=true; }
    km_buf_add_string(out,any?" ":"- ");
}
/* -M: what a mode shows, if it is one with text of its own. */
static const KmScreen *shown(const KmArgs *args, KmPane *pane) {
    return km_args_has(args,'M') && pane->mode && pane->mode->screen?pane->mode->screen(pane):pane->screen;
}
static bool capture_lines(KmItem *item, KmPane *pane, KmBuf *out) {
    const KmArgs *args=item->command->args; const KmScreen *screen=shown(args,pane); const KmGrid *grid=screen->grid;
    if(km_args_has(args,'a')) {
        screen=pane->screen; grid=screen->saved_grid;
        if(!grid) { if(!km_args_has(args,'q')) km_item_error(item,"no alternate screen"); return km_args_has(args,'q'); }
    }
    unsigned cols=km_grid_cols(grid),from=0,to=cols,history=km_grid_history(grid),flags=0,count=0;
    unsigned top=line_argument(item,'S',grid,true,&from),bottom=line_argument(item,'E',grid,false,&to);
    if(bottom<top) { unsigned t=bottom; bottom=top; top=t; from=0; to=cols; }
    bool join=km_args_has(args,'J'),links=km_args_has(args,'H');
    if(km_args_has(args,'e')) flags|=KM_TEXT_ESCAPES;
    if(km_args_has(args,'C')) flags|=KM_TEXT_OCTAL;
    if(!join && !km_args_has(args,'T')) flags|=KM_TEXT_EMPTY_CELLS;
    if(!join && !km_args_has(args,'N')) flags|=KM_TEXT_TRIM;
    uint32_t *seen=links?km_alloc((cols+1)*sizeof(*seen)):NULL; KmCell last=KM_CELL_DEFAULT;
    for(unsigned row=top;row<=bottom;++row) {
        unsigned x=row==top?from:0,end=row==bottom?to:cols;
        char *text=links?links_text(grid,screen->links,row,seen,&count):km_grid_text(grid,screen->links,x,row,end>x?end-x:0,flags,&last);
        unsigned line=km_grid_line_flags(grid,row);
        if(links && !*text) { km_free(text); continue; }
        if(km_args_has(args,'L')) km_buf_printf(out,"%d ",(int)row-(int)history);
        if(km_args_has(args,'I')) km_buf_printf(out,"%lld ",(long long)km_grid_line_time(grid,row));
        if(km_args_has(args,'F')) add_line_flags(out,line);
        km_buf_add_string(out,text); km_free(text);
        if(!join || !(line&KM_LINE_WRAPPED)) km_buf_add_byte(out,'\n');
    }
    km_free(seen);
    return true;
}
/* -P: the start of a sequence that is not complete. */
static void capture_pending(const KmArgs *args, const KmPane *pane, KmBuf *out) {
    const KmBuf *pending=km_vt_pending(pane->vt); if(!pending) return;
    const uint8_t *bytes=km_buf_data(pending); size_t n=km_buf_length(pending);
    if(!km_args_has(args,'C')) { km_buf_add(out,bytes,n); return; }
    for(size_t i=0;i<n;++i) {
        if(bytes[i]>=' ' && bytes[i]<0x80 && bytes[i]!='\\') km_buf_add_byte(out,bytes[i]); else km_buf_printf(out,"\\%03o",bytes[i]);
    }
}
static bool print_capture(KmItem *item, KmBuf *text) {
    KmClient *client=item->client; size_t n=km_buf_length(text); const uint8_t *bytes=km_buf_data(text);
    if(n && bytes[n-1]=='\n') --n;
    if(client && client->flags&KM_CLIENT_CONTROL) { km_control_line(client,"%.*s",(int)n,n?(const char *)bytes:""); return true; }
    if(!client || client->session) { km_item_error(item,"can't write to client"); return false; }
    if(n) km_client_output(client,1,bytes,n);
    km_client_output(client,1,"\n",1);
    return true;
}
KmResult km_cmd_capture_pane(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmPane *pane=item->target.pane; KmBuf text={0}; bool good=true; char *error=NULL;
    if(km_args_has(args,'R')) { char *dump=km_grid_dump(pane->screen->grid,pane->screen->links); km_buf_add_string(&text,dump); km_free(dump); }
    else if(km_args_has(args,'P') && !km_args_has(args,'H')) capture_pending(args,pane,&text);
    else good=capture_lines(item,pane,&text);
    if(good && km_args_has(args,'p')) good=print_capture(item,&text);
    else if(good && !km_buffers_set(km_args_get(args,'b'),km_buf_data(&text),km_buf_length(&text),&error)) {
        km_item_error(item,"%s",error); km_free(error); good=false;
    }
    km_buf_free(&text);
    return good?KM_DONE:KM_FAILED;
}
KmResult km_cmd_clear_history(KmCommand *command, KmItem *item) {
    KmPane *pane=item->target.pane;
    km_mode_close_all(pane); km_grid_clear_history(pane->screen->grid);
    if(km_args_has(command->args,'H')) km_links_reset(pane->screen->links);
    km_pane_redraw(pane);
    return KM_DONE;
}

/* ---- pipe-pane */
static _Noreturn void run_pipe(const char *command, int fd, bool in, bool out) {
    if(setpgid(0,0)<0) _exit(1);
    int null=open(_PATH_DEVNULL,O_RDWR); if(null<0) _exit(1);
    if(dup2(out?fd:null,0)<0 || dup2(in?fd:null,1)<0 || dup2(null,2)<0) _exit(1);
    closefrom(3); execl(_PATH_BSHELL,"sh","-c",command,(char *)NULL); _exit(1);
}
KmResult km_cmd_pipe_pane(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; KmPane *pane=item->target.pane; const char *text=km_args_string(args,0); bool had=pane->pipe!=NULL; int fds[2];
    if(pane->closed || pane->dead) { km_item_error(item,"target pane has exited"); return KM_FAILED; }
    if(had && !km_pane_set_pipe(pane,-1,false,false)) return KM_DONE;
    if(!text || !*text) return KM_DONE;
    /* With -o one key can turn it on and off. */
    if(km_args_has(args,'o') && had) return KM_DONE;
    bool in=km_args_has(args,'I'),out=!in || km_args_has(args,'O');
    if(socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,fds)<0) { km_item_error(item,"socketpair error: %s",strerror(errno)); return KM_FAILED; }
    KmScope scope=km_target_scope(item); KmFormat *format=km_item_format(item,&scope); char *shell=km_format_expand_time(format,text);
    km_format_free(format);
    sigset_t all,old; sigfillset(&all); sigprocmask(SIG_BLOCK,&all,&old);
    pid_t pid=fork(); int saved=errno;
    if(!pid) { km_signals_reset(); run_pipe(shell,fds[1],in,out); }
    sigprocmask(SIG_SETMASK,&old,NULL); km_free(shell); close(fds[1]);
    if(pid<0) { km_item_error(item,"fork error: %s",strerror(saved)); close(fds[0]); return KM_FAILED; }
    int flags=fcntl(fds[0],F_GETFL); if(flags>=0) fcntl(fds[0],F_SETFL,flags|O_NONBLOCK);
    km_pane_set_pipe(pane,fds[0],in,out); pane->pipe_pid=pid;
    return KM_DONE;
}
