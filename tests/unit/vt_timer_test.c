/* SPDX-License-Identifier: MIT */
/* What the parser does when nothing more comes. Takes a little over five seconds. */
#include "loop.h"
#include "vt.h"
#include "test.h"

static KmBuf replies; static unsigned ends;
static void on_reply(void *data, const void *bytes, size_t n) { (void)data; km_buf_add(&replies,bytes,n); }
static void on_event(void *data, KmVtEvent event, int value) { (void)data; (void)value; if(event==KM_VT_SYNC_END) ++ends; }
static bool on_query(void *data, const char *what, unsigned index, bool bel) {
    (void)what; km_vt_wait_palette(*(KmVt **)data,index,bel); return true;
}
static void run(uint64_t ms) {
    for(uint64_t end=km_now_ms()+ms,now;(now=km_now_ms())<end;) km_loop_step((int)(end-now));
}
int main(void) {
    static const KmVtHost host={.reply=on_reply,.event=on_event,.query=on_query}; KmVt *vt=NULL;
    KmPalette palette=KM_PALETTE_DEFAULT; KmScreen *s=km_screen_new(20,3,0); vt=km_vt_new(s,&palette,&host,&vt);
    km_vt_feed(vt,"\033]2;never ends",13); uint64_t start=km_now_ms();
    KmScreen *s2=km_screen_new(20,3,0); KmVt *vt2=km_vt_new(s2,&palette,&host,&vt2);

    /* No terminal answers the colour question, so after half a second the next reply goes out. */
    km_vt_feed(vt2,"\033]4;7;?\007\033[5n",12); CHECK_INT(km_buf_length(&replies),0);
    run(250); CHECK_INT(km_buf_length(&replies),0);
    run(600); CHECK_TEXT(km_buf_string(&replies),"\033[0n"); km_buf_clear(&replies);
    km_vt_feed(vt2,"\033[5n",4); CHECK_TEXT(km_buf_string(&replies),"\033[0n");

    /* Synchronized output ends by itself after a second. */
    km_vt_feed(vt2,"\033[?2026h",8); CHECK(s2->mode&KM_MODE_SYNC); run(700); CHECK_INT(ends,0);
    run(500); CHECK_INT(ends,1); CHECK(!(s2->mode&KM_MODE_SYNC));
    km_vt_feed(vt2,"\033[?2026h\033[?2026l",16); CHECK_INT(ends,2); run(100); CHECK_INT(ends,2);

    /* A string that does not end is given up after five seconds, without its effect. */
    run(start+4700-km_now_ms()); km_vt_feed(vt," ",1); CHECK_INT(km_buf_length(km_vt_pending(vt)),14); CHECK_INT(s->cx,0);
    run(500); km_vt_feed(vt,"ok",2); CHECK_INT(s->cx,2); CHECK_TEXT(s->title,"");

    /* Nothing may be left running for a parser that is gone. */
    km_vt_feed(vt2,"\033]4;7;?\007\033[?2026h\033]2;x",20); km_vt_free(vt2); km_screen_free(s2); run(50);
    km_vt_free(vt); km_screen_free(s); km_palette_free(&palette); km_buf_free(&replies); return test_result();
}
