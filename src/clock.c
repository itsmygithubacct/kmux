/* SPDX-License-Identifier: ISC */
/* The digits, sizes and times of the clock follow window-clock.c of tmux 3.8a:
 *
 * Copyright (c) 2009 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "clock.h"
#include "loop.h"
#include "style.h"
#include <string.h>
#include <time.h>

typedef struct { KmPane *pane; KmTimer timer; time_t shown; } Clock;

bool km_big_sign(KmScreen *s, unsigned x, unsigned y, char sign, const KmCell *cell) {
    static const char signs[]="0123456789:APM";
    static const char *const dots[]={
        "#####" "#   #" "#   #" "#   #" "#####",  "    #" "    #" "    #" "    #" "    #",  "#####" "    #" "#####" "#    " "#####",
        "#####" "    #" "#####" "    #" "#####",  "#   #" "#   #" "#####" "    #" "    #",  "#####" "#    " "#####" "    #" "#####",
        "#####" "#    " "#####" "#   #" "#####",  "#####" "    #" "    #" "    #" "    #",  "#####" "#   #" "#####" "#   #" "#####",
        "#####" "#   #" "#####" "    #" "#####",  "     " "  #  " "     " "  #  " "     ",  "#####" "#   #" "#####" "#   #" "#   #",
        "#####" "#   #" "#####" "#    " "#    ",  "#   #" "## ##" "# # #" "#   #" "#   #"};
    const char *at=sign?strchr(signs,sign):NULL; if(!at) return false;
    const char *dot=dots[at-signs];
    for(unsigned i=0;i<KM_BIG_SIZE*KM_BIG_SIZE;++i) if(dot[i]=='#') { km_screen_move(s,(int)(x+i%KM_BIG_SIZE),(int)(y+i/KM_BIG_SIZE)); km_screen_put_cell(s,cell); }
    return true;
}
static void time_text(char out[64], int64_t style, time_t now) {
    static const char *const formats[]={"%l:%M ","%H:%M","%l:%M:%S ","%H:%M:%S"}; struct tm tm; localtime_r(&now,&tm);
    if(!strftime(out,60,formats[style<0 || style>3?1:style],&tm)) *out=0;
    if(style==0 || style==2) strcat(out,tm.tm_hour>=12?"PM":"AM"); /* %p depends on the language */
}
static void draw(KmPane *p) {
    KmScreen *s=p->mode_screen; const KmOptions *options=p->window->options; const KmScope scope=km_scope(NULL,NULL,NULL,p); KmStyle style; char text[64];
    km_options_style(p->window->options,"clock-mode-colour",&scope,&style); time_text(text,km_options_number(options,"clock-mode-style"),time(NULL));
    unsigned length=(unsigned)strlen(text); KmCell cell=KM_CELL_DEFAULT; cell.flags|=KM_CELL_NOPALETTE; cell.fg=style.cell.fg;
    km_screen_clear(s,0,0,s->cols,s->rows,KM_COLOUR_DEFAULT); ++s->revision;
    if(s->cols<KM_BIG_STEP*length || s->rows<KM_BIG_SIZE+1) {
        if(s->cols>=length && s->rows) { km_screen_move(s,(int)(s->cols/2-length/2),(int)(s->rows/2)); km_screen_put_text(s,&cell,text,(int)length); }
    } else {
        unsigned x=s->cols/2-KM_BIG_STEP/2*length,y=s->rows/2-3; cell.bg=cell.fg; cell.text[0]='#';
        for(const char *c=text;*c;++c,x+=KM_BIG_STEP) km_big_sign(s,x,y,*c,&cell);
    }
    km_pane_redraw(p);
}
static void start_timer(Clock *);
static void tick(void *data) {
    Clock *c=data; time_t now=time(NULL);
    if(now%60!=c->shown%60) { c->shown=now; draw(c->pane); }
    start_timer(c);
}
/* To the next full second. */
static void start_timer(Clock *c) {
    struct timespec now; clock_gettime(CLOCK_REALTIME,&now); km_timer_start(&c->timer,1000-(uint64_t)now.tv_nsec/1000000,tick,c);
}
static bool clock_open(KmPane *p, KmItem *item, const KmScope *scope, KmArgs *args) {
    Clock *c=km_alloc(sizeof(*c)); (void)item; (void)scope; (void)args;
    *c=(Clock){.pane=p,.shown=time(NULL)}; p->mode_data=c; p->mode_screen=km_screen_new(p->cols,p->rows,0); p->mode_screen->mode&=~(uint32_t)KM_MODE_CURSOR;
    draw(p); start_timer(c); return true;
}
static void clock_close(KmPane *p) { Clock *c=p->mode_data; km_timer_stop(&c->timer); km_free(c); }
static void clock_resize(KmPane *p, unsigned cols, unsigned rows) { km_screen_resize(p->mode_screen,cols,rows,false); draw(p); }
static void clock_key(KmPane *p, KmClient *c, KmKey key, const KmMouse *m) { (void)c; (void)key; (void)m; km_mode_close(p); }
const KmMode km_clock_mode={.name="clock-mode",.open=clock_open,.close=clock_close,.resize=clock_resize,.key=clock_key};
