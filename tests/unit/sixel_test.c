/* SPDX-License-Identifier: MIT */
#include "../../src/graphics.h"
#include "../../src/screen_draw.h"
#include "../../src/sixel.h"
#include "test.h"

/* What tmux 3.8a, built with Sixel, sends to a terminal with the same cells. */
static void prints(const char *in, const char *expected) {
    KmSixel *s=km_sixel_parse(in,strlen(in),10,20); KmBuf out={0};
    if(!s) { CHECK_TEXT("not valid",expected); return; }
    unsigned cols,rows; km_sixel_cells(s,&cols,&rows); KmSixel *own=km_sixel_scale(s,10,20,0,0,cols,rows,false);
    CHECK(km_sixel_print(own,s,&out)==(expected!=NULL)); CHECK_TEXT(km_buf_length(&out)?km_buf_string(&out):NULL,expected);
    km_buf_free(&out); km_sixel_free(own); km_sixel_free(s);
}
static void test_codec(void) {
    prints("q#1;2;9;9;9@","\033P9;0q#0;0;0;0;0#1;2;9;9;9#1@---\033\\");
    prints("9;5;3q#1;2;9;9;9@","\033P9;5q#0;0;0;0;0#1;2;9;9;9#1@---\033\\");
    prints("q#7!12~","\033P9;0q#7!12~---\033\\");
    prints("q#0;2;1;2;3!30~#0!5@$#0!3A","\033P9;0q#0;2;1;2;3#0!30~!5@---\033\\");
    for(size_t i=0;i<16;++i) {
        static const char *const bad[16]={"q","q#1025;2;0;0;0~","q#1;2;101;0;0~","q#1;1;361;0;0~","q#1;2;3~","q12~","q\"1;1;10001;5#1~","q\"1;1;30#1~","q\"1;1;30;30;5#1~",
            "q#1~!5","q#1!0~","q#1!~","q#1!10001~","q#1!10000~~","q#1;2;0;0;0\177~","x#1~"};
        KmSixel *s=km_sixel_parse(bad[i],strlen(bad[i]),10,20); CHECK(!s); if(s) printf("%s\n",bad[i]);
        km_sixel_free(s);
    }
    KmSixel *s=km_sixel_parse("q#1;2;100;0;0#2;1;120;50;100#3;1;0;50;100#4;1;240;50;100#1@#2@#3@#4@#1A",45+27,10,20); CHECK(s!=NULL);
    if(s) {
        uint8_t *p=km_sixel_rgba(s); static const uint8_t first[]={255,0,0,255,255,0,0,255,0,0,255,255,0,255,0,255};
        CHECK(!memcmp(p,first,sizeof(first))); km_free(p); km_sixel_free(s);
    }
    char *text=km_images_sixel_text(4,2); CHECK_TEXT(text,"SIXEL IMAGE (4x2)\n++++\n"); km_free(text);
}

/* Four columns and three rows. */
static const char image[]="q\"1;1;40;60#1~";
static KmScreen *with_image(unsigned x, unsigned y) {
    KmScreen *s=km_screen_new(80,24,100); km_draw_move(s,x,y,false); km_images_put_sixel(s,image,sizeof(image)-1,10,20,KM_COLOUR_DEFAULT); return s;
}
static void at(KmScreen *s, int x, int y, unsigned cols, unsigned rows) { /* x -1: no image. Frees the screen */
    const KmSixelPlace *p=s->images && s->images->sixels.count?s->images->sixels.items[0]:NULL;
    if(!p || x<0) CHECK_INT(p?(int)p->x:-1,x); else { CHECK_INT(p->x,x); CHECK_INT(p->y,y); CHECK_INT(p->cols,cols); CHECK_INT(p->rows,rows); }
    km_screen_free(s);
}
static void test_places(void) {
    KmScreen *s=with_image(4,4); CHECK_INT(s->cx,0); CHECK_INT(s->cy,7); at(s,4,4,4,3);
    s=with_image(4,23); CHECK_INT(s->cy,23); at(s,4,20,4,3);
    s=with_image(4,4); km_draw_scroll_up(s,6,KM_COLOUR_DEFAULT); at(s,4,0,4,1);
    s=with_image(4,4); km_draw_scroll_up(s,7,KM_COLOUR_DEFAULT); at(s,-1,0,0,0);
    s=with_image(4,4); km_draw_scroll_down(s,1,KM_COLOUR_DEFAULT); at(s,-1,0,0,0);
    KmCell c=KM_CELL_DEFAULT;
    s=with_image(4,4); km_draw_move(s,0,5,false); km_draw_text(s,&c,"abcd",4,0); at(s,4,4,4,3);
    s=with_image(4,4); km_draw_move(s,0,5,false); km_draw_text(s,&c,"abcde",5,0); at(s,-1,0,0,0);
    s=with_image(4,4); km_draw_move(s,0,0,false); km_draw_erase_screen_before(s,KM_COLOUR_DEFAULT); at(s,-1,0,0,0);
    s=with_image(4,4); km_draw_move(s,0,4,false); km_draw_erase_screen_before(s,KM_COLOUR_DEFAULT); at(s,4,4,4,3);
    s=with_image(4,4); km_screen_resize(s,80,24,true); at(s,-1,0,0,0);
    s=with_image(4,4); km_screen_enter_alternate(s,&c,true); CHECK(!s->images); km_screen_resize(s,70,20,false); km_screen_leave_alternate(s,&c,true); at(s,4,4,4,3);
    s=km_screen_new(80,24,0); for(int i=0;i<25;++i) { km_draw_move(s,0,0,false); km_images_put_sixel(s,image,sizeof(image)-1,10,20,KM_COLOUR_DEFAULT); }
    CHECK_INT(s->images->sixels.count,19); km_screen_free(s); /* tmux drops the oldest when there are 20 */
}
/* Nothing that a program sends may do harm. */
static void test_random(void) {
    static const char letters[]="\"#!$-;0123456789~?@AN0125;;;q\r"; srand(1); KmScreen *s=km_screen_new(40,10,50);
    for(int i=0;i<20000;++i) {
        char text[96]="q"; size_t n=1; unsigned length=(unsigned)rand()%90;
        if(i%3) n=(size_t)sprintf(text,"q\"1;1;%d;%d#%d;%d;%d;9;9",rand()%300,rand()%300,rand()%20,rand()%3+1,rand()%99);
        while(n<length) text[n++]=letters[(size_t)rand()%(sizeof(letters)-1)];
        km_draw_move(s,rand()%40,rand()%10,false); km_images_put_sixel(s,text,n,1+(unsigned)rand()%20,1+(unsigned)rand()%40,KM_COLOUR_DEFAULT);
        if(i%5==0) km_draw_scroll_up(s,1+(unsigned)rand()%4,KM_COLOUR_DEFAULT);
        for(size_t k=0;s->images && k<s->images->sixels.count && i%50==0;++k) {
            const KmSixelPlace *p=s->images->sixels.items[k]; KmBuf out={0};
            KmSixel *own=km_sixel_scale(p->image->sixel,1+(unsigned)rand()%30,1+(unsigned)rand()%30,(unsigned)rand()%3,(unsigned)rand()%3,1+(unsigned)rand()%9,1+(unsigned)rand()%9,false);
            if(own) { km_sixel_print(own,p->image->sixel,&out); uint8_t *pixels=km_sixel_rgba(own); km_free(pixels); }
            km_sixel_free(own); km_buf_free(&out);
        }
    }
    CHECK(true); km_screen_free(s);
}
int main(void) { test_codec(); test_places(); test_random(); return test_result(); }
