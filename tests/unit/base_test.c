/* SPDX-License-Identifier: MIT */
#include "base.h"
#include "test.h"
int main(void) {
    KmBuf b={0};
    CHECK_TEXT(km_buf_string(&b),"");
    /* A queue drained in small steps must keep its order across moves and growth. */
    unsigned next=0,seen=0;
    for(unsigned round=0;round<2000;++round) {
        for(unsigned i=0;i<7;++i) km_buf_add_byte(&b,(uint8_t)next++);
        for(unsigned i=0;i<(round%3?6u:8u) && km_buf_length(&b);++i) {
            CHECK_INT(*km_buf_data(&b),(uint8_t)seen); ++seen; km_buf_consume(&b,1);
        }
    }
    while(km_buf_length(&b)) { CHECK_INT(*km_buf_data(&b),(uint8_t)seen); ++seen; km_buf_consume(&b,1); }
    CHECK_INT(seen,next);
    km_buf_printf(&b,"%s-%d","x",42); CHECK_TEXT(km_buf_string(&b),"x-42");
    char *taken=km_buf_take(&b); CHECK_TEXT(taken,"x-42"); km_free(taken); CHECK_INT(km_buf_length(&b),0);
    int64_t n; const char *why;
    CHECK(km_number("12",0,20,&n,&why) && n==12);
    CHECK(!km_number("21",0,20,&n,&why)); CHECK_TEXT(why,"too large");
    CHECK(!km_number("-1",0,20,&n,&why)); CHECK_TEXT(why,"too small");
    CHECK(!km_number("99999999999999999999",0,20,&n,&why)); CHECK_TEXT(why,"too large");
    CHECK(!km_number("1x",0,20,&n,&why)); CHECK_TEXT(why,"invalid");
    CHECK(!km_number("",0,20,&n,&why)); CHECK_TEXT(why,"invalid");
    KmStrings s={0};
    for(int i=0;i<40;++i) km_strings_take(&s,km_printf("%d",i));
    CHECK_INT(s.count,40); CHECK_TEXT(s.items[39],"39"); CHECK(!s.items[40]); km_strings_free(&s);
    return test_result();
}
