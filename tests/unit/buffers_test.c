/* SPDX-License-Identifier: MIT */
#include "base.h"
#include "buffers.h"
#include "test.h"

static KmBuf told;
static void tell(const char *event, const char *name) { km_buf_printf(&told,"%s %s\n",event,name); }
static void check_told(const char *expected) {
    char *text=km_buf_take(&told); CHECK_TEXT(text?text:"",expected); km_free(text); told=(KmBuf){0};
}
static bool set(const char *name, const char *text) { char *error=NULL; bool good=km_buffers_set(name,text,strlen(text),&error); km_free(error); return good; }
static void add(const char *text) { km_buffers_add(NULL,text,strlen(text)); }
/* Names, newest first. */
static void check_names(const char *expected) {
    KmBuf out={0}; km_buf_add_string(&out,"");
    for(size_t i=0;i<km_buffers_count();++i) km_buf_printf(&out,"%s%s",i?" ":"",km_buffers_at(i)->name);
    char *text=km_buf_take(&out); CHECK_TEXT(text?text:"",expected); km_free(text);
}
static void check_data(const char *name, const char *expected) {
    KmBuffer *b=km_buffers_find(name); CHECK(b!=NULL); if(!b) return;
    char *text=km_strndup((const char *)b->data,b->size); CHECK_TEXT(text,expected); km_free(text);
}
static void check_sample(const char *data, size_t size, const char *expected) {
    char *error=NULL; CHECK(km_buffers_set("sample",data,size,&error)); km_free(error);
    char *sample=km_buffers_sample(km_buffers_find("sample")); CHECK_TEXT(sample,expected); km_free(sample);
    km_buffers_remove(km_buffers_find("sample"));
}

int main(void) {
    CHECK(!km_buffers_top()); CHECK_INT(km_buffers_count(),0);
    add(""); check_names(""); /* nothing to keep */
    add("one"); add("two"); check_names("buffer1 buffer0"); check_data("buffer0","one");
    CHECK_TEXT(km_buffers_top()->name,"buffer1");

    /* A name given by the user: not automatic, so it is not what paste-buffer takes. */
    CHECK(set("mine","text")); check_names("mine buffer1 buffer0");
    CHECK_TEXT(km_buffers_top()->name,"buffer1");
    CHECK(set("mine","other")); check_data("mine","other"); CHECK_INT(km_buffers_count(),3);
    CHECK(set("mine","")); check_data("mine","other"); /* no data changes nothing */
    CHECK(!set("","text"));

    char *error=NULL;
    CHECK(!km_buffers_rename("none","x",&error)); CHECK_TEXT(error,"no buffer none"); km_free(error); error=NULL;
    CHECK(!km_buffers_rename("mine","",&error)); km_free(error); error=NULL;
    CHECK(km_buffers_rename("buffer1","kept",&error)); check_data("kept","two");
    CHECK_TEXT(km_buffers_top()->name,"buffer0"); /* a renamed one is the user's too */
    CHECK(km_buffers_rename("mine","kept",&error)); check_data("kept","other"); CHECK_INT(km_buffers_count(),2);

    /* Only automatic ones count against the limit, and the oldest goes. */
    km_buffers_set_limit(2); add("a"); add("b"); add("c");
    CHECK_INT(km_buffers_count(),3); check_data("kept","other"); CHECK(!km_buffers_find("buffer0"));

    km_buffers_on_change(tell); check_told("");
    add("d"); set("kept","new"); km_buffers_remove(km_buffers_find("kept"));
    km_buffers_on_change(NULL);
    char *text=km_buf_take(&told); CHECK(text && strstr(text,"paste-buffer-changed kept\n")); CHECK(text && strstr(text,"paste-buffer-deleted kept\n"));
    CHECK(text && strstr(text,"paste-buffer-deleted buffer")); km_free(text); told=(KmBuf){0};

    KmBuffer *top=km_buffers_top(); char *name=km_strdup(top->name); km_buffers_replace(top,"replaced",8);
    check_data(name,"replaced"); CHECK_TEXT(km_buffers_top()->name,name); km_free(name);

    check_sample("line\none\ttab\\",13,"line\\none\\ttab\\\\");
    check_sample("a\0b",3,"a\\0b"); check_sample("a\0" "7",3,"a\\0007"); /* a NUL is data like any other */
    char *wide=km_alloc(1001); memset(wide,'x',1000);
    KmBuf cut={0}; for(int i=0;i<200;++i) km_buf_add_byte(&cut,'x'); km_buf_add_string(&cut,"...");
    char *expected=km_buf_take(&cut); check_sample(wide,1000,expected); km_free(expected); km_free(wide);

    while(km_buffers_count()) km_buffers_remove(km_buffers_at(0));
    CHECK(!km_buffers_top()); add("last"); check_data(km_buffers_top()->name,"last"); km_buffers_remove(km_buffers_top());
    return test_result();
}
