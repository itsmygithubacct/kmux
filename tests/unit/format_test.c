/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "cases.h"
#include "formats.h"
#include "style.h"
#include <locale.h>
#include <time.h>

/* The recorder adds an x, so that a shell keeps line ends. If the format stops early there is none. */
static char *expand(const char *input, bool with_time) {
    KmScope scope=world_scope(0,0,0); KmFormat *f=km_format_new(&scope); char *text=km_printf("%sx",input),*out;
    if(!with_time) km_format_add(f,"line","%d",3);
    out=with_time?km_format_expand_time(f,text):km_format_expand(f,text);
    size_t n=strlen(out);
    if(n && out[n-1]=='x') out[n-1]=0; else { char *line=km_printf("%s\n",out); km_free(out); out=line; }
    km_free(text); km_format_free(f);
    return out;
}
/* A format stops after 100 ms. With the sanitizer on a busy machine that can happen to a good one, so such a
 * run does not count. */
static char *in_time(const char *input, bool with_time) {
    for(int tries=0;;++tries) {
        uint64_t start=km_now_ms(); char *out=expand(input,with_time);
        if(km_now_ms()-start<100 || tries==20) return out;
        km_free(out);
    }
}
static char *run_plain(const char *input, size_t length) { (void)length; return in_time(input,false); }
static char *run_time(const char *input, size_t length) { (void)length; return in_time(input,true); }

static KmFormat *format;
static void is(const char *file, int line, const char *text, const char *expected) {
    char *out=km_format_expand(format,text);
    ++test_checks;
    if(strcmp(out,expected)) { ++test_failures; fprintf(stderr,"FAIL %s:%d: %s\n  is       \"%s\"\n  expected \"%s\"\n",file,line,text,out,expected); }
    km_free(out);
}
#define IS(text,expected) is(__FILE__,__LINE__,text,expected)

static void test_variables(void) {
    KmFormat *event=km_format_new(NULL);
    km_format_add(event,"hook","%s-%d","after",1); km_format_add(event,"mine","event"); km_format_add_time(event,"when",1000000000);
    km_format_merge(format,event); km_format_free(event); km_format_merge(format,NULL);
    km_format_add(format,"mine","%s","own"); km_format_add(format,"session_name","%s","no"); km_format_add(format,"client_name","%s","no");
    km_format_add(format,"FOO","extra"); km_format_add(format,"@s","no");
    IS("#{hook} #{mine} #{session_name} #{client_name} #{FOO} #{@s}","after-1 own main  extra abcdefghij");
    IS("#{when} #{t:when} #{t/p:when} #{t:session_created}","1000000000 Sun Sep  9 01:46:40 2001 Sep01 Sun Sep  9 01:46:40 2001");
    /* A loop has what came with the event, but not what was added for this format. */
    IS("#{P:#{hook}#{mine} }","after-1event after-1event ");
    IS("#{P:#{P:#{mine} }}","event event event event ");
}
static void count_names(void *data, const char *name, const char *value) {
    KmBuf *out=data; km_buf_printf(out,"%s=%s ",name,value);
}
static void test_each(void) {
    KmFormat *a=km_format_new(NULL),*b=km_format_new(NULL); KmBuf out={0};
    km_format_add(a,"b","1"); km_format_add(a,"a","2"); km_format_add(a,"b","3"); km_format_add_time(b,"c",5); km_format_add_time(b,"d",0);
    km_format_add(b,"a","4"); km_format_merge(a,b); km_format_each(a,count_names,&out);
    CHECK_TEXT(km_buf_string(&out),"a=2 b=3 c=5 d=0 ");
    km_buf_free(&out); km_format_free(a); km_format_free(b);
}
static void test_jobs(void) {
    KmScope scope=world_scope(0,0,0); scope.client=world_client;
    KmFormat *f=km_format_new(&scope); char *out;
    world.jobs=0; *world.job_log=0; world.job_output="#S #(more) #{A:x,x} %H";
    out=km_format_expand(f,"<#(run #{window_name})>"); CHECK_TEXT(out,"<main   %H>"); km_free(out);
    CHECK_INT(world.jobs,1); CHECK_TEXT(world.job_log,"run #{window_name}|run win|-|100;");
    *world.job_log=0; world.job_output=NULL; km_format_set_kind(f,'P'); km_format_set_flags(f,KM_FORMAT_STATUS|KM_FORMAT_NOW);
    out=km_format_expand_time(f,"#(a)#{W:#(b),#(c)}#{P:#(d)}"); CHECK_TEXT(out,""); km_free(out);
    CHECK_TEXT(world.job_log,"a|a|P|111;c|c|W|111;b|b|W|111;b|b|W|111;d|d|P|111;d|d|P|111;");
    world.jobs=0; km_format_no_jobs(f); out=km_format_expand(f,"a#(x)#{E:@job}b"); CHECK_TEXT(out,"ab"); km_free(out);
    CHECK_INT(world.jobs,0); km_format_free(f);
}
static void test_cycle(void) {
    KmFormat *f=km_format_new(NULL); char *out;
    km_format_set_flags(f,KM_FORMAT_STATUS);
    out=km_format_expand(f,"#{A:one}#{A100:#S#,b}"); CHECK(!strcmp(out,"one#S#") || !strcmp(out,"oneb")); km_free(out);
    out=km_format_expand(f,"#{A:a,a,a}#{n;A:,,}"); CHECK_TEXT(out,"a0"); km_free(out);
    km_format_free(f);
}
static void add_line(void *data, const char *line) { km_buf_printf(data,"%s\n",line); }
static char *run_log(const char *input, size_t length) {
    KmBuf log={0}; KmScope scope=world_scope(0,0,0); KmFormat *f=km_format_new(&scope); (void)length;
    km_format_on_log(f,add_line,&log); char *out=km_format_expand_time(f,input);
    km_buf_printf(&log,"%s\n",out); km_free(out); km_format_free(f);
    return km_buf_take(&log);
}
static void test_now(void) {
    char expected[64],*out; time_t now=time(NULL); struct tm tm; localtime_r(&now,&tm);
    km_options_set_string(world.session_all,"@now","0"); char *text=km_printf("%lld",(long long)now-3700);
    km_options_set_string(world.session_all,"@now",text); km_free(text);
    IS("#{t/r:@now}","1h1m");
    out=km_format_expand(format,"#{t/d:@now}"); CHECK(atoi(out)>=3700 && atoi(out)<3760); km_free(out);
    text=km_printf("%lld",(long long)now+500); km_options_set_string(world.session_all,"@now",text); km_free(text);
    IS("x#{t/r:@now}x","xx");
    strftime(expected,sizeof expected,"%Y %%H %Yx",&tm);
    out=km_format_expand_time(format,"#{T:@year} #{t/f/%%Y:@ts}x"); CHECK_TEXT(out,expected); km_free(out);
}
static void test_missing_objects(void) {
    KmFormat *whole=format; format=km_format_new(NULL);
    IS("a#{S:#S}b","amainotherb"); IS("a#{W:x}b","a"); IS("a#{P:x}b","a"); IS("a#{N/w:two}b","a"); IS("#{N/s:main}","1");
    IS("#{session_name}|#{window_name}|#{@s}|#{T_BOTH}","||abcdefghij|global"); IS("#{C:x}#{I/c:RGB}","0");
    km_format_free(format); format=whole;
    km_format_host(NULL); IS("a#{x}b#(c)#{S:x}#{O:x}#{V:x}#{?x,1,2}#{l:3}","ab23"); km_format_host(&world_host);
    char *out=km_format_expand(format,NULL); CHECK_TEXT(out,""); km_free(out);
    CHECK(!km_format_true(NULL)); CHECK(!km_format_true("0")); CHECK(!km_format_true("")); CHECK(km_format_true("00"));
    CHECK_TEXT(km_format_skip("a#{b,c}#,,d",","),",d"); CHECK(km_format_skip("abc",",")==NULL);
}
static void test_in_options(void) {
    KmStyle style; KmScope scope=world_scope(0,0,0),other=world_scope(1,3,4); char *why;
    CHECK(km_options_set(world.session_all,"status-style","fg=#{?#{==:#{session_name},main},red,blue}#,bold",false,&why));
    CHECK(km_options_style(world.sessions[0].options,"status-style",&scope,&style)); CHECK_INT(style.cell.fg,1);
    CHECK_INT(style.cell.attr,KM_ATTR_BRIGHT);
    CHECK(km_options_style(world.sessions[1].options,"status-style",&other,&style)); CHECK_INT(style.cell.fg,4);
    KmFormat *f=km_format_new(&scope); km_format_add(f,"mine","green");
    CHECK(km_options_set(world.session_all,"message-style","bg=#{mine}",false,&why));
    CHECK(km_options_style_format(world.session_all,"message-style",f,&style)); CHECK_INT(style.cell.bg,2);
    km_format_free(f);
}
/* No text may take long, or take much memory, or read outside of itself. */
static void test_hostile(void) {
    static const char *const parts[]={"#{","}","#","[","]","#[","S:","W:","P:","E:","T:","@again","@s","@styled","@wide",",","?",":",";","/","|",
        "=","5","-3","p","s/a*/","\\1","R:","9999","m/p:","m/zr:","e|/|f:","||:","&&","#(",")","l:","q/a:","w","n","t/f/%","a","\xe4\xb8","\xff","中",
        "O/v:","V:","!","c:red","C:","N:","A:","fg=red","{","align=right","list=on","'","^","$"," "};
    unsigned seed=12345; uint64_t slowest=0;
    for(int i=0;i<30000;++i) {
        KmBuf text={0}; seed=seed*1103515245+12345; unsigned count=1+(seed>>16)%24;
        for(unsigned j=0;j<count;++j) {
            seed=seed*1103515245+12345; km_buf_add_string(&text,parts[(seed>>16)%KM_COUNT(parts)]);
        }
        uint64_t start=km_now_ms(); char *out=km_format_expand_time(format,km_buf_string(&text)); uint64_t used=km_now_ms()-start;
        if(used>slowest) slowest=used;
        if(used>1000) fprintf(stderr,"%llu ms: %s\n",(unsigned long long)used,km_buf_string(&text));
        km_free(out); km_buf_free(&text);
    }
    CHECK(slowest<1000);
    KmBuf deep={0};
    for(int i=0;i<200000;++i) km_buf_add_string(&deep,"#{E:");
    char *out=km_format_expand(format,km_buf_string(&deep)); CHECK_TEXT(out,""); km_free(out);
    for(int i=0;i<200000;++i) km_buf_add_string(&deep,"}");
    uint64_t start=km_now_ms(); out=km_format_expand(format,km_buf_string(&deep)); km_free(out);
    CHECK(km_now_ms()-start<1000); km_buf_free(&deep);
}

/* The time limit: one long pause does not cut a text, much work does. */
typedef struct { unsigned first,each; bool stopped; } Slow;
static void work(void *data, const char *line) {
    Slow *slow=data; uint64_t end=km_work_ms()+slow->first+slow->each; slow->first=0; while(km_work_ms()<end) {}
    if(strstr(line,"reached time limit")) slow->stopped=true;
}
static void test_limit(void) {
    const char *part="#{?1,a,b}"; KmBuf text={0}; for(int i=0;i<40;++i) km_buf_add_string(&text,part);
    for(int much=0;much<2;++much) {
        KmScope scope=world_scope(0,0,0); KmFormat *f=km_format_new(&scope); Slow slow={.first=much?0:150,.each=much?3:0};
        km_format_on_log(f,work,&slow); char *out=km_format_expand(f,km_buf_string(&text)); size_t n=strlen(out);
        if(much) { CHECK(slow.stopped); CHECK(n<40); } else { CHECK(!slow.stopped); CHECK_INT(n,40); }
        km_free(out); km_format_free(f);
    }
    km_buf_free(&text);
}

int main(void) {
    setlocale(LC_CTYPE,"C.UTF-8"); /* for regular expressions */
    KmScope scope=world_scope(0,0,0);
    world_make("data/format.setup"); format=km_format_new(&scope);
    run_cases("data/format.txt",run_plain); run_cases("data/format_time.txt",run_time);
    run_cases("data/format_log.txt",run_log);
    test_each(); test_jobs(); test_cycle(); test_now(); test_missing_objects(); test_in_options(); test_hostile(); test_limit(); test_variables();
    km_format_free(format); world_free();
    return test_result();
}
