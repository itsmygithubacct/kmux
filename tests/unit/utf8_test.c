/* SPDX-License-Identifier: MIT */
#include "utf8.h"
#include "test.h"

static void check_copy(char *actual, const char *expected, int line) {
    if(strcmp(actual,expected)) fprintf(stderr,"line %d: ",line);
    CHECK_TEXT(actual,expected); km_free(actual);
}
#define COPY(actual,expected) check_copy(actual,expected,__LINE__)
static int decode(const char *s, size_t n) { uint32_t c=0; int used=km_utf8_decode(s,n,&c); return used<1?used:(int)c; }
/* Splits text into visible characters and prints the width and size of each. */
static const char *split(const char *s) {
    static KmBuf out; km_buf_clear(&out); size_t n=strlen(s),used; KmCell cell;
    while((used=km_utf8_next(s,n,&cell))) { km_buf_printf(&out,"%u:%u ",cell.width,cell.size); s+=used; n-=used; }
    return km_buf_string(&out);
}

int main(void) {
    CHECK_INT(decode("a",1),'a'); CHECK_INT(decode("\xC3\xA9",2),0xE9); CHECK_INT(decode("\xE2\x82\xAC",3),0x20AC);
    CHECK_INT(decode("\xF0\x9F\x98\x80",4),0x1F600); CHECK_INT(decode("\xF4\x8F\xBF\xBF",4),0x10FFFF);
    CHECK_INT(decode("",0),0); CHECK_INT(decode("\xF0\x9F\x98",3),0); CHECK_INT(decode("\xE2",1),0);
    CHECK_INT(decode("\x80",1),-1); CHECK_INT(decode("\xC0\x80",2),-1); CHECK_INT(decode("\xC1\xBF",2),-1);
    CHECK_INT(decode("\xE0\x9F\xBF",3),-1); CHECK_INT(decode("\xE0\xA0\x80",3),0x800);
    CHECK_INT(decode("\xED\x9F\xBF",3),0xD7FF); CHECK_INT(decode("\xED\xA0\x80",3),-1); CHECK_INT(decode("\xEE\x80\x80",3),0xE000);
    CHECK_INT(decode("\xF0\x8F\xBF\xBF",4),-1); CHECK_INT(decode("\xF0\x90\x80\x80",4),0x10000);
    CHECK_INT(decode("\xF5\x80\x80\x80",4),-1); CHECK_INT(decode("\xC3""a",2),-1);
    CHECK_INT(decode("\xF4\x90\x80\x80",4),0x110000); /* as glibc's mbtowc() */
    for(uint32_t c=0;c<0x110000;++c) {
        char text[4]; uint32_t back=0; size_t n=km_utf8_encode(c,text);
        if(c>=0xD800 && c<0xE000) { if(n) CHECK_INT(n,0); continue; }
        if(km_utf8_decode(text,n,&back)!=(int)n || back!=c) CHECK_INT(back,c);
    }

    static const struct { uint32_t c; int width; } widths[]={
        {0,-1},{0x1F,-1},{' ',1},{'~',1},{0x7F,-1},{0x80,0},{0x9F,0},{0xA0,1},{0xAD,1},{0x300,0},{0x3B1,1},
        {0x1100,2},{0x1160,0},{0x200B,0},{0x200D,0},{0x20AC,1},{0x261D,2},{0x2714,1},{0x3042,2},{0xAC00,2},
        {0xE0B0,1},{0xFE0F,0},{0xFF21,2},{0xFFFD,1},{0x1F1E6,1},{0x1F3FB,2},{0x1F600,2},{0x20000,2},{0x10FFFF,1}};
    for(size_t i=0;i<KM_COUNT(widths);++i) CHECK_INT(km_utf8_width(widths[i].c),widths[i].width);

    /* regress/codepoint-widths.sh */
    km_utf8_set_width(0x1F600,0x1F600,2); km_utf8_set_width(0x7FFFFFFF,0x7FFFFFFF,1);
    km_utf8_set_width(0x7FFFFFFE,0x7FFFFFFF,2); km_utf8_set_width(0xFFFFFFFE,0xFFFFFFFF,2);
    CHECK_INT(km_utf8_width(0x7FFFFFFF),2); CHECK_INT(km_utf8_width(0xFFFFFFFF),2);
    km_utf8_set_width(0x3B1,0x3B3,2); CHECK_INT(km_utf8_string_width("αβγδ"),7);
    km_utf8_set_width(0x3B2,0x3B2,0); CHECK_INT(km_utf8_string_width("αβγδ"),5);
    km_utf8_set_width(0x3B0,0x3B2,1); CHECK_INT(km_utf8_string_width("αβγδ"),5);
    km_utf8_set_width('a','z',2); CHECK_INT(km_utf8_string_width("abc"),3);
    km_utf8_set_width(0,0,-1); CHECK_INT(km_utf8_string_width("αβγδ"),4);
    /* Any order of overlapping ranges must read back like an array would. */
    uint32_t seed=7; int8_t expected[64]; memset(expected,1,sizeof(expected));
    for(int round=0;round<400;++round) {
        seed=seed*1103515245u+12345u; uint32_t a=seed>>16&63,b=seed>>22&63; int w=(int)((seed>>28)%3);
        if(a>b) { uint32_t t=a; a=b; b=t; }
        km_utf8_set_width(0x400+a,0x400+b,w);
        for(uint32_t i=a;i<=b;++i) expected[i]=(int8_t)w;
        for(uint32_t i=0;i<64;++i) if(km_utf8_width(0x400+i)!=expected[i]) CHECK_INT(km_utf8_width(0x400+i),expected[i]);
    }
    km_utf8_set_width(0,0,-1);

    CHECK(km_utf8_valid("abc é 漢")); CHECK(km_utf8_valid("")); CHECK(!km_utf8_valid("a\tb"));
    CHECK(!km_utf8_valid("\x7F")); CHECK(!km_utf8_valid("\xC3")); CHECK(!km_utf8_valid("\xFF""a"));
    CHECK_INT(km_utf8_string_width("a\tb\xFF漢e\xCC\x81"),5);

    CHECK_TEXT(split("ae\xCC\x81z"),"1:1 1:3 1:1 ");
    CHECK_TEXT(split("\xCC\x81z"),"0:2 1:1 ");                /* nothing before the mark */
    CHECK_TEXT(split("👍🏻👍"),"2:8 2:4 ");                    /* skin tone */
    CHECK_TEXT(split("🤷‍♂️5"),"2:13 1:1 ");                    /* joiner and selector */
    CHECK_TEXT(split("🇸🇪🇸"),"2:8 1:4 ");                     /* flags take two letters */
    CHECK_TEXT(split("♥️x"),"2:6 1:1 ");                      /* a selector makes it wide */
    km_utf8_set_selector_wide(false); CHECK_TEXT(split("♥️x"),"1:6 1:1 "); km_utf8_set_selector_wide(true);
    CHECK_TEXT(split("\xE1\x84\x92\xE1\x85\xA1\xE1\x86\xAB\xE1\x84\x92"),"2:9 2:3 "); /* Korean */
    CHECK_TEXT(split("a\xE1\x85\xA1z"),"1:4 1:1 ");           /* a vowel has no width of its own */
    CHECK_TEXT(split("a\xED\x9E\xB0z"),"1:4 1:1 ");
    CHECK_TEXT(split("a\xE3\x85\xA4z"),"1:1 1:1 ");           /* and so is the filler */
    char many[64]="a"; for(int i=0;i<20;++i) strcat(many,"\xCC\x81");
    CHECK_TEXT(split(many),"1:31 ");
    CHECK(km_utf8_is_space("\xE3\x80\x80",3)); CHECK(km_utf8_is_space(" ",1)); CHECK(!km_utf8_is_space("ab",2));

    COPY(km_utf8_sanitise("a\tb\nc\\d\x1B\x7F é\xFF"),"a\\tb\\nc\\\\d\\033\\177 é\\377");
    COPY(km_utf8_visible("a\tb\nc\0" "7\0z",9),"a\tb\nc\\0007\\0z");
    COPY(km_utf8_vis("\x01\x80\xA0\r\a",5,KM_VIS_SAFE|KM_VIS_NOSLASH),"^AM^@\\240\r\a");
    COPY(km_utf8_vis("\x01\xE1\x7F",3,0),"\\^A\\M-a\\^?");
    COPY(km_utf8_vis("$a $1 ${ \"$",11,KM_VIS_DQ|KM_VIS_OCTAL),"\\$a $1 \\${ \\\"$");
    COPY(km_utf8_underscores("aé漢\tb"),"a____b");
    COPY(km_utf8_trim("a漢字b",3),"a漢"); COPY(km_utf8_trim("a漢字b",2),"a"); COPY(km_utf8_trim("abc",0),"");
    COPY(km_utf8_trim("a\tbc",2),"ab"); COPY(km_utf8_trim("e\xCC\x81z",1),"e");
    COPY(km_utf8_rtrim("a漢字b",3),"字b"); COPY(km_utf8_rtrim("a漢字b",2),"b"); COPY(km_utf8_rtrim("abc",5),"abc");
    COPY(km_utf8_pad("漢",4),"漢  "); COPY(km_utf8_rpad("漢",4),"  漢"); COPY(km_utf8_pad("abc",2),"abc");
    return test_result();
}
