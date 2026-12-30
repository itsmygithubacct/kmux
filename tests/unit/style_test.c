/* SPDX-License-Identifier: MIT */
#include "colour.h"
#include "style.h"
#include "test.h"
/* What a text is after parsing on top of the default style. */
static void check(const char *text, const char *expected) {
    KmStyle style; const KmCell base=KM_CELL_DEFAULT;
    km_style_from_cell(&style,&base);
    CHECK(km_style_parse(&style,&base,text)); CHECK_TEXT(km_style_print(&style),expected);
}
static void test_print(void) {
    check("","default"); check("default","default"); check("ignore","default");
    check("list=on,range=window|3 align=right","list=on,range=window|3,align=right");
    check("range=pane|%12","range=pane|%12"); check("range=session|$1","range=session|$1");
    check("range=user|abcdefghijklmnopqrstuvwxyz","range=user|abcdefghijklmno");
    check("range=control|3","range=control|3");
    check("range=left,norange","default"); check("range=left,range=foo|1","range=left");
    check("push-default","push-default"); check("LIST=Focus,ALIGN=Absolute-Centre","list=focus,align=absolute-centre");
    check("fg=RED,bg=#aabbcc,us=colour200,fill=blue","fill=blue,fg=red,bg=#aabbcc,us=colour200");
    check("dim=30%","dim=30%"); check("dim=30","dim=30%"); check("dim=30,dim=0","default");
    check("bold,italics,nobold","italics"); check("bold,none","default"); check("noattr","noattr");
    check("width=10","width=10"); check("width=50%,pad=2","width=50%,pad=2"); check("width=50%,width=3","width=3");
    check("link=http://a/b","link=http://a/b"); check("link=x,default","default"); check("link=x,nolink","default");
    check("link=x,link=","default");
}
static void test_base(void) {
    KmStyle style; KmCell base=KM_CELL_DEFAULT; base.fg=1; base.bg=2; base.attr=KM_ATTR_BRIGHT;
    km_style_from_cell(&style,&base);
    CHECK(km_style_parse(&style,&base,"fg=blue,bg=default,us=red")); CHECK_TEXT(km_style_print(&style),"fg=blue,bg=green,us=red,bright");
    /* Nothing changes if one word is wrong. */
    CHECK(!km_style_parse(&style,&base,"fg=green,list=on,nosuch")); CHECK_TEXT(km_style_print(&style),"fg=blue,bg=green,us=red,bright");
    CHECK(km_style_parse(&style,&base,"default")); CHECK_TEXT(km_style_print(&style),"fg=red,bg=green,bright");
    CHECK(!km_style_parse(&style,&base,"xg=red"));
    KmCell cell=KM_CELL_DEFAULT; cell.us=4; km_style_add_to(&style,&cell);
    CHECK_INT(cell.fg,1); CHECK_INT(cell.bg,2); CHECK_INT(cell.us,4); CHECK_INT(cell.attr,KM_ATTR_BRIGHT);
    CHECK(km_style_parse_colour(&style,&base,"")); CHECK_INT(style.cell.fg,KM_COLOUR_NONE);
    CHECK(km_style_parse_colour(&style,&base,"default")); CHECK_INT(style.cell.fg,1);
    CHECK(km_style_parse_colour(&style,&base,"blue")); CHECK_INT(style.cell.fg,4);
    CHECK(!km_style_parse_colour(&style,&base,"fg=blue"));
}
static void test_ranges(void) {
    KmStyleRanges ranges={0}; CHECK(!km_style_range_at(&ranges,0) && !km_style_range_at(NULL,0));
    ranges.items=km_alloc(2*sizeof *ranges.items); ranges.count=2;
    ranges.items[0]=(KmStyleRange){.type=KM_RANGE_LEFT,.start=1,.end=3};
    ranges.items[1]=(KmStyleRange){.type=KM_RANGE_USER,.start=3,.end=4};
    CHECK(!km_style_range_at(&ranges,0)); CHECK(km_style_range_at(&ranges,2)==ranges.items);
    CHECK(km_style_range_at(&ranges,3)==ranges.items+1); CHECK(!km_style_range_at(&ranges,4));
    km_style_ranges_free(&ranges); CHECK(!ranges.items && !ranges.count);
}
int main(void) { test_print(); test_base(); test_ranges(); return test_result(); }
