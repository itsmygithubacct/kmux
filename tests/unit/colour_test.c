/* SPDX-License-Identifier: MIT */
#include "colour.h"
#include "test.h"
#define RGB(n) ((n)|KM_COLOUR_RGB)
int main(void) {
    static const struct { const char *name; int32_t colour; } names[]={
        {"red",1},{"Red",1},{"1",1},{"default",8},{"terminal",9},{"8",-1},{"brightblue",94},{"94",94},{"98",-1},
        {"colour0",KM_COLOUR_256},{"color255",255|KM_COLOUR_256},{"colour256",-1},{"colour",-1},{"colour1x",-1},
        {"#0a1B2c",RGB(0x0A1B2C)},{"#0a1b2",-1},{"#0a1b2g",-1},{"#0x1b2c",-1},{"",-1},{"nothing",-1},
        {"AliceBlue",RGB(0xF0F8FF)},{"alice blue",RGB(0xF0F8FF)},{"yellow4",RGB(0x8B8B00)},
        {"grey",RGB(0xBEBEBE)},{"grey0",RGB(0)},{"gray50",RGB(0x7F7F7F)},{"grey100",RGB(0xFFFFFF)},{"grey101",-1},
        {"themeblack",KM_COLOUR_THEME},{"themedarkgrey",KM_COLOUR_THEME|3},{"thememagenta",KM_COLOUR_THEME|9}};
    for(size_t i=0;i<KM_COUNT(names);++i) CHECK_INT(km_colour_parse(names[i].name),names[i].colour);
    /* Every colour a cell can hold must survive being printed and read. */
    for(int32_t c=0;c<256;++c) CHECK_INT(km_colour_parse(km_colour_name(c|KM_COLOUR_256)),c|KM_COLOUR_256);
    for(int32_t c=0;c<98;c=c==9?90:c+1) CHECK_INT(km_colour_parse(km_colour_name(c)),c);
    for(int32_t c=0;c<KM_THEME_COLOURS;++c) CHECK_INT(km_colour_parse(km_colour_name(c|KM_COLOUR_THEME)),c|KM_COLOUR_THEME);
    CHECK_TEXT(km_colour_name(KM_RGB(1,2,0xAB)),"#0102ab"); CHECK_TEXT(km_colour_name(-1),"none");
    CHECK_TEXT(km_colour_name(12),"invalid"); CHECK_TEXT(km_colour_name(KM_COLOUR_THEME|10),"invalid");

    static const struct { const char *text; int32_t colour; } x11[]={
        {"rgb:ff/00/80",RGB(0xFF0080)},{"rgb:ffff/0000/8000",RGB(0xFF0080)},{"#ff0080",RGB(0xFF0080)},
        {"#ffff00008000",RGB(0xFF0080)},{"255,0,128",RGB(0xFF0080)},{"256,0,128x",RGB(0x000080)},
        {"cmy:0/0.5/1",RGB(0xFF7F00)},{"cmyk:0/0/0/0.5",RGB(0x7F7F7F)},{"cmy:2/0/0",-1},{"cmy:nan/0/0",-1},
        {"  Red ",RGB(0xFF0000)},{"rgb:f/0/8",-1},{"rgb:ff/00/8",-1},{"",-1},{"?",-1},{"colour1",-1}};
    for(size_t i=0;i<KM_COUNT(x11);++i) CHECK_INT(km_colour_parse_x11(x11[i].text),x11[i].colour);

    CHECK_INT(km_colour_find_rgb(0,0,0),16|KM_COLOUR_256); CHECK_INT(km_colour_find_rgb(255,255,255),231|KM_COLOUR_256);
    CHECK_INT(km_colour_find_rgb(8,8,8),232|KM_COLOUR_256); CHECK_INT(km_colour_find_rgb(0x5F,0x87,0xAF),67|KM_COLOUR_256);
    CHECK_INT(km_colour_to_rgb(1),RGB(0x800000)); CHECK_INT(km_colour_to_rgb(91),RGB(0xFF0000));
    CHECK_INT(km_colour_to_rgb(8),-1); CHECK_INT(km_colour_to_rgb(-1),-1); CHECK_INT(km_colour_to_rgb(255|KM_COLOUR_256),RGB(0xEEEEEE));
    CHECK_INT(km_colour_256_to_16(255|KM_COLOUR_256),15); CHECK_INT(km_colour_256_to_16(196|KM_COLOUR_256),9);
    CHECK_INT(km_colour_dim(KM_RGB(100,200,50),50),KM_RGB(50,100,25)); CHECK_INT(km_colour_dim(8,50),8);
    CHECK_INT(km_colour_is_light(7),1); CHECK_INT(km_colour_is_light(0),0); CHECK_INT(km_colour_is_light(8),-1);
    CHECK_INT(km_colour_is_light(KM_RGB(128,127,127)),0); CHECK_INT(km_colour_is_light(KM_RGB(128,128,127)),1);
    CHECK_TEXT(km_colour_theme_option(3,false),"dark-theme-dark-grey"); CHECK(!km_colour_theme_option(10,true));
    int sgr[5];
    CHECK_INT(km_colour_sgr(3,40,sgr),1); CHECK_INT(sgr[0],43); km_colour_sgr(93,40,sgr); CHECK_INT(sgr[0],103);
    CHECK_INT(km_colour_sgr(KM_COLOUR_DEFAULT,50,sgr),0); CHECK_INT(km_colour_sgr(KM_COLOUR_THEME|2,50,sgr),3);
    CHECK_INT(km_colour_sgr(KM_RGB(1,2,3),30,sgr),5); CHECK_INT(sgr[4],3);

    KmPalette p=KM_PALETTE_DEFAULT; int32_t defaults[256];
    for(int i=0;i<256;++i) defaults[i]=i==3?KM_RGB(3,3,3):KM_COLOUR_NONE;
    CHECK_INT(km_palette_get(NULL,1),-1); CHECK_INT(km_palette_get(&p,1),-1);
    CHECK(!km_palette_set(&p,1,-1)); CHECK(!km_palette_set(&p,256,1)); CHECK(km_palette_set(&p,9,KM_RGB(1,1,1)));
    km_palette_set_defaults(&p,defaults);
    CHECK_INT(km_palette_get(&p,91),KM_RGB(1,1,1)); CHECK_INT(km_palette_get(&p,9|KM_COLOUR_256),KM_RGB(1,1,1));
    CHECK_INT(km_palette_get(&p,3),KM_RGB(3,3,3)); CHECK_INT(km_palette_get(&p,9),-1); CHECK_INT(km_palette_get(&p,-1),-1);
    CHECK_INT(km_palette_get(&p,KM_RGB(0,0,3)),-1);
    km_palette_clear(&p); CHECK_INT(km_palette_get(&p,91),-1); CHECK_INT(km_palette_get(&p,3),KM_RGB(3,3,3));
    km_palette_free(&p); CHECK_INT(km_palette_get(&p,3),-1);

    CHECK_TEXT(km_attributes_name(0),"none"); CHECK_TEXT(km_attributes_name(KM_ATTR_BRIGHT|KM_ATTR_CHARSET),"acs,bright");
    for(unsigned bit=1;bit<=KM_ATTR_OVERLINE;bit<<=1) CHECK_INT(km_attributes_parse(km_attributes_name(bit)),bit);
    CHECK_INT(km_attributes_parse("Bold,dim | italics"),KM_ATTR_BRIGHT|KM_ATTR_DIM|KM_ATTR_ITALICS);
    CHECK_INT(km_attributes_parse("none"),0); CHECK_INT(km_attributes_parse(""),-1); CHECK_INT(km_attributes_parse("dim,"),-1);
    CHECK_INT(km_attributes_parse(" dim"),-1); CHECK_INT(km_attributes_parse("dim,none"),-1);
    return test_result();
}
