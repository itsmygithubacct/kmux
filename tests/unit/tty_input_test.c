/* SPDX-License-Identifier: MIT */
#define _DEFAULT_SOURCE
#include "loop.h"
#include "tty.h"
#include "tty_terms.h"
#include "tty_keys_data.h"
#include "test.h"
#include <unistd.h>

/* Everything the terminal code reports, as text: keys with a space between them, <paste>, {other}. */
static KmBuf got; static KmTty *tty; static KmBuf out; static bool stop_on_key,free_on_key;
static void space(void) { if(km_buf_length(&got)) km_buf_add_byte(&got,' '); }
static void on_key(void *data, KmKey key, const KmMouse *m) {
    (void)data; space();
    if((key&KM_KEY_CODE)>=0xdc80 && (key&KM_KEY_CODE)<=0xdcff) km_buf_printf(&got,"byte:%02x",(unsigned)key&0xff);
    else km_buf_add_string(&got,km_key_name(key,false));
    if(m) km_buf_printf(&got,"%c%u@%u,%u(%u@%u,%u)",m->release?'-':'+',m->button,m->x,m->y,m->last_button,m->last_x,m->last_y);
    if(free_on_key) { km_tty_free(tty); tty=NULL; } else if(stop_on_key) km_tty_stop(tty);
}
static void on_paste(void *data, const void *p, size_t n) { (void)data; space(); km_buf_add_byte(&got,'<'); km_buf_add(&got,p,n); km_buf_add_byte(&got,'>'); }
static void on_size(void *data, unsigned w, unsigned h) { (void)data; space(); km_buf_printf(&got,"{size %u %u}",w,h); }
static void on_colours(void *data, int32_t fg, int32_t bg) { (void)data; space(); km_buf_printf(&got,"{colours %x %x}",(unsigned)fg,(unsigned)bg); }
static void on_palette(void *data, unsigned i, int32_t c) { (void)data; space(); km_buf_printf(&got,"{palette %u %x}",i,(unsigned)c); }
static void on_theme(void *data, bool dark) { (void)data; space(); km_buf_add_string(&got,dark?"{dark}":"{light}"); }
static void on_clipboard(void *data, char target, const void *p, size_t n) {
    (void)data; space(); km_buf_printf(&got,"{clipboard %c %zu ",target?target:'-',n); km_buf_add(&got,p,n<40?n:40); km_buf_add_byte(&got,'}');
}
static void on_features(void *data) { (void)data; }
static const KmTtyHost host={.key=on_key,.paste=on_paste,.size=on_size,.colours=on_colours,.palette=on_palette,.theme=on_theme,.clipboard=on_clipboard,.features=on_features};

static const char *const screen_caps[]={"am=1","xenl=1",TERM_MOVES,TERM_ERASE,"kf1=\033OP","kf11=\033[23~","kf12=\033[24~","kcbt=\033[Z","kcuu1=\033OA","khome=\033[1~","kend=\033[4~",
    "kpp=\033[5~","knp=\033[6~","kich1=\033[2~","kdch1=\033[3~","Ms=\033]52;%p1%s;%p2%s\a","kmous=\033[M",NULL};
static void open_tty(const char *term, const char *const *caps, const KmTtyHost *h) {
    KmTtyConfig config={.term=term,.capabilities=caps,.utf8=true,.escape_time_ms=20};
    km_tty_free(tty); tty=km_tty_new(&config,h,NULL,&out,NULL); km_tty_resize(tty,80,24); km_tty_start(tty);
}
/* All questions answered, so that nothing makes it wait longer. */
static void settle(void) {
    static const char answers[]="\033[?1c\033[>0;0;0c\033P>|test\033\\\033[?2026;0$y\033]10;rgb:ff/ff/ff\033\\\033]11;rgb:00/00/00\a";
    km_tty_input(tty,answers,sizeof(answers)-1); km_buf_clear(&got); km_buf_clear(&out);
}
static const char *type_bytes(const char *p, size_t n) { km_buf_clear(&got); if(tty) km_tty_input(tty,p,n); return km_buf_string(&got); }
static const char *type(const char *s) { return type_bytes(s,strlen(s)); }
static const char *wait_ms(unsigned ms) {
    uint64_t end=km_now_ms()+ms; km_buf_clear(&got);
    while(km_now_ms()<end) km_loop_step((int)(end-km_now_ms()));
    return km_buf_string(&got);
}

static void test_table(void) {
    open_tty("screen",screen_caps,&host); settle();
    for(size_t i=0;i<KM_COUNT(typed_keys);++i) {
        /* Partial keys need the escape time. */
        type_bytes(typed_keys[i].bytes,typed_keys[i].size);
        if(!km_buf_length(&got)) wait_ms(25);
        if(strcmp(km_buf_string(&got),typed_keys[i].key)) { fprintf(stderr,"sequence %zu, %s\n",i,typed_keys[i].bytes+(typed_keys[i].bytes[0]==27)); CHECK_TEXT(km_buf_string(&got),typed_keys[i].key); }
        if(!strcmp(typed_keys[i].key,"PasteStart")) type("\033[201~");
    }
}
static void test_partial(void) {
    CHECK_TEXT(type("\033"),""); CHECK_TEXT(wait_ms(60),"Escape");
    CHECK_TEXT(type("\033["),""); CHECK_TEXT(type("1;5A"),"C-Up");
    CHECK_TEXT(type("\033["),""); CHECK_TEXT(wait_ms(60),"M-[");
    CHECK_TEXT(type("\033["),""); usleep(30000); CHECK_TEXT(type("A"),"Up"); /* late, but the timer had not run */
    CHECK_TEXT(type("\303"),""); CHECK_TEXT(type("\251"),"é"); CHECK_TEXT(type("\303"),""); CHECK_TEXT(wait_ms(60),"byte:c3");
    CHECK_TEXT(type("\377a"),"byte:ff a"); CHECK_TEXT(type("\033\303\251"),"M-é"); CHECK_TEXT(type("\302\200"),"byte:c2 byte:80");
    CHECK_TEXT(type("abc\033[Ad\033OPe"),"a b c Up d F1 e");
    CHECK_TEXT(type("\033\033[1;3D"),"Escape M-Left"); CHECK_TEXT(type("\033\033[A"),"M-Up"); CHECK_TEXT(type("\033O"),"M-O");
    CHECK_TEXT(type("\177\033\177\b"),"BSpace M-BSpace C-h");
    km_tty_options(tty)->erase='\b'; CHECK_TEXT(type("\b\177\033[8;5u"),"BSpace C-? C-BSpace");
    km_tty_options(tty)->erase=0x7f;
}
static void test_extended(void) {
    CHECK_TEXT(type("\033[27;5;97~\033[97;5u\033[65;2u\033[65;6u"),"C-a C-a A C-S-A");
    CHECK_TEXT(type("\033[9;2u\033[9;6u\033[233;3u\033[8364;5u\033[127;5u"),"BTab C-BTab M-é C-€ C-BSpace");
    /* Kitty: no modifier, Num Lock, keypad and keys that we have no name for. */
    CHECK_TEXT(type("\033[27u\033[97;133u\033[1;129A\033[1;133A\033[3;129~\033[57414;129u\033[57404;1u\033[57441;2u"),"Escape C-a Up C-Up DC KPEnter KP5");
    CHECK_TEXT(type("\033[55296;5u"),"M-[ 5 5 2 9 6 ; 5 u");
}
static void test_mouse(void) {
    type("\033[<3;1;1m");
    CHECK_TEXT(type("\033[<0;10;5M\033[<0;11;5m"),"Mouse+0@9,4(3@0,0) Mouse-0@10,4(0@9,4)");
    CHECK_TEXT(type("\033[M !!"),"Mouse+0@0,0(3@10,4)"); CHECK_TEXT(type("\033[M #"),""); CHECK_TEXT(type("#"),"Mouse+0@2,2(0@0,0)");
    CHECK_TEXT(type("\033[M  !"),""); CHECK_TEXT(type("\033[<64;1;1M\033[<64;1;1mx"),"Mouse+64@0,0(0@2,2) x"); CHECK_TEXT(type("\033[<0;0;1Mx"),"x");
    CHECK_TEXT(type("\033[<35;99999999999;2M"),"Mouse+35@999998,1(64@0,0)");
}
static void test_paste(void) {
    CHECK_TEXT(type("\033[200~hello \033[A\r\033[201~x"),"PasteStart <hello \033[A\r> PasteEnd x");
    CHECK_TEXT(type("\033[200~abc\033[20"),"PasteStart <abc>"); CHECK_TEXT(type("1~y"),"PasteEnd y");
    CHECK_TEXT(type("\033[200~a\033"),"PasteStart <a>"); CHECK_TEXT(wait_ms(600),"<\033>"); CHECK_TEXT(type("\033[201~"),"PasteEnd");
    KmTtyHost plain=host; plain.paste=NULL;
    open_tty("screen",screen_caps,&plain); settle(); CHECK_TEXT(type("\033[200~ab\033[201~"),"PasteStart a b PasteEnd");
    /* Without bracketed paste, the third of three fast keys is a paste. */
    open_tty("screen",bare_caps,&host); settle(); km_tty_apply(tty,"Enbp@"); km_tty_options(tty)->assume_paste_ms=1000;
    wait_ms(5); CHECK_TEXT(type("ab"),"a b"); CHECK_TEXT(type("cd"),"<c> <d>"); km_tty_options(tty)->assume_paste_ms=0; CHECK_TEXT(type("ef"),"e f");
}
static void test_replies(void) {
    open_tty("xterm-kitty",kitty_caps,&host);
    CHECK(strstr(km_buf_string(&out),"\033[c\033[>c\033[>q\033[?2026$p\033]10;?\033\\\033]11;?\033\\"));
    CHECK(!km_tty_has_feature(tty,"sync"));
    CHECK_TEXT(type("\033P>|kitty(0.35.2)\033\\"),""); CHECK_TEXT(km_tty_type(tty),"kitty(0.35.2)");
    CHECK(km_tty_has_feature(tty,"sync")); CHECK(km_tty_has_feature(tty,"hyperlinks")); CHECK(km_tty_has_feature(tty,"RGB"));
    CHECK_TEXT(type("\033]10;rgb:1111/2222/3333\033\\"),"{colours 2112233 ffffffff}"); CHECK_TEXT(type("\033]11;#445566\a"),"{colours 2112233 2445566}");
    CHECK_TEXT(type("\033[?997;1n\033[?997;2n"),"{dark} {light}");
    CHECK_TEXT(type("\033]4;17;rgb:01/02/03\033\\"),"{palette 17 2010203}");
    km_tty_ask_clipboard(tty); CHECK_TEXT(type("\033]52;c;aGVs"),""); wait_ms(100); CHECK_TEXT(type("bG8=\033\\x"),"{clipboard c 5 hello} x");
    CHECK_TEXT(type("\033]52;;aGk=\a"),"{clipboard - 2 hi}"); CHECK_TEXT(type("\033]52;c;*\ay"),"y");
    CHECK_TEXT(type("\033[4;480;800t"),"M-[ 4 ; 4 8 0 ; 8 0 0 t"); km_tty_ask_size(tty); CHECK_TEXT(type("\033[8;24;80t\033[4;480;800t"),"{size 10 20}");
    CHECK_TEXT(type("\033[?62;4;52c"),""); CHECK(km_tty_has_feature(tty,"sixel"));
    CHECK_TEXT(type("\033[>1;4000;35c\033[?2026;2$yz"),"z");
    /* A silent terminal does not hold keys back for ever. */
    open_tty("screen",screen_caps,&host); CHECK_TEXT(type("\033"),""); CHECK_TEXT(wait_ms(100),""); CHECK_TEXT(wait_ms(500),"Escape");
}
static void test_user_keys(void) {
    settle(); km_tty_user_key(tty,3,"\033[5;30012~"); km_tty_user_key(tty,1000,"\033[99~");
    CHECK_TEXT(type("\033[5;30012~\033[99~"),"User3 User100"); km_tty_user_key(tty,3,NULL); CHECK(strcmp(type("\033[5;30012~"),"User3")!=0);
    CHECK_TEXT(type("\033[1;2A\033[15;5~\033O3P"),"S-Up C-F5 M-F1");
}
/* The host may stop or free the terminal from inside a call. */
static void test_callbacks(void) {
    settle(); stop_on_key=true; CHECK_TEXT(type("abc"),"a"); stop_on_key=false; km_tty_start(tty); settle(); CHECK_TEXT(type("d"),"d");
    free_on_key=true; CHECK_TEXT(type("abc"),"a"); CHECK(!tty); free_on_key=false;
}
static void test_garbage(void) {
    static const char parts[]="\033\033\033\033[[]O<M0123456789;;;~uRtmcyqP>|\a\\$?\303\251\377\0 abAZ"; uint64_t s=7;
    open_tty("xterm",xterm_caps,&host);
    for(int i=0;i<60000;++i) {
        char bytes[40]; size_t n=0,want; s=s*6364136223846793005ull+1442695040888963407ull; want=1+(s>>33)%sizeof(bytes);
        for(uint64_t r=s;n<want;++n) { r=r*6364136223846793005ull+99991; bytes[n]=parts[(r>>33)%(sizeof(parts)-1)]; }
        type_bytes(bytes,n); km_buf_clear(&out);
        if(i%500==0) { wait_ms(1); km_tty_stop(tty); km_tty_start(tty); }
        if(i%5==0) km_tty_ask_size(tty);
    }
    ++test_checks;
}
int main(void) {
    test_table(); test_partial(); test_extended(); test_mouse(); test_paste(); test_replies(); test_user_keys(); test_callbacks(); test_garbage();
    km_tty_free(tty); km_buf_free(&got); km_buf_free(&out);
    return test_result();
}
