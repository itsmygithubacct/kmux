/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "cases.h"
#include "commands.h"

static KmStrings names,values;
static void assign(void *data, const char *name, const char *value, bool hidden) {
    (void)data; (void)hidden;
    km_strings_add(&names,name); km_strings_add(&values,value);
}
static char *variable(void *data, const char *name) {
    (void)data;
    for(size_t i=names.count;i--;) if(!strcmp(names.items[i],name)) return km_strdup(values.items[i]);
    return NULL;
}
static char *alias(void *data, const char *name) {
    static const char *const aliases[][2]={{"split-pane","split-window"},{"splitp","split-window"},
        {"server-info","show-messages -JT"},{"info","show-messages -JT"},{"choose-window","choose-tree -w"},
        {"choose-session","choose-tree -s"}};
    (void)data;
    for(size_t i=0;i<KM_COUNT(aliases);++i) if(!strcmp(aliases[i][0],name)) return km_strdup(aliases[i][1]);
    return NULL;
}
/* Only what the cases use. */
static char *expand(void *data, const char *format) {
    static const char *const known[][2]={{"#{==:a,a}","1"},{"#{==:a,b}","0"},{"#{==:#{l:a},#{l:a}}","1"}};
    (void)data;
    for(size_t i=0;i<KM_COUNT(known);++i) if(!strcmp(known[i][0],format)) return km_strdup(known[i][1]);
    return km_strdup(format);
}
static KmBuf output;
static void print(void *data, const char *text) { (void)data; km_buf_printf(&output,"%s\n",text); }

static char *source_file(const char *text, size_t length) {
    KmParseInput in={.file="c",.line=1,.flags=KM_PARSE_VERBOSE,.expand=expand,.variable=variable,
                     .assign=assign,.alias=alias,.print=print};
    char *error;
    km_strings_free(&names); km_strings_free(&values);
    assign(NULL,"HOME","/home/test",false); assign(NULL,"FOO","bar",false);
    assign(NULL,"EMPTY","",false); assign(NULL,"SPACE","a b",false);
    KmCommandList *list=km_parse_text(text,length,&in,&error);
    CHECK(!list==!!error);
    if(error) print(NULL,error);
    km_free(error); km_commands_free(list);
    return km_buf_take(&output);
}

static KmCommandList *parse(const char *text, KmParseInput in, const char *expected_error) {
    char *error;
    KmCommandList *list=km_parse_text(text,strlen(text),&in,&error);
    CHECK_TEXT(error,expected_error); km_free(error);
    return list;
}
static void check_print(const KmCommandList *list, bool escaped, const char *expected) {
    char *text=km_commands_print(list,escaped); CHECK_TEXT(text,expected); km_free(text);
}
static void test_groups(void) {
    KmCommandList *list=parse("set a 1 ; set b 2\nset c 3",(KmParseInput){.line=1},NULL);
    CHECK_INT(km_commands_count(list),3);
    CHECK(km_commands_at(list,0)->group==km_commands_at(list,1)->group);
    CHECK(km_commands_at(list,1)->group!=km_commands_at(list,2)->group);
    CHECK_INT(km_commands_at(list,2)->line,2); CHECK(!km_commands_at(list,3));
    check_print(list,false,"set-option a 1 ; set-option b 2 ;; set-option c 3");
    check_print(list,true,"set-option a 1 \\; set-option b 2 \\; set-option c 3");
    KmCommandList *copy=km_commands_copy(list,NULL,0);
    check_print(copy,false,"set-option a 1 ; set-option b 2 ;; set-option c 3");
    km_commands_free(copy); km_commands_free(list);
    list=parse("set a 1\nset c 3",(KmParseInput){.flags=KM_PARSE_ONE_GROUP},NULL);
    check_print(list,false,"set-option a 1 ; set-option c 3");
    km_commands_free(km_commands_ref(list)); km_commands_free(list);
    parse("set a\nnosuch",(KmParseInput){.line=1},"unknown command: nosuch");
    list=parse("",(KmParseInput){.line=1},NULL); CHECK_INT(km_commands_count(list),0); km_commands_free(list);
}
static void test_copy(void) {
    static char *with[]={"one","t'w\"o","$3"};
    KmCommandList *list=parse("if %1 { set '%2' '%%' } 'set \"%2%\" %3'",(KmParseInput){.line=1},NULL);
    KmCommandList *copy=km_commands_copy(list,with,3);
    CHECK_TEXT(km_args_string(km_commands_at(copy,0)->args,0),"one");
    CHECK_TEXT(km_args_string(km_commands_at(copy,0)->args,2),"set \"t'w\\\"o\" $3");
    KmCommand *inner=km_commands_at(km_args_commands(km_commands_at(copy,0)->args,1),0);
    CHECK_TEXT(km_args_string(inner->args,0),"t'w\"o"); CHECK_TEXT(km_args_string(inner->args,1),"one");
    km_commands_free(copy); km_commands_free(list);
}
static void test_arguments(void) {
    const char *words[]={"set","a","1;","set","b","2\\;",";","set","c","3"};
    KmArg args[KM_COUNT(words)]; char *error;
    for(size_t i=0;i<KM_COUNT(words);++i) args[i]=(KmArg){.string=(char *)words[i]};
    KmParseInput in={0};
    KmCommandList *list=km_parse_arguments(args,KM_COUNT(args),&in,&error);
    CHECK_TEXT(error,NULL);
    check_print(list,false,"set-option a 1 ; set-option b \"2;\" ; set-option c 3");
    km_commands_free(list);
    CHECK(!km_parse_arguments(args+2,1,&in,&error)); CHECK_TEXT(error,"unknown command: 1"); km_free(error);
}
static void test_limits(void) {
    /* Deep nesting must be an error, not a crash. */
    KmBuf text={0};
    for(int i=0;i<100000;++i) km_buf_add_string(&text,"if 1 {");
    KmCommandList *list=parse(km_buf_string(&text),(KmParseInput){.line=1},"yacc stack overflow"); CHECK(!list);
    km_buf_clear(&text);
    for(int i=0;i<100000;++i) km_buf_add_string(&text,"%if 1 ");
    list=parse(km_buf_string(&text),(KmParseInput){.line=1},"yacc stack overflow"); CHECK(!list);
    km_buf_clear(&text);
    km_buf_add_string(&text,"set a ");
    for(int i=0;i<900;++i) km_buf_add_string(&text,"{ if 1 ");
    km_buf_add_string(&text,"x"); for(int i=0;i<900;++i) km_buf_add_string(&text," }");
    list=parse(km_buf_string(&text),(KmParseInput){.line=1},NULL);
    if(list) km_commands_free(list);
    km_buf_clear(&text);
    km_buf_add_string(&text,"A="); for(int i=0;i<17000;++i) km_buf_add_byte(&text,'x');
    parse(km_buf_string(&text),(KmParseInput){.line=1},"environment variable is too long");
    km_buf_clear(&text);
    km_buf_add_string(&text,"set $"); for(int i=0;i<1100;++i) km_buf_add_byte(&text,'x');
    parse(km_buf_string(&text),(KmParseInput){.line=1},"environment variable is too long");
    km_buf_free(&text);
}
/* No input may read outside the text, loop for ever or leak a token. */
static void test_random(void) {
    static const char *const parts[]={"%if ","%else ","%elif ","%endif","%hidden ","\n","\\","{","}",";","'","\"",
        "$","~","#","#{","A=1","set ","if ","a ","1 ","0 ","\\u12","\\1","\r","\t","${","splitp ","\xff","\xc3"};
    unsigned seed=1;
    KmParseInput in={.line=1,.variable=variable,.alias=alias,.expand=expand,.assign=assign};
    for(int round=0;round<20000;++round) {
        KmBuf text={0}; char *error;
        for(int i=0;i<12;++i) { seed=seed*1103515245u+12345u; km_buf_add_string(&text,parts[(seed>>16)%KM_COUNT(parts)]); }
        KmCommandList *list=km_parse_text((const char *)km_buf_data(&text),km_buf_length(&text),&in,&error);
        if(!list==!error) { CHECK(false); break; }
        if(list) {
            /* What was printed must give the same commands again. Like tmux, km_quote() doubles a
             * backslash even between single quotes, so that is an exception. */
            char *first=km_commands_print(list,false),*again;
            in.flags=KM_PARSE_NO_ALIAS;
            KmCommandList *second=km_parse_text(first,strlen(first),&in,&error);
            in.flags=0;
            if(!strstr(first,";;") && *first && !(strchr(first,'\'') && strchr(first,'\\'))) {
                CHECK_TEXT(error,NULL);
                if(second) { again=km_commands_print(second,false); CHECK_TEXT(again,first); km_free(again); }
            }
            km_free(first);
            if(second) km_commands_free(second);
            km_commands_free(list);
        }
        km_free(error); km_buf_free(&text);
        if(test_failures>20) break;
    }
}
int main(void) {
    run_cases("data/parse.txt",source_file);
    test_groups(); test_copy(); test_arguments(); test_limits(); test_random();
    return test_result();
}
