/* SPDX-License-Identifier: MIT */
#include "grid.h"
#include "test.h"

static void put(KmGrid *g, unsigned x, unsigned row, const char *text) {
    KmCell c=KM_CELL_DEFAULT; km_grid_set_ascii(g,x,row,&c,text,(unsigned)strlen(text));
}
static void put_wide(KmGrid *g, unsigned x, unsigned row) {
    KmCell c=KM_CELL_DEFAULT; memcpy(c.text,"\xE6\xBC\xA2",3); c.size=3; c.width=2;
    km_grid_set(g,x,row,&c); km_grid_set_padding(g,x+1,row,KM_COLOUR_DEFAULT);
}
/* All rows, one after another: text, W for wrapped, and a bar where the screen starts. */
static const char *all(const KmGrid *g) {
    static KmBuf b; km_buf_clear(&b);
    for(unsigned y=0;y<km_grid_history(g)+km_grid_rows(g);++y) {
        char *text=km_grid_text(g,NULL,0,y,km_grid_cols(g),KM_TEXT_TRIM,NULL);
        if(y==km_grid_history(g)) km_buf_add_byte(&b,'|');
        km_buf_printf(&b,"%s%s/",text,km_grid_line_flags(g,y)&KM_LINE_WRAPPED?"+":""); km_free(text);
    }
    return km_buf_string(&b);
}
static bool same_cell(const KmCell *a, const KmCell *b) {
    return a->size==b->size && a->width==b->width && a->flags==b->flags && a->attr==b->attr && a->fg==b->fg &&
           a->bg==b->bg && a->us==b->us && a->link==b->link && !memcmp(a->text,b->text,a->size);
}

static void test_cells(void) {
    KmGrid *g=km_grid_new(80,24,100); KmCell c,back;
    static const KmCell cells[]={
        {.text="a",.size=1,.width=1,.fg=8,.bg=8,.us=8},{.text="b",.size=1,.width=1,.fg=91,.bg=9,.us=8,.attr=0xFF},
        {.text="c",.size=1,.width=1,.fg=200|KM_COLOUR_256,.bg=KM_COLOUR_256,.us=8,.flags=KM_CELL_NOPALETTE},
        {.text="d",.size=1,.width=1,.fg=KM_RGB(1,2,3),.bg=8,.us=8},{.text="e",.size=1,.width=1,.fg=8,.bg=8,.us=5|KM_COLOUR_256},
        {.text="f",.size=1,.width=1,.fg=8,.bg=KM_COLOUR_THEME|3,.us=8,.link=7},{.text="g",.size=1,.width=1,.fg=8,.bg=8,.us=8,.attr=0x2000},
        {.text="\xE6\xBC\xA2",.size=3,.width=2,.fg=1,.bg=2,.us=8},{.text="0123456789012345678901234567890",.size=31,.width=1,.fg=8,.bg=8,.us=8},
        {.text="        ",.size=8,.width=8,.fg=8,.bg=8,.us=8,.flags=KM_CELL_TAB}};
    for(int pass=0;pass<3;++pass) for(unsigned i=0;i<KM_COUNT(cells);++i) {
        /* Every kind of cell over every other kind. */
        for(unsigned x=0;x<KM_COUNT(cells);++x) {
            km_grid_set(g,x,3,&cells[(x+i)%KM_COUNT(cells)]); km_grid_get(g,x,3,&back); CHECK(same_cell(&back,&cells[(x+i)%KM_COUNT(cells)]));
        }
    }
    CHECK_INT(km_grid_line_flags(g,3),KM_LINE_EXTENDED|KM_LINE_LINK); CHECK_INT(km_grid_line_cells(g,3),10); CHECK_INT(km_grid_line_size(g,3),20);
    for(unsigned y=0;y<4;++y) km_grid_scroll_history(g,KM_COLOUR_DEFAULT);
    KmGrid *copy=km_grid_copy(g);
    for(unsigned x=0;x<KM_COUNT(cells);++x) { km_grid_get(copy,x,3,&back); CHECK(same_cell(&back,&cells[(x+9)%KM_COUNT(cells)])); }
    CHECK(km_grid_line_time(g,3)>0); CHECK_INT(km_grid_line_time(g,4),0); CHECK_INT(km_grid_line_revision(g,3),km_grid_line_revision(copy,3));
    km_grid_free(copy);
    /* Out of range is ignored. */
    c=KM_CELL_DEFAULT; km_grid_set(g,0x7FFF,3,&c); km_grid_set(g,0,99,&c); km_grid_set_ascii(g,78,3,&c,"abc",3); km_grid_clear(g,0,27,80,2,8);
    km_grid_move_cells(g,3,79,0,2,8); km_grid_move_lines(g,0,27,2,8); km_grid_scroll_region(g,3,24,8,true); km_grid_get(g,500,500,&c); CHECK_INT(c.flags,0);
    CHECK_INT(km_grid_history(g),4); CHECK_INT(km_grid_line_size(g,3),20);
    /* An erased cell that was more than a plain byte no longer counts as cleared. */
    km_grid_clear(g,0,3,5,1,KM_COLOUR_DEFAULT); km_grid_get(g,0,3,&c); CHECK_INT(c.flags,0);
    put(g,0,5,"abcd"); km_grid_clear(g,1,5,2,1,KM_RGB(1,1,1)); km_grid_get(g,1,5,&c); CHECK_INT(c.flags,0); CHECK_INT(c.bg,KM_RGB(1,1,1));
    km_grid_clear(g,0,5,1,1,4); km_grid_get(g,0,5,&c); CHECK_INT(c.flags,KM_CELL_CLEARED); CHECK_INT(c.bg,4);
    uint64_t revision=km_grid_line_revision(g,5); km_grid_get(g,0,5,&c); CHECK(km_grid_line_revision(g,5)==revision); km_grid_set(g,0,5,&c); CHECK(km_grid_line_revision(g,5)!=revision);
    km_grid_free(g);
}
static void test_scrolling(void) {
    KmGrid *g=km_grid_new(10,4,20); char text[12];
    for(int i=0;i<4;++i) { snprintf(text,sizeof(text),"%d",i); put(g,0,(unsigned)i,text); }
    km_grid_scroll_region(g,1,2,8,true); CHECK_TEXT(all(g),"1/|0/2//3/");
    km_grid_scroll_region(g,0,3,8,true); CHECK_TEXT(all(g),"1/0/|2//3//");
    km_grid_scroll_region(g,0,2,8,false); CHECK_TEXT(all(g),"1/0/|/3///");
    km_grid_clear_history(g); CHECK_TEXT(all(g),"|/3///"); CHECK_INT(km_grid_counters(g).generation,1);
    for(int i=0;i<40;++i) { snprintf(text,sizeof(text),"%d",i); put(g,0,km_grid_history(g)+3,text); km_grid_scroll_history(g,8); }
    CHECK_INT(km_grid_history(g),20); km_grid_scroll_history(g,8); CHECK_INT(km_grid_history(g),19); CHECK_INT(km_grid_counters(g).collected,22);
    km_grid_set_history_limit(g,3); CHECK_TEXT(all(g),"35/36/37/|38/39///"); CHECK_INT(km_grid_counters(g).added,43);
    km_grid_clear_into_history(g,8); CHECK_TEXT(all(g),"37/38/39/|////");
    km_grid_free(g);
}
static void test_reflow(void) {
    KmGrid *g=km_grid_new(10,3,100); unsigned x=9,row=1;
    put(g,0,0,"0123456789"); km_grid_set_line_flags(g,0,KM_LINE_WRAPPED); put(g,0,1,"abc"); put_wide(g,3,1); put(g,0,2,"end");
    x=1; km_grid_reflow(g,4,&x,&row); CHECK_TEXT(all(g),"0123+/4567+/|89ab+/c漢/end/"); CHECK_INT(x,3); CHECK_INT(row,2);
    km_grid_reflow(g,5,&x,&row); CHECK_TEXT(all(g),"01234+/|56789+/abc漢/end/"); CHECK_INT(x,1); CHECK_INT(row,2);
    km_grid_reflow(g,1,&x,&row); km_grid_reflow(g,10,&x,&row); CHECK_INT(row,1); CHECK_INT(km_grid_cols(g),10);
    /* Rows go into history and come back, and blank ones below the cursor go first. */
    km_grid_free(g); g=km_grid_new(10,4,100); put(g,0,0,"a"); put(g,0,1,"b");
    CHECK_INT(km_grid_resize_rows(g,3,1,true),0); CHECK_TEXT(all(g),"|a/b//"); km_grid_resize_rows(g,1,1,true); CHECK_TEXT(all(g),"a/|b/");
    km_grid_resize_rows(g,4,0,true); CHECK_TEXT(all(g),"|a/b///"); km_grid_keep_history(g,false);
    CHECK_INT(km_grid_resize_rows(g,1,1,true),1); CHECK_TEXT(all(g),"|b/");
    km_grid_free(g);
}
/* History has to be cheap, and rewriting a cell must not use more and more memory. */
static void test_memory(void) {
    KmGrid *g=km_grid_new(80,24,50000); KmCell red=KM_CELL_DEFAULT; red.fg=1; red.attr=KM_ATTR_BRIGHT;
    char text[81]; memset(text,'x',80); text[80]=0;
    for(int i=0;i<51000;++i) {
        unsigned row=km_grid_history(g)+23; put(g,0,row,text);
        if(i%10==0) km_grid_set_ascii(g,4,row,&red,"red",3);
        km_grid_scroll_history(g,KM_COLOUR_DEFAULT);
    }
    size_t bytes=km_grid_bytes(g); CHECK(km_grid_history(g)>=45000); CHECK(bytes<9000000);
    km_grid_clear_history(g); CHECK(km_grid_bytes(g)<24*600);
    KmCell c=KM_CELL_DEFAULT; memset(c.text,'z',sizeof(c.text));
    for(int i=0;i<100000;++i) { c.size=(uint8_t)(5+i%28); km_grid_set(g,(unsigned)i%7,0,&c); if(i%5==0) km_grid_move_cells(g,0,10,0,7,KM_RGB(1,1,i&255)); }
    CHECK(km_grid_bytes(g)<24*700);
    km_grid_free(g);
}
static void check_text(const KmGrid *g, const KmLinks *links, unsigned flags, const char *expected) {
    KmCell last=KM_CELL_DEFAULT; char *text=km_grid_text(g,links,0,0,km_grid_cols(g),flags,&last); CHECK_TEXT(text,expected); km_free(text);
}
static void test_text(void) {
    KmGrid *g=km_grid_new(12,1,0); KmCell c=KM_CELL_DEFAULT; KmLinks *links=km_links_new();
    c.attr=KM_ATTR_BRIGHT|KM_ATTR_UNDERSCORE_3; c.fg=1; c.us=KM_RGB(1,2,3); km_grid_set_ascii(g,0,0,&c,"a",1);
    c=KM_CELL_DEFAULT; c.bg=KM_RGB(4,5,6); km_grid_set_ascii(g,1,0,&c,"\\",1); c=KM_CELL_DEFAULT; km_grid_set_ascii(g,2,0,&c,"  ",2);
    CHECK_INT(km_grid_line_size(g,0),6);
    check_text(g,links,KM_TEXT_TRIM,"a\\"); check_text(g,links,0,"a\\  "); check_text(g,links,KM_TEXT_OCTAL,"a\\\\  ");
    check_text(g,links,KM_TEXT_ESCAPES,"\033[1;4:3m\033[31m\033[58;2;1;2;3ma\033[0m\033[48;2;4;5;6m\\\033[49m  ");
    c.link=km_links_put(links,"http://a","i"); c.attr=KM_ATTR_CHARSET; km_grid_set_ascii(g,0,0,&c,"q",1); km_grid_clear(g,1,0,11,1,8);
    check_text(g,links,KM_TEXT_ESCAPES|KM_TEXT_TRIM,"\016\033]8;id=i;http://a\033\\q\017\033]8;;\033\\");
    check_text(g,links,KM_TEXT_ESCAPES|KM_TEXT_OCTAL|KM_TEXT_TRIM,"\\016\\033]8;id=i;http://a\\033\\\\q\\017\\033]8;;\\033\\\\");
    char *dump=km_grid_dump(g,links);
    CHECK(strstr(dump,"G 12x1 (0/0)\n\tL 0 (0) flags=EXTENDED,HYPERLINK[102] 4/6\n\t\tC 0,0 data=(1,1,q) flags=NONE[0] "
                      "attr=CHARSET[80] fg=default[8] bg=default[8] us=default[8] link=http://a linkid=i\n")==dump);
    km_free(dump); km_links_free(links); km_grid_free(g);
}
/* A copy that follows is the same as a new one. */
static void test_follow(void) {
    KmGrid *g=km_grid_new(20,4,30),*copy=km_grid_copy(g); KmGridCounters since=km_grid_counters(g); char text[24]; unsigned again=0;
    for(int i=0;i<200;++i) {
        snprintf(text,sizeof(text),"line %d",i);
        if(i%3) km_grid_scroll_region(g,0,3,8,true);
        if(i%7==0) km_grid_scroll_region(g,1,2,8,true);
        put(g,0,km_grid_history(g)+(unsigned)i%4,text);
        if(i==90) km_grid_clear_history(g);
        if(i==120) km_grid_resize_rows(g,3,2,false);
        if(i==121) km_grid_resize_rows(g,4,2,false);
        if(i%5) continue;
        if(!km_grid_follow(copy,g,since)) { km_grid_free(copy); copy=km_grid_copy(g); ++again; }
        since=km_grid_counters(g);
        char *a=km_grid_dump(g,NULL),*b=km_grid_dump(copy,NULL); CHECK_TEXT(b,a); km_free(a); km_free(b);
        CHECK_INT(km_grid_history(copy),km_grid_history(g)); CHECK_INT(km_grid_line_time(copy,0),km_grid_line_time(g,0));
    }
    CHECK_INT(again,3);
    km_grid_free(g); km_grid_free(copy);
}
static void test_plain_text(void) {
    KmGrid *g=km_grid_new(12,1,0); KmBuf out={0};
    put(g,0,0,"ab"); CHECK(km_grid_add_text(g,1,0,5,&out)); CHECK_TEXT(km_buf_string(&out),"b   "); km_buf_clear(&out);
    put_wide(g,3,0); CHECK(!km_grid_add_text(g,0,0,12,&out)); CHECK_TEXT(km_buf_string(&out),"ab 漢       ");
    km_buf_free(&out); km_grid_free(g);
}
int main(void) { test_follow(); test_plain_text(); test_cells(); test_scrolling(); test_reflow(); test_memory(); test_text(); return test_result(); }
