/* SPDX-License-Identifier: MIT */
#include "commands.h"
#include "test.h"

/* Splits text at spaces; {x} is a block of commands. */
static KmArgs *parse(const KmArgSpec *spec, const char *text, char **error) {
    KmArg values[32]={{0}}; unsigned count=0;
    char *copy=km_strdup(text);
    for(char *word=strtok(copy," ");word;word=strtok(NULL," "))
        values[count++]=*word=='{'?(KmArg){.commands=km_commands_new()}:(KmArg){.string=km_strdup(word)};
    KmArgs *args=km_args_parse(spec,values,count,error);
    for(unsigned i=0;i<count;++i) CHECK(!values[i].string && !values[i].commands);
    km_free(copy);
    return args;
}
static void good(const KmArgSpec *spec, const char *text, const char *printed) {
    char *error; KmArgs *args=parse(spec,text,&error);
    CHECK_TEXT(error,NULL); CHECK(args!=NULL);
    if(!args) { km_free(error); return; }
    char *out=km_args_print(args); CHECK_TEXT(out,printed); km_free(out);
    km_args_free(args);
}
static void bad(const KmArgSpec *spec, const char *text, const char *expected) {
    char *error; KmArgs *args=parse(spec,text,&error);
    CHECK(!args); CHECK_TEXT(error,expected);
    km_free(error); km_args_free(args);
}
static KmArgKind commands_only(const KmArgs *args, unsigned index) { (void)args; (void)index; return KM_ARG_COMMANDS; }
static void test_parse(void) {
    static const KmArgSpec spec={"ab:c::d",0,2,NULL},some={"a",1,-1,NULL},blocks={"",0,-1,commands_only};
    good(&spec,"x","");
    good(&spec,"x -a","-a");
    good(&spec,"x -da -a y","-aad y");
    good(&spec,"x -ab1 -b 2 y","-a -b 1 -b 2 y");
    good(&spec,"x -c","-c --");
    good(&spec,"x -c -a y","-a -c -- y");
    good(&spec,"x -c -1 y","-c -1 y");
    good(&spec,"x -c1 y","-c 1 y");
    good(&spec,"x -b -a","-b -a");
    good(&spec,"x -- -a",  "-a");
    good(&spec,"x - -a","- -a");
    good(&spec,"x y -a","y -a");
    good(&blocks,"x {}","{  }");
    bad(&spec,"x -b","-b expects an argument");
    bad(&spec,"x -b {}","-b argument must be a string");
    bad(&spec,"x -z","unknown flag -z");
    bad(&spec,"x -a_","invalid flag -_");
    bad(&spec,"x -:","invalid flag -:");
    bad(&spec,"x -?",NULL);
    bad(&spec,"x 1 2 3","too many arguments (need at most 2)");
    bad(&spec,"x 1 {}","argument 2 must be \"string\"");
    bad(&some,"x -a","too few arguments (need at least 1)");
    bad(&blocks,"x {} y","argument 2 must be { commands }");
}
static void test_get(void) {
    static const KmArgSpec spec={"ab:c:",0,-1,NULL};
    char *error; KmArgs *args=parse(&spec,"x -aa -b 1 -b 50% -c 12 y z",&error);
    CHECK_INT(km_args_has(args,'a'),2); CHECK_INT(km_args_has(args,'b'),2); CHECK_INT(km_args_has(args,'d'),0);
    CHECK_TEXT(km_args_get(args,'b'),"50%"); CHECK_TEXT(km_args_get(args,'a'),NULL);
    CHECK_INT(km_args_values(args,'b'),2); CHECK_TEXT(km_args_value(args,'b',0),"1");
    CHECK_TEXT(km_args_value(args,'b',2),NULL);
    CHECK_INT(km_args_count(args),2); CHECK_TEXT(km_args_string(args,1),"z"); CHECK_TEXT(km_args_string(args,2),NULL);
    CHECK(!km_args_commands(args,0) && !km_args_commands(args,9));
    int64_t n=0;
    CHECK(km_args_number(args,'c',0,20,&n,&error) && n==12);
    CHECK(!km_args_number(args,'c',0,10,&n,&error)); CHECK_TEXT(error,"too large"); km_free(error);
    CHECK(!km_args_number(args,'d',0,10,&n,&error)); CHECK_TEXT(error,"missing"); km_free(error);
    CHECK(km_args_size(args,'b',0,100,81,&n,&error) && n==40);
    CHECK(!km_args_size(args,'b',0,10,81,&n,&error)); CHECK_TEXT(error,"too large"); km_free(error);
    CHECK(!km_args_size(args,'a',0,10,81,&n,&error)); CHECK_TEXT(error,"empty"); km_free(error);
    CHECK(!km_args_size(args,'d',0,10,81,&n,&error)); CHECK_TEXT(error,"missing"); km_free(error);
    CHECK(!km_size_parse("",0,10,81,&n,&error)); CHECK_TEXT(error,"empty"); km_free(error);
    CHECK(!km_size_parse("1001%",0,10,81,&n,&error)); CHECK_TEXT(error,"too large"); km_free(error);
    CHECK(!km_size_parse("%",0,10,81,&n,&error)); CHECK_TEXT(error,"invalid"); km_free(error);
    CHECK(!km_size_parse("1000%",0,INT64_MAX,INT64_MAX,&n,&error)); CHECK_TEXT(error,"too large"); km_free(error);
    CHECK(km_size_parse("7",0,10,81,&n,&error) && n==7);
    km_args_free(args);
}
static void test_template(void) {
    static const struct { const char *format,*text; unsigned index; const char *expected; } cases[]={
        {"a %% b %%","x",1,"a x b %%"},{"a %1 %1 %2","x",1,"a x x %2"},{"'%%'","it's",1,"'it'\\''s'"},
        {"\"%%%\"","a\"b$c;~\\'",1,"\"a\\\"b\\$c\\;\\~\\\\'\""},{"%1","it's \"",1,"it's \""},
        {"\"%1%\"","a\"b",1,"\"a\\\"b\""},{"%","x",1,"%"},{"%%","x",2,"x"},{"%10","x",1,"x0"},{"none","x",1,"none"}};
    for(size_t i=0;i<KM_COUNT(cases);++i) {
        char *out=km_template_replace(cases[i].format,cases[i].text,cases[i].index);
        CHECK_TEXT(out,cases[i].expected); km_free(out);
    }
}
int main(void) { test_parse(); test_get(); test_template(); return test_result(); }
