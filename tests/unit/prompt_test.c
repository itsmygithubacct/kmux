/* SPDX-License-Identifier: MIT */
/* Prompts without a server: what callbacks may do, random keys, and the history file. How the keys behave is
 * compared with tmux in tests/e2e/compare.py. */
#define _GNU_SOURCE
#include "prompt.h"
#include "screen.h"
#include "test.h"
#include "utf8.h"
#include <fcntl.h>
#include <locale.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- Callbacks */
typedef struct { KmPrompt *prompt; char last[256]; int calls,freed; bool free_it,stay; const char *next; } Seen;
static bool entered(void *data, KmClient *client, const char *text, KmPromptKey how) {
    Seen *s=data; (void)client; (void)how; ++s->calls; snprintf(s->last,sizeof(s->last),"%s",text?text:"(none)");
    if(s->free_it) { km_prompt_free(s->prompt); return true; }
    if(s->next) { km_prompt_update(s->prompt,"next",s->next); s->next=NULL; return false; }
    return !s->stay;
}
static void freed(void *data) { ++((Seen *)data)->freed; }
static KmPrompt *open_prompt(Seen *s, const char *input, unsigned flags) {
    static const KmScope none; bool free_it=s->free_it,stay=s->stay; const char *next=s->next;
    *s=(Seen){.free_it=free_it,.stay=stay,.next=next};
    KmPromptStart start={.options=km_server.session_options,.scope=&none,.label="ask",.input=input,.type=KM_PROMPT_COMMAND,.flags=flags,
                         .entered=entered,.freed=freed,.data=s};
    return s->prompt=km_prompt_new(&start);
}
static KmPromptResult press(KmPrompt *p, const char *names) {
    KmPromptResult r={0}; char *copy=km_strdup(names),*rest=copy;
    for(char *name;(name=strsep(&rest," "));) { r=km_prompt_key(p,NULL,km_key_parse(name)); if(r.gone || r.closed) break; }
    km_free(copy); return r;
}
static void check_edit(const char *input, const char *keys, const char *expected) {
    Seen s={0}; KmPrompt *p=open_prompt(&s,input,0); press(p,keys);
    char *text=km_prompt_text(p); CHECK_TEXT(text,expected); km_free(text); km_prompt_free(p); CHECK_INT(s.freed,1);
}
static void test_editing(void) {
    char *error=NULL; km_options_set(km_server.session_options,"status-keys","emacs",0,&error); km_free(error);
    check_edit("one two","M-b X","one Xtwo"); check_edit("one two","C-w Y","one Y"); check_edit("","C-w C-u C-k BSpace DC C-t Left Right","");
    check_edit("ab","C-t","ba"); check_edit("ab","C-v C-a","ab\001"); check_edit("#{l:x}y","z","xyz");
    check_edit("","n e w - w Tab","new-window "); check_edit("","s h o w - Tab","show-"); check_edit("x","Space e v e n - v Tab","x even-vertical ");
    km_options_set(km_server.session_options,"status-keys","vi",0,&error); km_free(error);
    check_edit("one two","Escape 0 w D","one "); check_edit("one two","Escape b i X","one Xtwo");
}
static void test_callbacks(void) {
    Seen s={0}; KmPrompt *p=open_prompt(&s,"text",0); KmPromptResult r=press(p,"Enter");
    CHECK(r.closed && !r.gone); CHECK_TEXT(s.last,"text"); km_prompt_free(p); CHECK_INT(s.freed,1);
    s=(Seen){.free_it=true}; p=open_prompt(&s,"text",0); r=press(p,"Enter"); CHECK(r.gone); CHECK_INT(s.freed,1);
    s=(Seen){.free_it=true}; p=open_prompt(&s,"",KM_PROMPT_SINGLE); r=press(p,"y"); CHECK(r.gone); CHECK_INT(s.calls,1); CHECK_INT(s.freed,1);
    s=(Seen){.free_it=true}; p=open_prompt(&s,"",KM_PROMPT_INCREMENTAL); CHECK(!km_prompt_begin(p,NULL)); CHECK_INT(s.freed,1);
    s=(Seen){.free_it=true}; p=open_prompt(&s,"5",KM_PROMPT_NUMERIC); r=press(p,"x"); CHECK(r.gone && r.key==KM_PROMPT_IGNORED); CHECK_INT(s.freed,1);
    s=(Seen){.free_it=true}; p=open_prompt(&s,"",KM_PROMPT_KEY); r=press(p,"F5"); CHECK(r.gone); CHECK_TEXT(s.last,"F5");
    s=(Seen){.next="again"}; p=open_prompt(&s,"first",0); r=press(p,"Enter"); CHECK(!r.closed && !r.gone);
    char *text=km_prompt_text(p); CHECK_TEXT(text,"again"); km_free(text);
    r=press(p,"Enter"); CHECK(r.closed); CHECK_INT(s.calls,2); km_prompt_free(p); CHECK_INT(s.freed,1);
}
static uint32_t seed=12345;
static uint32_t number(uint32_t below) { seed=seed*1103515245u+12345u; return (seed>>8)%below; }
static void test_random(void) {
    static const char *const names[]={"Left","Right","Home","End","BSpace","DC","Up","Down","Tab","C-w","C-y","C-t","C-k","C-u","C-v","M-b","M-f",
                                      "C-Left","C-Right","Escape","i","a","0","$","w","W","e","E","b","B","d","D","x","X","s","S","p","C-r","C-s","KP5","PPage","F3"};
    static const uint32_t characters[]={'q',' ','-','#','{','}',',','%',0xe4,0x6f22,0x1f600,0x301,0x200d,0xfe0f,0xad,0x10ffff,1,0x7f,0x9b};
    KmScreen *screen=km_screen_new(40,1,0); const char *const modes[]={"vi","emacs"};
    for(unsigned round=0;round<400;++round) {
        char *error=NULL; km_options_set(km_server.session_options,"status-keys",modes[round%2],0,&error); km_free(error);
        Seen s={.stay=true}; KmPrompt *p=open_prompt(&s,round%3?"start #[bold]":"",round%5?0:KM_PROMPT_INCREMENTAL|(round%2?KM_PROMPT_EDIT_ARROWS:0));
        bool open=km_prompt_begin(p,NULL);
        for(unsigned i=0;i<120 && open;++i) {
            unsigned width=1+number(40),area=number(41-width); KmPromptResult r;
            if(!number(8)) r=km_prompt_mouse(p,NULL,number(45),area,width);
            else r=km_prompt_key(p,NULL,number(2)?km_key_parse(names[number(KM_COUNT(names))]):characters[number(KM_COUNT(characters))]);
            open=!r.closed && !r.gone; if(r.gone) p=NULL;
            if(p) { km_prompt_draw(p,screen,area,width,0); CHECK(screen->cx<=screen->cols); }
        }
        km_prompt_free(p); CHECK_INT(s.freed,1);
    }
    km_screen_free(screen);
}

/* ---- The history file */
static char folder[]="/tmp/prompt.XXXXXX",path[64],other[64];
static void put_file(const char *name, const char *text, size_t n) {
    int fd=open(name,O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC,0600); CHECK(fd>=0 && write(fd,text,n)==(ssize_t)n); if(fd>=0) close(fd);
}
static const char *get_file(const char *name) {
    static char text[4096]; int fd=open(name,O_RDONLY|O_CLOEXEC); if(fd<0) return "(no file)";
    ssize_t n=read(fd,text,sizeof(text)-1); close(fd); text[n>0?n:0]=0; return text;
}
static void put(const char *text) { put_file(path,text,strlen(text)); }
static void set_path(const char *name) { char *error=NULL; km_options_set(km_server.options,"history-file",name,0,&error); km_free(error); }
static void start(void) { km_prompt_history_clear(KM_PROMPT_COMMAND); km_prompt_history_clear(KM_PROMPT_SEARCH); km_prompt_history_load(); }
static unsigned names_like_temporary(void) { char *command=km_printf("test $(ls -A %s | wc -l) -le 2",folder); int bad=system(command); km_free(command); return bad!=0; }
static void test_history(void) {
    struct stat st; CHECK(mkdtemp(folder)!=NULL); snprintf(path,sizeof(path),"%s/history",folder); snprintf(other,sizeof(other),"%s/other",folder); set_path(path);
    start(); km_prompt_history_add(KM_PROMPT_COMMAND,"one"); km_prompt_history_add(KM_PROMPT_COMMAND,"one"); km_prompt_history_add(KM_PROMPT_SEARCH,"a:b"); km_prompt_history_save();
    CHECK_TEXT(get_file(path),"command:one\nsearch:a:b\n"); CHECK(!stat(path,&st) && (st.st_mode&0777)==0600);
    start(); CHECK_INT(km_prompt_history_count(KM_PROMPT_COMMAND),1); CHECK_TEXT(km_prompt_history_line(KM_PROMPT_SEARCH,0),"a:b"); CHECK(!km_prompt_history_line(KM_PROMPT_SEARCH,1));
    /* Its mode stays. */
    CHECK(!chmod(path,0640)); start(); km_prompt_history_add(KM_PROMPT_COMMAND,"two"); km_prompt_history_save();
    CHECK(!stat(path,&st) && (st.st_mode&0777)==0640); CHECK_TEXT(get_file(path),"command:one\ncommand:two\nsearch:a:b\n");
    /* Another server wrote it after it was read: its lines are kept. */
    put("command:mine\n"); start(); km_prompt_history_add(KM_PROMPT_COMMAND,"new"); put("command:mine\ncommand:theirs\n"); km_prompt_history_save();
    CHECK_TEXT(get_file(path),"command:mine\ncommand:theirs\ncommand:new\n");
    /* What was not read completely is not written. */
    start(); put_file(path,"command:a\0b\n",12); start(); km_prompt_history_add(KM_PROMPT_COMMAND,"new"); km_prompt_history_save();
    CHECK(!stat(path,&st) && st.st_size==12);
    CHECK(!unlink(path) && !mkdir(path,0700)); start(); km_prompt_history_add(KM_PROMPT_COMMAND,"new"); km_prompt_history_save(); CHECK(!stat(path,&st) && S_ISDIR(st.st_mode));
    CHECK(!rmdir(path) && !mkfifo(path,0600)); start(); km_prompt_history_add(KM_PROMPT_COMMAND,"new"); km_prompt_history_save(); CHECK(!stat(path,&st) && S_ISFIFO(st.st_mode));
    /* It became something else after it was read. */
    CHECK(!unlink(path)); put("command:x\n"); start(); km_prompt_history_add(KM_PROMPT_COMMAND,"new"); put_file(path,"\0",1); km_prompt_history_save(); CHECK(!stat(path,&st) && st.st_size==1);
    /* The option names another file at the end. */
    put("command:x\n"); put_file(other,"command:kept\n",13); start(); km_prompt_history_add(KM_PROMPT_COMMAND,"new"); set_path(other); km_prompt_history_save();
    CHECK_TEXT(get_file(path),"command:x\n"); CHECK_TEXT(get_file(other),"command:kept\ncommand:new\n"); set_path(path);
    /* A link stays one. */
    CHECK(!unlink(path) && !symlink("other",path)); put_file(other,"command:x\n",10); start(); km_prompt_history_add(KM_PROMPT_COMMAND,"y"); km_prompt_history_save();
    CHECK(!lstat(path,&st) && S_ISLNK(st.st_mode)); CHECK_TEXT(get_file(other),"command:x\ncommand:y\n");
    CHECK(!names_like_temporary());
    char *error=NULL; km_options_set(km_server.options,"prompt-history-limit","2",0,&error); km_free(error);
    start(); km_prompt_history_add(KM_PROMPT_COMMAND,"z"); CHECK_INT(km_prompt_history_count(KM_PROMPT_COMMAND),2); CHECK_TEXT(km_prompt_history_line(KM_PROMPT_COMMAND,0),"y");
    km_options_set(km_server.options,"prompt-history-limit","0",0,&error); km_free(error); km_prompt_history_add(KM_PROMPT_COMMAND,"w"); CHECK_INT(km_prompt_history_count(KM_PROMPT_COMMAND),0);
    unlink(path); unlink(other); rmdir(folder);
}
int main(void) {
    setlocale(LC_CTYPE,"C.UTF-8");
    km_server.options=km_options_new(NULL); km_options_defaults(km_server.options,KM_SCOPE_SERVER);
    km_server.session_options=km_options_new(NULL); km_options_defaults(km_server.session_options,KM_SCOPE_SESSION);
    km_server.window_options=km_options_new(NULL); km_options_defaults(km_server.window_options,KM_SCOPE_WINDOW);
    test_editing(); test_callbacks(); test_random(); test_history();
    return test_result();
}
