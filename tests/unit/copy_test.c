/* SPDX-License-Identifier: MIT */
/* Copy mode on a pane without a server: tests/data/copy_cases.txt against the results of tmux 3.8a, and random commands
 * on hostile text while the pane changes behind the mode. How it looks is compared in tests/e2e/compare.py. */
#define _GNU_SOURCE
#include "args.h"
#include "buffers.h"
#include "copy_internal.h"
#include "test.h"
#include "variables.h"
#include "vt.h"
#include <locale.h>

static KmWindow window; static KmPane pane; static KmVt *vt; static KmPalette palette;
static const KmVtHost host; /* nobody listens */
static void set(KmOptions *o, const char *name, const char *value) { char *error=NULL; CHECK(km_options_set(o,name,value,0,&error)); km_free(error); }
static void setup(unsigned cols, unsigned rows, unsigned history) {
    window=(KmWindow){.options=km_options_new(km_server.window_options),.cols=cols,.rows=rows}; palette=KM_PALETTE_DEFAULT;
    pane=(KmPane){.id=1,.window=&window,.options=km_options_new(window.options),.screen=km_screen_new(cols,rows,history),.cols=cols,.rows=rows};
    km_list_add(&window.panes,&pane); window.active=&pane; vt=km_vt_new(pane.screen,&palette,&host,NULL);
}
/* As the program writes it: the terminal makes \r\n of \n. */
static void write_text(const char *text, size_t n) {
    for(size_t i=0;i<n;++i) { if(text[i]=='\n') km_vt_feed(vt,"\r",1); km_vt_feed(vt,text+i,1); }
}
static void leave(void) { if(pane.mode) { pane.mode->close(&pane); km_screen_free(pane.mode_screen); pane.mode=NULL; pane.mode_data=NULL; pane.mode_screen=NULL; } }
static void enter(const KmMode *mode) { leave(); pane.mode=mode; CHECK(mode->open(&pane,NULL,NULL,NULL)); }
static void teardown(void) {
    leave(); km_vt_free(vt); km_palette_free(&palette); km_screen_free(pane.screen);
    km_free(pane.search); km_options_free(pane.options); km_options_free(window.options); km_list_free(&window.panes);
}
static void resize(unsigned cols, unsigned rows) {
    km_screen_resize(pane.screen,cols,rows,true); pane.cols=window.cols=cols; pane.rows=window.rows=rows;
    if(pane.mode) pane.mode->resize(&pane,cols,rows);
}
/* send-keys -X with these words. */
static void command(char *const *words, unsigned n) {
    static const KmArgSpec spec={"c:FHKlMN:Rt:X",0,-1,NULL}; const KmScope scope=km_scope(NULL,NULL,NULL,&pane); char *error=NULL;
    KmArg *values=km_alloc((n+2)*sizeof(*values)); values[0].string=km_strdup("send-keys"); values[1].string=km_strdup("-X");
    for(unsigned i=0;i<n;++i) values[i+2].string=km_strdup(words[i]);
    KmArgs *args=km_args_parse(&spec,values,n+2,&error); CHECK(args!=NULL); km_free(values); km_free(error);
    if(!args) return;
    if(km_args_has(args,'N')) pane.mode->repeat(&pane,(unsigned)strtoul(km_args_get(args,'N'),NULL,10));
    pane.mode->command(&pane,&scope,args,NULL); km_args_free(args);
}

/* ---- the cases */
static size_t unescape(char *text) {
    char *out=text; const char *from=text;
    while(*from) {
        if(*from!='\\') { *out++=*from++; continue; }
        ++from; unsigned byte; int n=0;
        if(*from=='x' && sscanf(from+1,"%2x%n",&byte,&n)==1) { *out++=(char)byte; from+=1+n; continue; }
        *out++=*from=='e'?'\033':*from=='n'?'\n':*from=='t'?'\t':*from=='s'?' ':*from; ++from;
    }
    *out=0; return (size_t)(out-text);
}
static void add_escaped(KmBuf *b, const char *text, size_t n) {
    for(size_t i=0;i<n;++i) {
        uint8_t c=(uint8_t)text[i];
        if(c==27) km_buf_add_string(b,"\\e"); else if(c=='\t') km_buf_add_string(b,"\\t"); else if(c=='\n') km_buf_add_string(b,"\\n");
        else if(c=='\\') km_buf_add_string(b,"\\\\"); else if(c>=32 && c<127) km_buf_add_byte(b,c); else km_buf_printf(b,"\\x%02x",c);
    }
    km_buf_add_byte(b,'\n');
}
static void add_state(KmBuf *b) {
    const KmScope scope=km_scope(NULL,NULL,NULL,&pane);
    char *text=km_format_text(&scope,"#{scroll_position}/#{copy_position_limit} #{copy_cursor_x},#{copy_cursor_y} "
        "selection=#{selection_present},#{selection_active},#{rectangle_toggle},#{selection_mode} "
        "#{selection_start_x},#{selection_start_y}-#{selection_end_x},#{selection_end_y} search=#{search_present},#{search_count} [#{search_match}]");
    add_escaped(b,text,strlen(text)); km_free(text);
}
static void step(char *line, KmBuf *have) {
    unsigned cols,rows;
    if(sscanf(line,"size %u %u",&cols,&rows)==2) { resize(cols,rows); add_state(have); return; }
    if(strncmp(line,"do ",3)) return;
    char *words[8],*rest=line+3; unsigned n=0;
    for(char *w;n<KM_COUNT(words) && (w=strsep(&rest," "));) { unescape(w); words[n++]=w; }
    command(words,n); add_state(have);
    const char *name=words[n>2 && !strcmp(words[0],"-N")?2:0]; const KmBuffer *top=km_buffers_top();
    if(strncmp(name,"copy-",5) && strncmp(name,"append-",7)) return;
    if(top) { km_buf_add_string(have,"buffer "); add_escaped(have,(const char *)top->data,top->size); } else km_buf_add_string(have,"no buffer\n");
}
static FILE *open_data(const char *name) { /* next to the program, or in the source tree */
    char path[100]; snprintf(path,sizeof(path),"data/%s",name); FILE *f=fopen(path,"r");
    if(!f) { snprintf(path,sizeof(path),"tests/data/%s",name); f=fopen(path,"r"); }
    if(!f) fprintf(stderr,"no %s\n",path);
    return f;
}
static void compare(const char *have, const char *want, const char *steps) {
    for(;*have || *want;) {
        size_t n=strcspn(have,"\n"),m=strcspn(want,"\n"); ++test_checks;
        if(n!=m || memcmp(have,want,n)) {
            ++test_failures; fprintf(stderr,"%s  is       %.*s\n  expected %.*s\n",steps,(int)n,have,(int)m,want); return; /* the rest follows from it */
        }
        have+=n+(have[n]!=0); want+=m+(want[m]!=0);
    }
}
static void test_cases(const char *only) {
    FILE *cases=open_data("copy_cases.txt"),*expected=open_data("copy_cases.expected"); CHECK(cases && expected); if(!cases || !expected) return;
    char *line=NULL,*want=NULL; size_t space=0,want_space=0; unsigned count=0; ssize_t n=getline(&line,&space,cases);
    CHECK(getline(&want,&want_space,expected)>0);
    while(n>0) {
        char name[64],keys[16]; unsigned cols,rows;
        if(sscanf(line,"case %63s %15s %u %u",name,keys,&cols,&rows)!=4) { n=getline(&line,&space,cases); continue; }
        KmBuf have={0},wanted={0},steps={0}; setup(cols,rows,2000); set(window.options,"mode-keys",keys);
        km_buf_printf(&have,"case %s\n",name); km_buf_printf(&steps,"%s",line);
        while((n=getline(&line,&space,cases))>0 && strncmp(line,"case ",5)) {
            line[strcspn(line,"\n")]=0;
            if(!strncmp(line,"text ",5)) { size_t bytes=unescape(line+5); write_text(line+5,bytes); enter(&km_copy_mode); }
            else step(line,&have);
        }
        do km_buf_add_string(&wanted,want); while(getline(&want,&want_space,expected)>0 && strncmp(want,"case ",5));
        if(!only || !strcmp(only,name)) { ++count; compare(km_buf_string(&have),km_buf_string(&wanted),km_buf_string(&steps)); }
        while(km_buffers_count()) km_buffers_remove(km_buffers_at(0));
        km_buf_free(&have); km_buf_free(&wanted); km_buf_free(&steps); teardown();
    }
    CHECK(count>0); if(!only) CHECK(count>=25);
    free(line); free(want); fclose(cases); fclose(expected);
}

/* ---- random */
static uint32_t seed=4711;
static uint32_t number(uint32_t below) { seed=seed*1103515245u+12345u; return (seed>>8)%below; }
#define PICK(list) (list)[number(KM_COUNT(list))]
static void write_random(void) {
    static const char *const some[]={"foo","Foo bar"," ","    ","\t","\n","\n\n","\xe6\xbc\xa2","\xe6\xbc\xa2\xe5\xad\x97","a\xcc\x81","\xf0\x9f\x91\x8d\xf0\x9f\x8f\xbd","(","[x]","}","-_-",
        "a long text without an end and without a new line ","\xff\xfe","\033[41m","\033[m","\033]133;A\033\\","\033]133;C\033\\","\033]8;;http://example.org\033\\","\033]8;;\033\\",
        "\033[H","\033[2J","\033[3J","\033[K","\033[5;3H","\033[?1049h","\033[?1049l","\033M","\033[2;3r","\033[r","\033#8","\033[99999C","\r","\b"};
    for(unsigned n=number(40);n--;) { const char *s=PICK(some); write_text(s,strlen(s)); }
}
/* What every command must leave behind. A column can be past the end: next-word goes there on the last line, by as much as a tab is wide, and the
 * mark keeps its column when the pane gets narrower. */
enum { WIDEST=30 };
static bool near_text(const Copy *c, unsigned x, unsigned line) { unsigned length=copy_length(c,line); return x<=(length>WIDEST?length:WIDEST)+8; }
static void check_inside(void) {
    const Copy *c=copy_of(&pane); if(!c) return;
    const KmGrid *g=copy_grid(c); unsigned lines=copy_history(c)+km_grid_rows(g);
    CHECK(c->oy<=copy_history(c)); CHECK(copy_line(c)<lines); CHECK(near_text(c,c->cx,copy_line(c))); CHECK_INT(c->screen->cols,pane.cols); CHECK_INT(c->screen->rows,pane.rows);
    CHECK(km_grid_rows(g)==pane.rows); CHECK(c->screen->cx<=c->screen->cols && c->screen->cy<c->screen->rows);
    if(c->selected) CHECK(near_text(c,c->start.x,c->start.line) && near_text(c,c->end.x,c->end.line));
}
static void random_command(void) {
    static const char *const plain[]={"cursor-up","cursor-down","cursor-left","cursor-right","start-of-line","end-of-line","back-to-indentation","next-word","next-word-end","previous-word",
        "next-space","next-space-end","previous-space","next-paragraph","previous-paragraph","page-up","page-down","halfpage-up","halfpage-down","scroll-up","scroll-down","history-top",
        "history-bottom","top-line","middle-line","bottom-line","next-matching-bracket","previous-matching-bracket","scroll-top","scroll-middle","scroll-bottom","recentre-top-bottom",
        "cursor-centre-vertical","cursor-centre-horizontal","set-mark","jump-to-mark","jump-again","jump-reverse","next-prompt","previous-prompt","begin-selection","select-line","select-word",
        "other-end","rectangle-toggle","rectangle-on","rectangle-off","clear-selection","stop-selection","copy-selection-no-clear","copy-selection","copy-line","copy-end-of-line",
        "append-selection","search-again","search-reverse","refresh-now","refresh-on","refresh-off","toggle-position","line-numbers-toggle"};
    static const char *const with[]={"search-forward","search-backward","search-forward-text","search-backward-text","search-forward-incremental","search-backward-incremental",
        "jump-forward","jump-backward","jump-to-forward","jump-to-backward","goto-line","selection-mode"};
    static const char *const words[]={"foo","F","=foo","-o","+a","a","\xe6\xbc\xa2","[a-z]+","^",".*","x*","(","[","\\","","\xff"," ","word","line","char","0","3","99999","4294967295","-1"};
    static const char *const counts[]={"0","1","2","7","100"};
    char *list[4]; unsigned n=0; bool repeat=!number(6);
    if(repeat) { list[n++]=(char *)(uintptr_t)"-N"; list[n++]=(char *)(uintptr_t)PICK(counts); }
    if(number(3)) list[n++]=(char *)(uintptr_t)PICK(plain); else { list[n++]=(char *)(uintptr_t)PICK(with); list[n++]=(char *)(uintptr_t)PICK(words); }
    command(list,n);
}
static void test_random(void) {
    for(unsigned round=0;round<250;++round) {
        setup(1+number(24),1+number(10),number(3)?number(60):0); for(unsigned i=number(8);i--;) write_random();
        bool view=!number(5); enter(view?&km_view_mode:&km_copy_mode); check_inside();
        for(unsigned i=0;i<160;++i) {
            switch(number(24)) {
                case 0: resize(1+number(WIDEST),1+number(12)); break;
                case 1: write_random(); break;
                case 2: set(window.options,"mode-keys",number(2)?"vi":"emacs"); break;
                case 3: set(window.options,"wrap-search",number(2)?"on":"off"); break;
                case 4: if(view) km_pane_view(&pane,"some \033[31mred\033[m text\twith a tab",number(2)); break;
                case 5: pane.mode->style_changed(&pane); break;
                case 6: { unsigned offset,lines; pane.mode->history(&pane,&offset,&lines); CHECK(offset<=lines); break; }
                case 7: { char *w=km_copy_word_at(&pane,number(40),number(20)),*l=km_copy_line_at(&pane,number(20)); km_free(w); km_free(l); break; }
                default: random_command();
            }
            check_inside();
        }
        teardown();
    }
    while(km_buffers_count()) km_buffers_remove(km_buffers_at(0));
}
/* The largest count there is ends as soon as nothing changes any more. */
static void test_counts(void) {
    static const char *const names[]={"cursor-up","cursor-down","cursor-left","cursor-right","next-word","next-word-end","previous-word","next-space","previous-space","page-up","page-down",
        "halfpage-up","halfpage-down","scroll-up","scroll-down","next-paragraph","previous-paragraph","other-end","select-line","copy-line","copy-end-of-line"};
    setup(20,5,2000); for(unsigned i=0;i<300;++i) write_text("some words in a line\n\n",22);
    enter(&km_copy_mode);
    for(unsigned i=0;i<KM_COUNT(names);++i) {
        char *words[]={(char *)(uintptr_t)"-N",(char *)(uintptr_t)"4294967295",(char *)(uintptr_t)names[i]}; uint64_t start=km_now_ms();
        command(words,3); check_inside(); if(km_now_ms()-start>COPY_TIME_LIMIT_MS/2) { CHECK(false); fprintf(stderr,"%s takes too long\n",names[i]); }
    }
    teardown();
}
int main(int argc, char **argv) {
    setlocale(LC_CTYPE,"C.UTF-8");
    km_server.options=km_options_new(NULL); km_options_defaults(km_server.options,KM_SCOPE_SERVER);
    km_server.session_options=km_options_new(NULL); km_options_defaults(km_server.session_options,KM_SCOPE_SESSION);
    km_server.window_options=km_options_new(NULL); km_options_defaults(km_server.window_options,KM_SCOPE_WINDOW);
    km_variables_init(); set(km_server.options,"set-clipboard","off");
    test_cases(argc>1?argv[1]:NULL); if(argc<2) { test_random(); test_counts(); }
    km_options_free(km_server.options); km_options_free(km_server.session_options); km_options_free(km_server.window_options);
    return test_result();
}
