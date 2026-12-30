/* SPDX-License-Identifier: MIT */
/* Key tables, with the real command table and the default keys. */
#include "base.h"
#include "bindings.h"
#include "command.h"
#include "keys.h"
#include "test.h"

static const KmParseInput input;
/* Runs bind-key with this command line. Returns the error, or "". */
static char *bind(const char *line) {
    char *error=NULL; KmCommandList *list=km_parse_text(line,strlen(line),&input,&error);
    if(!list) return error;
    bool good=km_bindings_bind(km_commands_at(list,0)->args,&input,&error); km_commands_free(list);
    if(good) { CHECK(!error); return km_strdup(""); }
    return error;
}
static void check_bind(const char *line, const char *error) { char *text=bind(line); CHECK_TEXT(text,error); km_free(text); }
static const KmBinding *find(const char *table, const char *key) { return km_bindings_find(table,km_key_parse(key)); }
static void check_command(const char *table, const char *key, const char *expected) {
    const KmBinding *b=find(table,key); CHECK(b!=NULL); if(!b) return;
    char *text=km_commands_print(b->commands,false); CHECK_TEXT(text,expected); km_free(text);
}
static char removed[64];
static void on_remove(const char *table) { snprintf(removed,sizeof(removed),"%s",table); }

int main(void) {
    km_bindings_init();
    CHECK(km_bindings_table("prefix")); CHECK(km_bindings_table("root")); CHECK(km_bindings_table("copy-mode")); CHECK(km_bindings_table("copy-mode-vi"));
    CHECK(!km_bindings_table("none")); CHECK(!find("none","x")); CHECK_INT(km_bindings_count("none"),0);
    for(size_t i=1;i<km_bindings_tables();++i) CHECK(strcmp(km_bindings_table_name(i-1),km_bindings_table_name(i))<0);
    size_t count=km_bindings_count("prefix"); CHECK(count>50);
    for(size_t i=1;i<count;++i) CHECK(km_bindings_at("prefix",i-1)->key<km_bindings_at("prefix",i)->key);
    check_command("prefix","c","new-window"); CHECK_TEXT(find("prefix","c")->note,"Create a new window");
    CHECK(find("prefix","Up")->repeat); CHECK(!find("prefix","c")->repeat);

    check_bind("bind-key -T mine -N 'My note' -r F5 display-message one ';' display-message two",""); /* one command with ; in it */
    CHECK(find("mine","F5")!=NULL); CHECK_TEXT(find("mine","F5")->note,"My note"); CHECK(find("mine","F5")->repeat);
    check_bind("bind-key -n F6 { display-message a ; display-message b }",""); check_command("root","F6","display-message a ; display-message b");
    check_bind("bind-key nonsense-key display-message","unknown key: nonsense-key");
    char *error=bind("bind-key y nonsense"); CHECK(error && strstr(error,"unknown command: nonsense")); km_free(error);
    CHECK(!find("prefix","y"));

    /* A new binding takes the place of the old one, and resets go back to the default. */
    check_bind("bind-key c kill-window",""); check_command("prefix","c","kill-window"); CHECK_INT(km_bindings_count("prefix"),count);
    km_bindings_reset("prefix",km_key_parse("c")); check_command("prefix","c","new-window");
    check_bind("bind-key F7 kill-window",""); km_bindings_reset("prefix",km_key_parse("F7")); CHECK(!find("prefix","F7"));
    km_bindings_remove("prefix",km_key_parse("c")); CHECK(!find("prefix","c")); CHECK_INT(km_bindings_count("prefix"),count-1);
    km_bindings_reset_table("prefix"); CHECK_INT(km_bindings_count("prefix"),count-1); /* one that is gone does not come back */

    /* A table goes with its last key. */
    km_bindings_on_remove(on_remove);
    km_bindings_remove("mine",km_key_parse("F5")); CHECK(!km_bindings_table("mine")); CHECK_TEXT(removed,""); /* nobody is told */
    check_bind("bind-key -T other a kill-pane",""); check_bind("bind-key -T other b kill-pane","");
    km_bindings_remove_table("other"); CHECK(!km_bindings_table("other")); CHECK_TEXT(removed,"other");
    km_bindings_remove("none",km_key_parse("a")); km_bindings_remove_table("none"); /* nothing happens */
    return test_result();
}
