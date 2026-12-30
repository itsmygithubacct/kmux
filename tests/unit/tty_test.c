/* SPDX-License-Identifier: MIT */
/* Features, overrides, styles, modes and the bytes of start and stop. */
#include "tty_internal.h"
#include "tty_terms.h"
#include "test.h"
#include <stdio.h>

static KmBuf out;
static const char *sent(void) {
    static char text[4096]; size_t n=0;
    for(size_t i=0;i<km_buf_length(&out) && n<sizeof(text)-5;++i) {
        uint8_t c=km_buf_data(&out)[i]; n+=(size_t)snprintf(text+n,sizeof(text)-n,c==033?"^":c<' ' || c==127?"\\%03o":"%c",c);
    }
    text[n]=0; km_buf_clear(&out); return text;
}
static KmTty *open_with(const char *term, const char *const *caps, const char *features, const char *colorterm, const char *const *tf, const char *const *to) {
    char *error=NULL;
    KmTtyConfig config={.term=term,.capabilities=caps,.features=features,.colorterm=colorterm,.terminal_features=tf,.terminal_overrides=to,.utf8=true,.escape_time_ms=10};
    KmTty *t=km_tty_new(&config,NULL,NULL,&out,&error);
    if(!t) { fprintf(stderr,"%s\n",error); km_free(error); exit(1); }
    km_tty_resize(t,20,4); return t;
}
static void check_features(const KmTty *t, const char *expected) { char *s=km_tty_feature_names(t); CHECK_TEXT(s,expected); km_free(s); }
static void check_line(const KmTty *t, KmTtyCode code, const char *expected) { char *s=km_tty_describe(t,code); CHECK_TEXT(strstr(s,": ")+2,expected); km_free(s); }

static void test_features(void) {
    static const char *const defaults[]={"xterm*:clipboard:ccolour:cstyle:focus:title","screen*:title","rxvt*:ignorefkeys",NULL},*const overrides[]={"linux*:AX@",NULL};
    KmTty *t=open_with("xterm-256color",xterm_caps,NULL,NULL,defaults,overrides);
    check_features(t,"bpaste,ccolour,clipboard,cstyle,focus,title"); CHECK(!t->rgb); CHECK_INT(km_tty_colours(t),256);
    CHECK(km_tty_has_feature(t,"clipboard")); CHECK(km_tty_has_feature(t,"mouse")); CHECK(!km_tty_has_feature(t,"RGB")); CHECK(!km_tty_has_feature(t,"256"));
    CHECK(km_tty_has_feature(t,"utf8")); CHECK(!km_tty_has_feature(t,"nothing")); CHECK(km_tty_has_capability(t,"Ms")); CHECK(!km_tty_has_capability(t,"Smulx")); CHECK(!km_tty_has_capability(t,"xenl"));
    km_tty_add_features(t,"rgb,nonsense,sixel"); check_features(t,"bpaste,ccolour,clipboard,cstyle,focus,RGB,title"); CHECK(t->rgb);
    km_tty_add_features(t,"RGB@"); km_tty_add_features(t,"RGB"); check_features(t,"bpaste,ccolour,clipboard,cstyle,focus,title");
    check_line(t,KM_TTYC_MS,"Ms: (string) \\033]52;%p1%s;%p2%s\\a"); check_line(t,KM_TTYC_BCE,"bce: (flag) true"); check_line(t,KM_TTYC_COLORS,"colors: (number) 256"); check_line(t,KM_TTYC_SMULX,"Smulx: [missing]");
    CHECK_TEXT(km_tty_describe(t,KM_TTYC_TMUX_COUNT),NULL);
    km_tty_apply(t,"Smulx=\\E[4:%p1%dm"); check_line(t,KM_TTYC_SMULX,"Smulx: (string) \\033[4:%p1%dm"); km_tty_apply(t,"Smulx@"); check_line(t,KM_TTYC_SMULX,"Smulx: [missing]");
    km_tty_apply(t,"Ms="); CHECK(!km_tty_has_capability(t,"Ms")); km_tty_apply(t,"colors=junk"); CHECK_INT(km_tty_colours(t),1u<<24);
    km_tty_free(t);
    t=open_with("x",xterm_caps,NULL,"truecolor",NULL,(const char *const[]){"x:setrgbf@","*:Tc=","y:bold@","x:kf1=a::b\\072\\^A:dim=\\M-a\\q",NULL});
    CHECK(!t->rgb); check_line(t,KM_TTYC_KF1,"kf1: (string) a:b:\\001"); check_line(t,KM_TTYC_DIM,"dim: (string) \\\\M-a\\\\q"); CHECK(km_tty_has(t,KM_TTYC_BOLD)); km_tty_free(t);
    t=open_with("x",xterm_caps,"256,utf8",NULL,NULL,NULL); CHECK(km_tty_has_feature(t,"256")); km_tty_free(t);
    t=open_with("k",kitty_caps,NULL,NULL,NULL,NULL); CHECK(t->rgb); check_features(t,"bpaste,focus,RGB,title"); km_tty_free(t);
    char *error=NULL; KmTtyConfig bad={.term="x",.capabilities=(const char *const[]){"cup=x",NULL}};
    CHECK(!km_tty_new(&bad,NULL,NULL,&out,&error)); CHECK_TEXT(error,"terminal does not support clear"); km_free(error);
    bad.capabilities=(const char *const[]){"clear=x$<50>",NULL}; CHECK(!km_tty_new(&bad,NULL,NULL,&out,&error)); CHECK_TEXT(error,"terminal does not support cup"); km_free(error);
}

/* How one cell comes out. */
static const char *styled(KmTty *t, KmCell c) { KmCell r; km_tty_reset_pen(t); km_buf_clear(&out); km_tty_resolve(t,&c,&r); km_tty_set_pen(t,&r); km_buf_add(&out,r.text,r.size); return sent(); }
static KmCell cell(const char *text, unsigned width, uint16_t attr, int32_t fg, int32_t bg, int32_t us) {
    KmCell c=KM_CELL_DEFAULT; c.size=(uint8_t)strlen(text); memcpy(c.text,text,c.size); c.width=(uint8_t)width; c.attr=attr; c.fg=fg; c.bg=bg; c.us=us; return c;
}
static void test_styles(void) {
    enum { D=KM_COLOUR_DEFAULT };
    KmTty *t=open_with("x",xterm_caps,"usstyle",NULL,NULL,NULL);
    CHECK_TEXT(styled(t,cell("a",1,KM_ATTR_BRIGHT|KM_ATTR_REVERSE,1,D,D)),"^[31m^[1m^[7ma"); CHECK_TEXT(styled(t,cell("a",1,0,93,102-10,D)),"^[93m^[102ma");
    CHECK_TEXT(styled(t,cell("a",1,0,KM_RGB(255,0,0),KM_COLOUR_256|200,D)),"^[38;5;196m^[48;5;200ma");
    CHECK_TEXT(styled(t,cell("a",1,KM_ATTR_UNDERSCORE_3,D,D,KM_RGB(1,2,3))),"^[58:2:1:2:3m^[4:3ma"); CHECK_TEXT(styled(t,cell("a",1,KM_ATTR_UNDERSCORE,D,D,KM_COLOUR_256|77)),"^[58:5:77m^[4ma");
    CHECK_TEXT(styled(t,cell("q",1,KM_ATTR_CHARSET,D,D,D)),"─"); CHECK_TEXT(styled(t,cell("\033",1,0,D,1,D)),"^[41m "); CHECK_TEXT(styled(t,cell(" ",1,KM_ATTR_BRIGHT,1,D,D)),"^[31m^[1m ");
    CHECK_TEXT(styled(t,cell("\302\233",1,0,D,D,D))," "); CHECK_TEXT(styled(t,cell("a",1,KM_ATTR_ITALICS,D,D,D)),"^[3ma");
    km_tty_options(t)->standout_italics=true; CHECK_TEXT(styled(t,cell("a",1,KM_ATTR_ITALICS,D,D,D)),"^[7ma");
    /* From one style to the next. */
    KmCell r; km_tty_reset_pen(t); km_buf_clear(&out);
    KmCell a=cell("a",1,0,1,2,D),b=cell("a",1,0,D,2,D),c=cell("a",1,KM_ATTR_DIM,3,2,D),d=cell("a",1,0,3,2,D),e=cell("a",1,0,91,2,D),f=cell("a",1,0,1,2,D);
    km_tty_resolve(t,&a,&r); km_tty_set_pen(t,&r); CHECK_TEXT(sent(),"^[31m^[42m"); km_tty_resolve(t,&b,&r); km_tty_set_pen(t,&r); CHECK_TEXT(sent(),"^[39m");
    km_tty_resolve(t,&c,&r); km_tty_set_pen(t,&r); CHECK_TEXT(sent(),"^[33m^[2m"); km_tty_resolve(t,&d,&r); km_tty_set_pen(t,&r); CHECK_TEXT(sent(),"^(B^[m^[33m^[42m");
    km_tty_resolve(t,&e,&r); km_tty_set_pen(t,&r); CHECK_TEXT(sent(),"^[91m"); km_tty_resolve(t,&f,&r); km_tty_set_pen(t,&r); CHECK_TEXT(sent(),"^(B^[m^[31m^[42m");
    km_tty_free(t);
    t=open_with("linux",linux_caps,NULL,NULL,NULL,NULL); /* 8 colours; ncv: no underline and no dim with colours */
    CHECK_TEXT(styled(t,cell("a",1,0,93,94,D)),"^[33m^[44m^[1ma"); CHECK_TEXT(styled(t,cell("a",1,KM_ATTR_UNDERSCORE|KM_ATTR_DIM|KM_ATTR_REVERSE,1,D,D)),"^[31m^[7ma");
    CHECK_TEXT(styled(t,cell("a",1,0,KM_COLOUR_256|16,0,D)),"^[30m^[40ma"); CHECK_TEXT(styled(t,cell("a",1,0,KM_COLOUR_256|8,0,D)),"^[37m^[40ma");
    CHECK_TEXT(styled(t,cell("a",1,KM_ATTR_UNDERSCORE_3|KM_ATTR_STRIKETHROUGH,D,D,1)),"a"); km_tty_free(t);
    t=open_with("vt100",vt100_caps,NULL,NULL,NULL,NULL); t->utf8=false;
    CHECK_TEXT(styled(t,cell("a",1,0,1,4,D)),"^[7ma"); CHECK_TEXT(styled(t,cell("─",1,0,D,D,D)),"\\016q"); CHECK_TEXT(styled(t,cell("漢",2,0,D,D,D)),"_"); CHECK_TEXT(styled(t,cell("é",1,0,D,D,D)),"_");
    km_tty_free(t);
}
static void test_start_stop(void) {
    KmTty *t=open_with("xterm",xterm_caps,"cstyle,ccolour,osc7,progressbar,extkeys",NULL,NULL,NULL); KmFrame *f=km_frame_new(20,4);
    km_tty_draw(t,f); CHECK_TEXT(sent(),""); km_tty_bell(t); CHECK_TEXT(sent(),"");
    km_tty_start(t);
    CHECK_TEXT(sent(),"^[?1049h^[H^[2J^[?1h^=^[?12l^[?25h^[?1000l^[?1002l^[?1003l^[?1006l^[?1005l^[?2004h^[?2031h^[?996n^_Gi=1048575,s=1,v=1,a=q,t=d,f=24;AAAA^\\^[c^[>c^[>q^[?2026$p^]10;?^\\^]11;?^\\");
    f->cursor_visible=true; f->mode=KM_MODE_MOUSE_BUTTON|KM_MODE_FOCUSON|KM_MODE_KEYS_EXTENDED; f->title="a\033]b\302\234é"; f->path="file:///x"; f->progress=KM_PROGRESS_NORMAL; f->progress_value=40;
    f->cursor_style=KM_CURSOR_BAR; f->cursor_blinking=true; f->cursor_colour=KM_RGB(1,2,255);
    km_tty_draw(t,f); const char *s=sent(),*first="^[?1006l^[?1000l^[?1002l^[?1003l^[?1006h^[?1000h^[?1002h^[?1004h^[>4;2m^]0;a]bé\\007^]7;file:///x\\007^]9;4;1;40^\\";
    CHECK(!strncmp(s,first,strlen(first))); if(strncmp(s,first,strlen(first))) fprintf(stderr,"%s\n",s);
    CHECK(strstr(s,"^]12;rgb:01/02/ff\\007^[?12l^[?25h^[5 q")); km_tty_draw(t,f); CHECK_TEXT(sent(),"");
    f->cursor_visible=false; km_tty_draw(t,f); CHECK_TEXT(sent(),"^[?25l"); f->cursor_visible=true; f->cursor_style=KM_CURSOR_DEFAULT; f->cursor_blinking=false; f->mode=0; f->cursor_colour=KM_COLOUR_NONE;
    km_tty_draw(t,f); CHECK_TEXT(sent(),"^[?1006l^[?1000l^[?1002l^[?1003l^[?1004l^[>4m^]112\\007^[?12l^[?25h^[2 q");
    km_tty_clipboard(t,"c","hello",5); CHECK_TEXT(sent(),""); km_tty_add_features(t,"clipboard"); km_buf_clear(&out); km_tty_clipboard(t,"c","hello",5); CHECK_TEXT(sent(),"^]52;c;aGVsbG8=\\007");
    f->cursor_style=KM_CURSOR_BLOCK; km_tty_draw(t,f); km_buf_clear(&out); km_tty_stop(t);
    CHECK_TEXT(sent(),"^[1;4r^(B^[m^[?1l^>^[H^[2J^[2 q^]9;4;0;0^\\^[?12l^[?25h^[?1000l^[?1002l^[?1003l^[?1006l^[?1005l^[?2004l^[?1004l^[>4m^[?1049l^[?2031l");
    km_tty_stop(t); CHECK_TEXT(sent(),"");
    km_tty_options(t)->clear_on_attach=false; km_tty_start(t); CHECK(strstr(sent(),"^[1;4r^[4;1H^[5S^[?1h")); km_tty_stop(t); km_buf_clear(&out);
    km_tty_free(t); km_frame_free(f);
}
/* Kitty says who it is only after the first frame. */
static void test_late_answer(void) {
    KmTty *t=open_with("xterm-kitty",kitty_caps,NULL,NULL,NULL,NULL); KmFrame *f=km_frame_new(20,4); km_tty_start(t);
    f->mode=KM_MODE_MOUSE_ALL|KM_MODE_MOUSE_BUTTON|KM_MODE_FOCUSON|KM_MODE_KEYS_EXTENDED; km_tty_draw(t,f); CHECK(!strstr(sent(),"^[=1u"));
    km_tty_input(t,"\033P>|kitty(0.40.0)\033\\",19); CHECK_TEXT(sent(),"^[?1004h^[=1u");
    f->mode=0; km_tty_draw(t,f); const char *s=sent(); CHECK(!strncmp(s,"^[?1006l^[?1000l^[?1002l^[?1003l^[?1004l^[=0u",45));
    km_tty_draw(t,f); CHECK_TEXT(sent(),""); km_tty_free(t); km_frame_free(f);
}
/* That little is sent for small changes. */
static void test_drawing(void) {
    KmTty *t=open_with("xterm",xterm_caps,NULL,NULL,NULL,NULL); KmFrame *f=km_frame_new(20,4); km_tty_start(t);
    for(unsigned y=0;y<4;++y) for(unsigned x=0;x<20;++x) { km_frame_cell(f,x,y)->text[0]=(char)('a'+x); km_frame_cell(f,x,y)->fg=(int32_t)y; }
    f->cursor_visible=true; km_tty_draw(t,f); km_buf_clear(&out);
    km_frame_cell(f,0,0)->text[0]='X'; f->cx=1; km_tty_draw(t,f); CHECK_TEXT(sent(),"^[30mX^(B^[m");
    f->cx=5; f->cy=2; km_tty_draw(t,f); CHECK_TEXT(sent(),"^[3;6H"); f->cx=0; f->cy=3; km_tty_draw(t,f); CHECK_TEXT(sent(),"\\015\\012");
    for(unsigned x=3;x<20;++x) { KmCell blank=KM_CELL_DEFAULT; *km_frame_cell(f,x,3)=blank; }
    km_tty_draw(t,f); CHECK_TEXT(sent(),"^[3C^[K\\015"); f->cx=99; f->cy=99; km_tty_draw(t,f); CHECK_TEXT(sent(),"^[19C");
    memmove(f->cells,f->cells+20,3*20*sizeof(KmCell)); for(unsigned x=0;x<20;++x) { KmCell blank=KM_CELL_DEFAULT; *km_frame_cell(f,x,3)=blank; }
    f->cx=0; f->cy=3; km_tty_draw(t,f); CHECK_TEXT(sent(),"^[?25l\\015\\012^[?12l^[?25h");
    /* A line that goes on in the next row is written without a jump between the two. */
    for(unsigned y=0;y<2;++y) for(unsigned x=0;x<20;++x) { KmCell c=KM_CELL_DEFAULT; c.text[0]='0'; if(x%2) c.text[0]='1'; *km_frame_cell(f,x,y)=c; }
    f->wrapped[0]=true; km_tty_draw(t,f); const char *s=sent(); CHECK(strstr(s,"0101010101010101010101010101010101010101"));
    km_tty_free(t); km_frame_free(f);
}
/* A terminal for text in both directions is told not to order it across a border. */
static void test_isolates(void) {
    KmTty *kitty=open_with("xterm-kitty",kitty_caps,NULL,NULL,NULL,NULL); CHECK(!km_tty_erases_colour(kitty)); km_tty_free(kitty);
    static const char *const bidi[]={"*:Bidi=\033[8h",NULL};
    for(int able=0;able<3;++able) {
        KmTty *t=open_with("xterm",xterm_caps,NULL,NULL,NULL,able?bidi:NULL); KmFrame *f=km_frame_new(20,2); km_tty_start(t); t->utf8=able!=2;
        km_tty_draw(t,f); km_buf_clear(&out);
        KmCell *c=km_frame_cell(f,0,0); c->text[0]='|'; c->flags=KM_CELL_ISOLATE; km_tty_draw(t,f);
        CHECK_TEXT(sent(),able==1?"\342\201\251|\342\201\246\\015":"|\\015"); km_tty_draw(t,f); CHECK_TEXT(sent(),"");
        km_tty_free(t); km_frame_free(f);
    }
}
/* With a terminal name and answers to give, prints what is known about it, to compare with tmux. */
static void describe(const char *term, const char *answers) {
    static const char *const defaults[]={"xterm*:clipboard:ccolour:cstyle:focus:title","screen*:title","rxvt*:ignorefkeys",NULL},*const overrides[]={"linux*:AX@",NULL};
    KmStrings caps={0}; char *error=NULL,*line;
    if(km_terminfo_read(term,&caps,&error)<0) { puts(error); exit(1); }
    KmTty *t=open_with(term,(const char *const *)caps.items,NULL,NULL,defaults,overrides);
    km_tty_start(t); fputs(sent(),stdout); putchar('\n'); km_tty_input(t,answers,strlen(answers));
    km_buf_clear(&out); km_tty_stop(t); printf("%s\n",sent());
    line=km_tty_feature_names(t); printf("%s\n",line); km_free(line);
    for(unsigned i=0;(line=km_tty_describe(t,i));++i) { puts(line); km_free(line); }
    km_tty_free(t); km_strings_free(&caps);
}
int main(int argc, char **argv) {
    if(argc>2) { describe(argv[1],argv[2]); return 0; }
    test_features(); test_styles(); test_start_stop(); test_drawing(); test_isolates(); test_late_answer(); km_buf_free(&out);
    return test_result();
}
