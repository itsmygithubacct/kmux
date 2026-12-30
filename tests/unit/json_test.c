/* SPDX-License-Identifier: MIT */
#include "json.h"
#include "test.h"

static void good(const char *text, const char *expected) {
    char *error=NULL; KmJson *j=km_json_parse(text,&error);
    CHECK(j && !error);
    if(j) { char *print=km_json_print(j); CHECK_TEXT(print,expected); km_free(print); }
    km_free(error); km_json_free(j);
}
static void bad(const char *text, const char *expected) {
    char *error=NULL; KmJson *j=km_json_parse(text,&error);
    CHECK(!j); CHECK_TEXT(error?error:"none",expected);
    km_free(error); km_json_free(j);
}
static char *deep(int depth) {
    KmBuf out={0};
    for(int i=0;i<depth;++i) km_buf_add_string(&out,"{\"a\":");
    km_buf_add_string(&out,"1");
    for(int i=0;i<depth;++i) km_buf_add_string(&out,"}");
    return km_buf_take(&out);
}
int main(void) {
    good("{}","{}");
    good(" { \"b\" : 1 , \"a\" : \"x y\" }\n","{\"a\":\"x y\",\"b\":1}");
    good("{\"a\":[{\"n\":-5},{\"t\":true,\"f\":false}]}","{\"a\":[{\"n\":-5},{\"f\":false,\"t\":true}]}");
    good("{\"s\":\"a\\\"b\"}","{\"s\":\"a\\\"b\"}");
    /* The texts of the reference are checked by layout_test with damaged layouts. */
    bad("","empty input");
    bad("{\"a\":1,\"a\":2}","duplicate key: :2}");
    static const char *const broken[]={"{","[","[]","1","{\"a\"","{\"a\":","{\"a\":1","{\"a\":1,","{\"a\":[1]}","{\"a\":null}",
        "{\"a\":1.5}","{\"a\":99999999999999999999}","{} {}","{\"a\":\"\\q\"}","{\"a\":\"","{,}","{\"a\":1 2}"};
    for(size_t i=0;i<KM_COUNT(broken);++i) {
        char *error=NULL; KmJson *j=km_json_parse(broken[i],&error);
        CHECK(!j && error); km_free(error); km_json_free(j);
        CHECK(!km_json_parse(broken[i],NULL));
    }
    char *text=deep(200); good(text,text); km_free(text);
    text=deep(100000); KmJson *none=km_json_parse(text,NULL); CHECK(!none); km_free(text);

    KmJson *j=km_json_parse("{\"s\":\"x\",\"n\":7,\"b\":true,\"o\":{\"z\":1},\"a\":[{\"i\":1},{\"i\":2}]}",NULL); CHECK(j);
    const char *s; int64_t n; bool b; char *error=NULL;
    CHECK(km_json_string(j,"s",&s,NULL)); CHECK_TEXT(s,"x");
    CHECK(km_json_number(j,"n",&n,NULL)); CHECK_INT(n,7);
    CHECK(km_json_boolean(j,"b",&b,NULL)); CHECK(b);
    CHECK(km_json_object(j,"o",NULL));
    int64_t sum=0; const KmJson *a=km_json_array(j,"a",NULL);
    for(const KmJson *m=km_json_first(a);m;m=km_json_next(m)) { CHECK(km_json_number(m,"i",&n,NULL)); sum=sum*10+n; }
    CHECK_INT(sum,12);
    CHECK(!km_json_number(j,"s",&n,&error)); CHECK_TEXT(error,"key \"s\" expected a number"); km_free(error); error=NULL;
    CHECK(!km_json_string(j,"q",&s,&error)); CHECK_TEXT(error,"key \"q\" not found"); km_free(error);
    km_json_free(j);
    return test_result();
}
