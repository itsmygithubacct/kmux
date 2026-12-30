/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "tty.h"
#include "tty_codes.h"
#include "test.h"
#include <sys/stat.h>
#include <unistd.h>

/* Builds a compiled entry, see term(5). */
typedef struct { KmBuf bytes; bool wide; } Entry;
static void put16(KmBuf *b, int n) { km_buf_add_byte(b,(uint8_t)n); km_buf_add_byte(b,(uint8_t)(n>>8)); }
static void put_number(Entry *e, int n) { put16(&e->bytes,n); if(e->wide) put16(&e->bytes,n>>16); }
static void pad(KmBuf *b) { if(km_buf_length(b)&1) km_buf_add_byte(b,0); }
static void build(Entry *e, bool wide, int generic, int hardcopy) {
    static const char names[]="test|a test"; KmBuf *b=&e->bytes,table={0}; int offsets[20];
    km_buf_free(b); e->wide=wide;
    for(int i=0;i<20;++i) offsets[i]=-1;
#define PUT(i,text) (offsets[i]=(int)km_buf_length(&table), km_buf_add(&table,text,sizeof(text)))
    PUT(5,"\033[H\033[J$<50>"); PUT(10,"\033[%i%p1%d;%p2%dH"); PUT(1,"\007"); offsets[6]=-2; offsets[3]=9999;
    put16(b,wide?01036:0432); put16(b,sizeof(names)); put16(b,9); put16(b,14); put16(b,20); put16(b,(int)km_buf_length(&table));
    km_buf_add(b,names,sizeof(names));
    for(int i=0;i<9;++i) km_buf_add_byte(b,i==1?1:i==6?(uint8_t)generic:i==7?(uint8_t)hardcopy:0);
    pad(b);
    for(int i=0;i<14;++i) put_number(e,i==13?(wide?0x1000000:256):-1);
    for(int i=0;i<20;++i) put16(b,offsets[i]);
    km_buf_add(b,km_buf_data(&table),km_buf_length(&table)); pad(b);
    /* Extended: flags Tc and XT, a string Smulx, one cancelled string Ms. */
    static const char extended[]="\033[4:%p1%dm\0Tc\0XT\0Smulx\0Ms";
    put16(b,2); put16(b,0); put16(b,2); put16(b,5); put16(b,sizeof(extended));
    km_buf_add_byte(b,1); km_buf_add_byte(b,0);
    put16(b,0); put16(b,-2);
    put16(b,0); put16(b,3); put16(b,6); put16(b,12);
    km_buf_add(b,extended,sizeof(extended)); km_buf_free(&table);
}
static char folder[]="/tmp/kmux-terminfo-XXXXXX";
static void save(const char *path, const void *data, size_t n) {
    char full[128]; snprintf(full,sizeof(full),"%s/%s",folder,path);
    FILE *f=fopen(full,"w"); if(!f || fwrite(data,1,n,f)!=n) { perror(full); exit(2); } fclose(f);
}
static const char *find(const KmStrings *s, const char *name) {
    size_t n=strlen(name);
    for(size_t i=0;i<s->count;++i) if(!strncmp(s->items[i],name,n) && s->items[i][n]=='=') return s->items[i]+n+1;
    return "(missing)";
}
static const char *expand(const char *format, int a, int b, int c) {
    static KmBuf out; km_buf_clear(&out); km_terminfo_expand(&out,format,(int[]){a,b,c},3); return km_buf_string(&out);
}
static const char *expand_strings(const char *format, const char *a, const char *b) {
    static KmBuf out; km_buf_clear(&out); km_terminfo_expand_strings(&out,format,(const char *[]){a,b},2); return km_buf_string(&out);
}
static unsigned seed=1;
static unsigned any(unsigned n) { seed=seed*1103515245u+12345u; return (seed>>16)%n; }

int main(int argc, char **argv) {
    /* With names, print what is read, to compare with other programs. */
    if(argc>1) {
        for(int i=1;i<argc;++i) {
            KmStrings s={0}; char *error=NULL;
            if(km_terminfo_read(argv[i],&s,&error)<0) printf("%s\t%s%c",argv[i],error,0);
            for(size_t j=0;j<s.count;++j) printf("%s\t%s%c",argv[i],s.items[j],0);
            km_strings_free(&s); km_free(error);
        }
        return 0;
    }
    char sub[128]; KmStrings s={0}; char *error=NULL; Entry e={0};
    if(!mkdtemp(folder)) return 2;
    snprintf(sub,sizeof(sub),"%s/t",folder); mkdir(sub,0700); snprintf(sub,sizeof(sub),"%s/7a",folder); mkdir(sub,0700);
    setenv("TERMINFO",folder,1); setenv("HOME","/nonexistent",1); unsetenv("TERMINFO_DIRS");
    for(int wide=0;wide<2;++wide) {
        build(&e,wide,0,0); save("t/test",km_buf_data(&e.bytes),km_buf_length(&e.bytes));
        CHECK_INT(km_terminfo_read("test",&s,&error),0); CHECK_TEXT(error,NULL);
        CHECK_TEXT(find(&s,"am"),"1"); CHECK_TEXT(find(&s,"bce"),"0"); CHECK_TEXT(find(&s,"clear"),"\033[H\033[J$<50>");
        CHECK_TEXT(find(&s,"el"),"(missing)"); CHECK_TEXT(find(&s,"csr"),"(missing)");
        CHECK_TEXT(find(&s,"colors"),wide?"16777216":"256"); CHECK_TEXT(find(&s,"Tc"),"1"); CHECK_TEXT(find(&s,"XT"),"0");
        CHECK_TEXT(find(&s,"Smulx"),"\033[4:%p1%dm"); CHECK_TEXT(find(&s,"Ms"),"(missing)"); CHECK_TEXT(find(&s,"AX"),"(missing)");
        km_strings_free(&s);
        /* Cut and damaged files must fail or give less, and never read outside. */
        char *good=km_alloc(km_buf_length(&e.bytes)); size_t size=km_buf_length(&e.bytes);
        memcpy(good,km_buf_data(&e.bytes),size);
        for(size_t n=1;n<size;n+=n<40?1:7) {
            save("t/cut",good,n); km_terminfo_read("cut",&s,&error); km_free(error); error=NULL; km_strings_free(&s);
        }
        for(int i=0;i<400;++i) {
            char *bad=km_alloc(size); memcpy(bad,good,size);
            for(unsigned j=0;j<1+any(4);++j) bad[2+any(any(2)?12:(unsigned)size-2)]=(char)any(256);
            save("t/bad",bad,size); km_terminfo_read("bad",&s,&error); km_free(error); error=NULL; km_strings_free(&s); km_free(bad);
        }
        km_free(good);
    }
    build(&e,false,0,1); save("7a/zhard",km_buf_data(&e.bytes),km_buf_length(&e.bytes));
    CHECK_INT(km_terminfo_read("zhard",&s,&error),-1); CHECK_TEXT(error,"can't use hardcopy terminal: zhard"); km_free(error);
    build(&e,false,1,0); save("t/tgeneric",km_buf_data(&e.bytes),km_buf_length(&e.bytes));
    CHECK_INT(km_terminfo_read("tgeneric",&s,&error),0); km_strings_free(&s); /* it can move and clear, so it is fine */
    CHECK_INT(km_terminfo_read("no-such-terminal",&s,&error),-1);
    CHECK_TEXT(error,"missing or unsuitable terminal: no-such-terminal"); km_free(error);
    CHECK_INT(km_terminfo_read("../t/test",&s,&error),-1); km_free(error);
    CHECK_INT(km_terminfo_read("",&s,&error),-1); CHECK_TEXT(error,"missing or unsuitable terminal: "); km_free(error);
    km_buf_free(&e.bytes);

    CHECK_TEXT(expand("\033[%i%p1%d;%p2%dH",4,9,0),"\033[5;10H");
    static const char setab[]="\033[%?%p1%{8}%<%t4%p1%d%e%p1%{16}%<%t10%p1%{8}%-%d%e48;5;%p1%d%;m";
    CHECK_TEXT(expand(setab,3,0,0),"\033[43m"); CHECK_TEXT(expand(setab,9,0,0),"\033[101m"); CHECK_TEXT(expand(setab,200,0,0),"\033[48;5;200m");
    CHECK_TEXT(expand("%p1%{65536}%/%d:%p1%{256}%/%{255}%&%d:%p1%{255}%&%d",0x123456,0,0),"18:52:86");
    CHECK_TEXT(expand("%p1%2.2X|%p1%:-5d|%p1%:+d|%p1%03d|%p1%o|%p1%x|%%",10,0,0),"0A|10   |+10|010|12|a|%");
    CHECK_TEXT(expand("%i%d;%dr",0,23,0),"1;24r"); CHECK_TEXT(expand("%p1%c",'x',0,0),"x"); CHECK_TEXT(expand("%p1%c",0,0,0),"\200");
    CHECK_TEXT(expand("%p1%Pa%ga%ga%+%d%'a'%c%{3}%{0}%/%d%{1}%!%d%{0}%~%d",21,0,0),"42a00-1");
    CHECK_TEXT(expand("%?%p1%t%?%p2%tboth%eone%;%enone%;.",1,1,0),"both."); CHECK_TEXT(expand("%?%p1%t%?%p2%tboth%eone%;%enone%;.",1,0,0),"one.");
    CHECK_TEXT(expand("%?%p1%t%?%p2%tboth%eone%;%enone%;.",0,1,0),"none.");
    CHECK_TEXT(expand("%",0,0,0),""); CHECK_TEXT(expand("%p",0,0,0),""); CHECK_TEXT(expand("%?%p1%t",0,0,0),""); CHECK_TEXT(expand("%999999999999999d%'",0,0,0)+254,"0");
    CHECK_TEXT(expand_strings("\033]52;%p1%s;%p2%s\a","c","aGk="),"\033]52;c;aGk=\a"); CHECK_TEXT(expand_strings("%p1%:-5s|%p2%s","c","d"),"c    |d");
    CHECK_TEXT(expand_strings("bad","c","d"),""); CHECK_TEXT(expand_strings("%p1%s","c","d"),""); CHECK_TEXT(expand_strings("%p1%s%p2%d","c","d"),""); CHECK_TEXT(expand_strings("%p1%s%p2%s%p3%s","c","d"),"");
    static const char link[]="\033]8;%?%p1%l%tid=%p1%s%;;%p2%s\033\\";
    CHECK_TEXT(expand_strings(link,"","http://x"),"\033]8;;http://x\033\\"); CHECK_TEXT(expand_strings(link,"7","u"),"\033]8;id=7;u\033\\");
    /* Any format is safe, whatever the parameters are. */
    static const char parts[]="%%%%%%%%p123456789dsxXocl'{}PgazAZ+-*/m&|^=<>AO!~i?te;:.0# \033[H";
    KmBuf out={0};
    for(int i=0;i<200000;++i) {
        char format[24]; unsigned n=any(sizeof(format));
        for(unsigned j=0;j<n;++j) format[j]=parts[any(sizeof(parts)-1)];
        format[n]=0; km_buf_clear(&out);
        if(i&1) km_terminfo_expand(&out,format,(int[]){(int)(any(65536)<<16),-1,(int)any(300)},3);
        else km_terminfo_expand_strings(&out,format,(const char *[]){"abc",""},2);
    }
    km_buf_free(&out);
    return test_result();
}
