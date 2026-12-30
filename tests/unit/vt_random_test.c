/* SPDX-License-Identifier: MIT */
/* Random output of a hostile program, in pieces that are cut anywhere. Two parsers get the
 * same bytes in different pieces and must agree, and nothing may leave its limits. */
#include "vt.h"
#include "test.h"

static uint64_t state=1;
static unsigned rnd(unsigned n) { state^=state<<13; state^=state>>7; state^=state<<17; return (unsigned)(state>>20)%n; }

static void add_piece(KmBuf *b) {
    static const char *const words[]={"\r\n","\t","\b","\016","\017","\033M","\033D","\0337","\0338","\033c","\033#8","\033(0","\033(B",
        "\xE6\xBC\xA2","\xCC\x81","\xE2\x80\x8D","\xEF\xB8\x8F","\xF0\x9F\x91\x8D","\xF0\x9F\x8F\xBB","\xE1\x84\x92\xE1\x85\xA1",
        "\033[?1049h","\033[?1049l","\033[?47h","\033[?47l","\033[?6h","\033[?6l","\033[?7l","\033[?7h","\033[4h","\033[4l","\033[r",
        "\033]2;title\007","\033]8;id=a;http://x\033\\","\033]8;;\007","\033]133;A\007","\033]133;D;3\007","\033]4;1;red\007",
        "\033]52;c;aGk=\007","\033P$q q\033\\","\033_x\033\\","\033kn\033\\","\033]104\007","\033[22t","\033[23t","\033[3J"};
    static const char finals[]="@ABCDEFGHIJKLMPSTXZ`abcdfghlmnqrstu";
    unsigned n;
    switch(rnd(8)) {
    case 0: case 1: for(n=1+rnd(30);n;--n) km_buf_add_byte(b,(uint8_t)(32+rnd(95))); break;
    case 2: for(n=1+rnd(8);n;--n) km_buf_add_byte(b,(uint8_t)rnd(256)); break;
    case 3: case 4: km_buf_add_string(b,words[rnd(KM_COUNT(words))]); break;
    default:
        km_buf_add_string(b,"\033["); if(!rnd(12)) km_buf_add_byte(b,"?>=!:"[rnd(5)]);
        for(n=rnd(rnd(8)?4:40);n;--n) km_buf_printf(b,"%u%c",rnd(rnd(6)?30:2147483647),";;;:"[rnd(4)]);
        km_buf_add_byte(b,(uint8_t)finals[rnd(sizeof(finals)-1)]);
    }
}
static void check_limits(const KmScreen *s, unsigned widest, unsigned limit) {
    CHECK(s->cols==km_grid_cols(s->grid) && s->rows==km_grid_rows(s->grid));
    /* As in tmux, the cursor can be outside a screen that got smaller. */
    CHECK(s->cx<=widest+2); CHECK(s->cy<s->rows);
    CHECK(s->top<=s->bottom && s->bottom<s->rows); 
    /* A narrower screen makes more lines, and they go into history all at once. */
    CHECK(km_grid_history(s->grid)<=(limit+13)*(widest+2)+13);
    CHECK(s->title_stack.count<=10); CHECK(strlen(s->title)<=2*1024*1024);
    for(unsigned y=0;y<km_grid_history(s->grid)+s->rows;++y) if(km_grid_line_cells(s->grid,y)>widest+2) CHECK(!"a line is too long");
}
static void compare(const KmScreen *a, const KmScreen *b) {
    CHECK_INT(a->cx,b->cx); CHECK_INT(a->cy,b->cy); CHECK_INT(a->mode,b->mode); CHECK_INT(a->top,b->top); CHECK_INT(a->bottom,b->bottom);
    CHECK_TEXT(a->title,b->title); CHECK_INT(km_grid_history(a->grid),km_grid_history(b->grid));
    if(km_grid_history(a->grid)!=km_grid_history(b->grid)) return;
    for(unsigned y=0;y<km_grid_history(a->grid)+a->rows;++y) {
        char *p=km_grid_text(a->grid,a->links,0,y,a->cols,KM_TEXT_ESCAPES|KM_TEXT_TRIM,NULL);
        char *q=km_grid_text(b->grid,b->links,0,y,b->cols,KM_TEXT_ESCAPES|KM_TEXT_TRIM,NULL);
        CHECK_TEXT(p,q); km_free(p); km_free(q);
    }
}
int main(void) {
    static const KmVtHost none={0}; KmBuf in={0};
    for(unsigned round=0;round<400 && !test_failures;++round) {
        state=round*0x9E3779B97F4A7C15ull+1; for(int i=0;i<4;++i) rnd(2);
        unsigned cols=1+rnd(rnd(2)?90:8),rows=1+rnd(12),limit=rnd(3)?rnd(60):0,widest=cols;
        KmPalette colours[2]={KM_PALETTE_DEFAULT,KM_PALETTE_DEFAULT}; KmScreen *s[2]; KmVt *vt[2];
        for(int i=0;i<2;++i) { s[i]=km_screen_new(cols,rows,limit); vt[i]=km_vt_new(s[i],&colours[i],&none,NULL); }
        for(unsigned step=0;step<40;++step) {
            km_buf_clear(&in); for(unsigned n=1+rnd(8);n;--n) add_piece(&in);
            const char *bytes=(const char *)km_buf_data(&in); size_t all=km_buf_length(&in);
            km_vt_feed(vt[0],bytes,all);
            for(size_t at=0,n;at<all;at+=n) { n=1+rnd(rnd(2)?3:20); if(n>all-at) n=all-at; km_vt_feed(vt[1],bytes+at,n); }
            if(!rnd(8)) {
                cols=1+rnd(rnd(2)?90:8); rows=1+rnd(12); if(cols>widest) widest=cols;
                for(int i=0;i<2;++i) km_screen_resize(s[i],cols,rows,!s[i]->saved_grid);
            }
            check_limits(s[0],widest,limit);
        }
        compare(s[0],s[1]); if(test_failures) fprintf(stderr,"in round %u\n",round);
        for(int i=0;i<2;++i) { km_vt_free(vt[i]); km_screen_free(s[i]); km_palette_free(&colours[i]); }
    }
    km_buf_free(&in); return test_result();
}
