/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "cases.h"
#include "formats.h"
#include "links.h"
#include "style.h"
#include <locale.h>

enum { COLUMNS=40 };
static KmScreen screen;
static KmStyleRanges ranges;
static void clear(unsigned cols, const KmCell *base) {
    km_grid_free(screen.grid); km_links_free(screen.links); km_style_ranges_free(&ranges);
    screen=(KmScreen){.grid=km_grid_new(cols,1,0),.cols=cols,.rows=1,.links=km_links_new()};
    for(unsigned x=0;x<cols;++x) km_grid_set(screen.grid,x,0,base);
}
static KmCell base_cell(void) {
    KmCell base=KM_CELL_DEFAULT; base.fg=6; base.bg=4;
    return base;
}
static char *text_of(unsigned flags) {
    KmCell last=KM_CELL_DEFAULT;
    return km_grid_text(screen.grid,screen.links,0,0,screen.cols,flags,&last);
}
static void add_range(KmBuf *out, const KmStyleRange *r) {
    static const char *const names[]={"","left","right","pane","window","session","","control"};
    km_buf_printf(out,"%s,",!r?"":r->type==KM_RANGE_USER?r->string:names[r->type]);
}
/* As update of the status line does it: the line, then what is under the mouse in each column. */
static char *run_draw(const char *input, size_t length) {
    KmScope scope=world_scope(0,0,0); KmCell base=base_cell(); KmBuf out={0}; (void)length;
    char *text=km_format_text(&scope,input);
    clear(COLUMNS,&base); km_styled_draw(&screen,&base,COLUMNS,text,&ranges,false); km_free(text);
    text=text_of(KM_TEXT_ESCAPES|KM_TEXT_TRIM|KM_TEXT_EMPTY_CELLS);
    km_buf_printf(&out,"%s\n",text); km_free(text);
    for(unsigned x=0;x<COLUMNS;++x) add_range(&out,km_style_range_at(&ranges,x));
    return km_buf_take(&out);
}

static void test_details(void) {
    KmCell base=base_cell(),cell; const char *uri,*id;
    clear(20,&base); screen.cx=3;
    km_styled_draw(&screen,&base,5,"#[range=window|7 fg=red]ab#[range=pane|%2]cdefgh#[norange]",&ranges,true);
    char *text=text_of(0); CHECK_TEXT(text,"   abcde            "); km_free(text); CHECK_INT(screen.cx,3);
    km_grid_get(screen.grid,3,0,&cell); CHECK_INT(cell.fg,6); /* the base's colours */
    CHECK_INT(ranges.count,2);
    if(ranges.count==2) {
        CHECK_INT(ranges.items[0].argument,7); CHECK_INT(ranges.items[0].start,0); CHECK_INT(ranges.items[0].end,2);
        CHECK_INT(ranges.items[1].argument,2); CHECK_INT(ranges.items[1].start,2); CHECK_INT(ranges.items[1].end,5);
    }
    clear(20,&base); km_styled_draw(&screen,&base,20,"#[link=http://a/]a#[nolink]b#[link=http://a/]c#[acs]q",NULL,false);
    km_grid_get(screen.grid,0,0,&cell); uint32_t link=cell.link;
    CHECK(km_links_get(screen.links,link,&uri,&id,NULL)); CHECK_TEXT(uri,"http://a/"); CHECK_TEXT(id,"http://a/");
    km_grid_get(screen.grid,1,0,&cell); CHECK_INT(cell.link,0);
    km_grid_get(screen.grid,2,0,&cell); CHECK_INT(cell.link,link);
    km_grid_get(screen.grid,3,0,&cell); CHECK(cell.attr&KM_ATTR_CHARSET); CHECK(*cell.text=='q');
    /* Wider than the screen, and no room at all. */
    clear(4,&base); km_styled_draw(&screen,&base,100,"abcdefgh#[align=right]xy#[fill=red]",&ranges,false);
    text=text_of(0); CHECK_TEXT(text,"abcx"); km_free(text);
    clear(4,&base); km_styled_draw(&screen,&base,0,"abc#[align=centre]d#[list=on align=left]e#[nolist]f",&ranges,false);
    text=text_of(0); CHECK_TEXT(text,"    "); km_free(text);
}
static void test_hostile(void) {
    static const char *const parts[]={"#[","]","#","##","a","0123456789","中","\xcc\x81","\xff","\x01","👍","🏽","‍","❤","️","🇬",
        "#[list=on]","#[list=focus]","#[nolist]","#[list=on align=right]","#[align=centre list=on]","#[list=left-marker]","#[list=right-marker]",
        "#[align=left]","#[align=centre]","#[align=right]","#[align=absolute-centre]","#[list=on align=absolute-centre]","#[range=user|a]",
        "#[norange]","#[range=window|1]","#[fill=red]","#[push-default]","#[pop-default]","#[set-default]","#[ignore]","#[link=x]"," "};
    unsigned seed=99; KmCell base=base_cell();
    for(int i=0;i<20000;++i) {
        KmBuf text={0}; seed=seed*1103515245+12345; unsigned count=1+(seed>>16)%30,cols=1+(seed>>20)%50;
        for(unsigned j=0;j<count;++j) { seed=seed*1103515245+12345; km_buf_add_string(&text,parts[(seed>>16)%KM_COUNT(parts)]); }
        clear(cols,&base); screen.cx=seed%cols;
        km_styled_draw(&screen,&base,(seed>>8)%60,km_buf_string(&text),&ranges,seed&1);
        /* Bytes that are left out can bring a # and a [ together, also in tmux. */
        bool plain=!strpbrk(km_buf_string(&text),"\x01\xff"); unsigned limit=(seed>>4)%20;
        char *part=km_styled_trim_left(km_buf_string(&text),limit); CHECK(!plain || km_styled_width(part)<=limit); km_free(part);
        part=km_styled_trim_right(km_buf_string(&text),limit); CHECK(!plain || km_styled_width(part)<=limit);
        km_free(part); km_buf_free(&text);
    }
}
int main(void) {
    setlocale(LC_CTYPE,"C.UTF-8");
    world_make("data/format.setup"); run_cases("data/drawn.txt",run_draw);
    test_details(); test_hostile();
    km_grid_free(screen.grid); km_links_free(screen.links); km_style_ranges_free(&ranges); world_free();
    return test_result();
}
