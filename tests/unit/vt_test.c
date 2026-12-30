/* SPDX-License-Identifier: MIT */
#include "vt.h"
#include "test.h"

static KmBuf replies,events; static KmScreen *s; static KmVt *vt; static KmPalette palette;
static void on_reply(void *data, const void *bytes, size_t n) { (void)data; km_buf_add(&replies,bytes,n); }
static void on_event(void *data, KmVtEvent event, int value) { (void)data; km_buf_printf(&events,"%d:%d ",(int)event,value); }
static void on_rename(void *data, const char *name) { (void)data; km_buf_printf(&events,"name=%s ",name); }
static void on_clipboard(void *data, const char *targets, const void *bytes, size_t n) {
    (void)data; km_buf_printf(&events,"clip %s=%.*s ",targets,(int)n,(const char *)bytes);
}
static void on_passthrough(void *data, const void *bytes, size_t n) { (void)data; km_buf_printf(&events,"pass=%.*s ",(int)n,(const char *)bytes); }
static bool on_query(void *data, const char *what, unsigned index, bool bel) {
    (void)data; km_buf_printf(&events,"ask %s %u %d ",what,index,bel); return false;
}
static const KmVtHost host={.reply=on_reply,.event=on_event,.rename=on_rename,.clipboard=on_clipboard,
                            .passthrough=on_passthrough,.query=on_query};
static void start(unsigned cols, unsigned rows, unsigned history) {
    km_vt_free(vt); km_screen_free(s); palette=KM_PALETTE_DEFAULT;
    s=km_screen_new(cols,rows,history); vt=km_vt_new(s,&palette,&host,NULL); km_buf_clear(&replies); km_buf_clear(&events);
}
static void feed(const char *text) { km_vt_feed(vt,text,strlen(text)); }
static const char *take(KmBuf *b) { static KmBuf copy; km_buf_clear(&copy); km_buf_add(&copy,km_buf_data(b),km_buf_length(b)); km_buf_clear(b); return km_buf_string(&copy); }
/* All rows without trailing spaces, | where the visible area starts, then the cursor. */
static const char *look(void) {
    static KmBuf b; km_buf_clear(&b); unsigned history=km_grid_history(s->grid);
    for(unsigned y=0;y<history+s->rows;++y) {
        char *text=km_grid_text(s->grid,s->links,0,y,s->cols,KM_TEXT_TRIM|KM_TEXT_EMPTY_CELLS,NULL);
        km_buf_printf(&b,"%s%s/",y==history?"|":"",text); km_free(text);
    }
    km_buf_printf(&b,"%u,%u",s->cx,s->cy); return km_buf_string(&b);
}
#define SHOWS(input,expected) do { feed(input); CHECK_TEXT(look(),expected); } while(0)

static void test_drawing(void) {
    start(5,3,10);
    SHOWS("ab\r\ncd","|ab/cd//2,1"); SHOWS("\033[H12345","|12345/cd//5,0"); SHOWS("6","|12345/6d//1,1");
    SHOWS("\033[3;1H\n\n","12345/6d/|///0,2"); SHOWS("\033[2J\033[Habc\033[2D\033[K","12345/6d/|a///1,0");
    SHOWS("\033c1\r\n2\r\n3\033[2;3r\033[3;1H\nx","12345/6d/a/2/|1/3/x/1,2");
    SHOWS("\033[r\033[1;2H\033M\033[Tz","12345/6d/a/2/| z//1/2,0");
    start(6,2,0); SHOWS("abcdef\033[1;2H\033[2P\033[1@\033[4G\033[X","|a d f//3,0"); SHOWS("\033[4h\033[HQ\033[4l","|Qa d f//1,0");
    start(4,2,0); SHOWS("漢字\033[1;2Hx","| x字//2,0"); SHOWS("\033[1;4H漢","| x字/漢/2,1"); SHOWS("\033[2;1He\xCC\x81z","| x字/e\xCC\x81z/2,1");
    start(3,2,0); feed("\xE6\xBC"); feed("\xA2"); CHECK_TEXT(look(),"|漢//2,0"); SHOWS("\r\xE6\xBCx\xFF","|\xEF\xBF\xBDx\xEF\xBF\xBD//3,0");
    start(20,1,0); SHOWS("a\tb\033[Zc\033[3g\td","|a\tc\td/20,0"); SHOWS("\r\033[Jx\033[3b","|xxxx/4,0");
}
static KmCell cell_at(unsigned x, unsigned y) { KmCell c; km_grid_get(s->grid,x,km_grid_history(s->grid)+y,&c); return c; }
static void test_style(void) {
    static const struct { const char *sgr; int32_t fg,bg,us; unsigned attr; } styles[]={
        {"1;31;42",1,2,8,1},{"38;5;200;48;2;1;2;3",200|KM_COLOUR_256,KM_RGB(1,2,3),8,0},{"4:3;58:2::1:2:3",8,8,KM_RGB(1,2,3),0x400},
        {"38:2:1:2:3;58:5:7",KM_RGB(1,2,3),8,7|KM_COLOUR_256,0},{"97;107;53;21",97,97,8,0x2200},{"38;5;256",8,8,8,0},
        {"38;2;300;4",8,8,8,4},{"1;2;3;5;7;8;9;22;23",8,8,8,0x138},{"38;5",8,8,8,0},{"31;99999999999",8,8,8,0},{"31;0",8,8,8,0}};
    for(size_t i=0;i<KM_COUNT(styles);++i) {
        start(3,1,0); char text[80]; snprintf(text,sizeof(text),"\033[%smx",styles[i].sgr); feed(text); KmCell c=cell_at(0,0);
        CHECK_INT(c.fg,styles[i].fg); CHECK_INT(c.bg,styles[i].bg); CHECK_INT(c.us,styles[i].us); CHECK_INT(c.attr,styles[i].attr);
    }
    start(9,1,0); feed("\033]8;id=a;http://x\033\\l\033[0mm\033]8;;\033\\n"); const char *uri=NULL;
    CHECK(km_links_get(s->links,cell_at(1,0).link,&uri,NULL,NULL)); CHECK_TEXT(uri,"http://x"); CHECK_INT(cell_at(2,0).link,0);
    start(9,1,0); feed("\033)0a\016q\017b"); CHECK_INT(cell_at(1,0).attr,KM_ATTR_CHARSET); CHECK_INT(cell_at(2,0).attr,0);
}
static void test_reports(void) {
    static const struct { const char *ask,*answer; } cases[]={
        {"\033[c","\033[?1;2;4c"},{"\033[>c","\033[>84;0;0c"},{"\033[>q","\033P>|tmux 3.8a\033\\"},{"\033[5n","\033[0n"},
        {"ab\r\nc\033[6n","\033[2;2R"},{"\033[18t","\033[8;4;10t"},{"\033[14t","\033[4;128;160t"},{"\033[16t","\033[6;32;16t"},
        {"\033[?25$p\033[?1000h\033[?1000$p\033[?99$p\033[4$p","\033[?25;1$y\033[?1000;1$y\033[?99;0$y\033[4;2$y"},
        {"\033[?2026$p\033[?2026h\033[?2026$p\033[?2026l","\033[?2026;2$y\033[?2026;1$y"},
        {"\033P$q q\033\\\033[3 q\033P$q q\033\\\033P$qm\033\\","\033P1$r q0 q\033\\\033P1$r q3 q\033\\\033P0$r\033\\"},
        {"\033]4;1;red\007\033]4;1;?\007\033]12;#010203\033\\\033]12;?\033\\","\033]4;1;rgb:ffff/0000/0000\007\033]12;rgb:0101/0202/0303\033\\"}};
    for(size_t i=0;i<KM_COUNT(cases);++i) { start(10,4,0); feed(cases[i].ask); CHECK_TEXT(take(&replies),cases[i].answer); }
    /* A later reply waits for the answer to an earlier question. */
    start(10,4,0); km_vt_wait_palette(vt,3,true); feed("\033[5n"); CHECK_TEXT(take(&replies),"");
    km_vt_answer_palette(vt,3,KM_RGB(1,2,3)); CHECK_TEXT(take(&replies),"\033]4;3;rgb:0101/0202/0303\007\033[0n");
    km_vt_send_clipboard(vt,'c',"hello",5,false); CHECK_TEXT(take(&replies),"\033]52;c;aGVsbG8=\033\\");
}
static void test_strings(void) {
    start(10,4,5); km_vt_options(vt)->allow_rename=km_vt_options(vt)->allow_passthrough=true;
    feed("\033]0;ti#(tle\007"); CHECK_TEXT(s->title,"ti_(tle"); feed("\033]2;bad\xFF\007"); CHECK_TEXT(s->title,"ti_(tle");
    feed("\033_apc\033\\"); CHECK_TEXT(s->title,"apc"); feed("\033]7;file:///x\033\\"); CHECK_TEXT(s->path,"file:///x");
    feed("\033[22;2t\033]2;new\007\033[23;2t"); CHECK_TEXT(s->title,"apc"); km_buf_clear(&events);
    feed("\033kname\033\\\033Ptmux;\033\033[x\033\\\033]52;cx;aGk=\007\033]52;c;a?\007\033]133;D;7\007\033]9;4;1;50\007\007");
    CHECK_TEXT(take(&events),"name=name pass=\033[x clip c=hi 8:7 9:0 0:0 "); CHECK_INT(s->progress_value,50);
    feed("\033]4;5;?\033\\\033]11;?\007"); CHECK_TEXT(take(&events),"ask palette 5 0 ask bg 0 1 ");
    feed("\033]2;half"); CHECK_INT(km_buf_length(km_vt_pending(vt)),8); feed(" done\007"); CHECK_TEXT(s->title,"half done"); CHECK_INT(km_buf_length(km_vt_pending(vt)),0);
}
static void test_alternate(void) {
    start(5,3,10); feed("a\r\nb\r\nc\r\nd\033[1m"); SHOWS("\033[?1049h\033[Hxx\n\n\n\n","a/|///2,2"); SHOWS("\033[?1049l","a/|b/c/d/1,2");
    feed("x"); CHECK_INT(cell_at(1,2).attr,1); feed("\033[?47h"); km_screen_resize(s,3,2,false); SHOWS("\033[?47l","a/|b/c/1,1");
}
int main(void) {
    test_drawing(); test_style(); test_reports(); test_strings(); test_alternate();
    km_vt_free(vt); km_screen_free(s); return test_result();
}
