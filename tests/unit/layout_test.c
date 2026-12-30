/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "layout_window.h"

static void replay(const char *path) {
    FILE *f=fopen(path,"r"); CHECK(f);
    if(!f) return;
    char *op=NULL,*status=NULL,*state=NULL; size_t sizes[3]={0}; Window w={0}; unsigned long line=0; int skipped=0,bad=0;
    while(bad<10 && next_line(f,&op,&sizes[0])) {
        ++line;
        if(!strncmp(op,"> new ",6)) {
            unsigned cols,rows; sscanf(op+6,"%u %u",&cols,&rows);
            km_layout_free(w.layout);
            w=window_start(cols,rows); skipped=0;
            if(!next_line(f,&state,&sizes[2])) break;
            ++line; continue;
        }
        if(!next_line(f,&status,&sizes[1]) || !next_line(f,&state,&sizes[2])) break;
        line+=2;
        if(skipped) continue;
        reason=status;
        bool good=run(&w,op+2,status);
        char *text=describe(&w,state);
        ++test_checks;
        if(good!=(*status=='o') || strcmp(text,state)) {
            fprintf(stderr,"FAIL %s:%lu %.200s\n  %s, expected %.200s\n  is       %s\n  expected %s\n",path,line-2,op,good?"ok":"fail",status,text,state);
            ++test_failures; ++bad; skipped=1; /* the rest of this window would be wrong too */
        }
        km_free(text);
    }
    CHECK(line>1);
    km_layout_free(w.layout); free(op); free(status); free(state); fclose(f);
}

static char *nested(unsigned depth) {
    KmBuf out={0};
    km_buf_add_string(&out,"{\"V\":2,\"L\":");
    for(unsigned i=1;i<depth;++i) km_buf_add_string(&out,"{\"t\":\"h\",\"w\":9,\"h\":9,\"x\":0,\"y\":0,\"c\":[");
    km_buf_add_string(&out,"{\"t\":\"p\",\"w\":9,\"h\":9,\"x\":0,\"y\":0}");
    for(unsigned i=1;i<depth;++i) km_buf_add_string(&out,"]}");
    km_buf_add_string(&out,"}");
    return km_buf_take(&out);
}
static char *nested_old(unsigned depth) {
    KmBuf out={0};
    for(unsigned i=1;i<depth;++i) km_buf_add_string(&out,"9x9,0,0{");
    km_buf_add_string(&out,"9x9,0,0");
    for(unsigned i=1;i<depth;++i) km_buf_add_string(&out,"}");
    char *text=km_buf_take(&out); unsigned sum=0;
    for(const char *s=text;*s;++s) sum=((sum>>1)+((sum&1)<<15)+(unsigned char)*s)&0xffff;
    char *full=km_printf("%04x,%s",sum,text);
    km_free(text);
    return full;
}
/* Whatever the text is, the panes stay and nothing overflows. */
static bool try_text(KmLayout *l, const char *text) {
    KmLayoutFocus focus; char *error=NULL; size_t count=km_layout_count(l);
    bool good=km_layout_apply(l,text,0,&focus,&error);
    CHECK(good==!error); CHECK_INT(km_layout_count(l),count);
    km_free(error);
    if(good) km_free(focus.last);
    char *print=km_layout_print(l,0,0,NULL,0),*old=km_layout_print(l,KM_LAYOUT_OLD,0,NULL,0);
    CHECK(print && old); km_free(print); km_free(old);
    return good;
}
static void test_hostile(void) {
    KmLayout *l=km_layout_new(80,24,0);
    static const char *const texts[]={"","{","}","{}","[","0000","0000,","b25d,80x24,0,0,","{\"V\":2}","{\"V\":2,\"L\":{}}",
        "{\"V\":2,\"L\":{\"t\":\"h\",\"w\":80,\"h\":24,\"x\":0,\"y\":0,\"c\":[]}}",
        "{\"V\":2,\"L\":{\"t\":\"p\",\"w\":99999999999999999999,\"h\":24,\"x\":0,\"y\":0}}",
        "{\"V\":2,\"L\":{\"t\":\"p\",\"w\":4294967297,\"h\":24,\"x\":0,\"y\":0}}",
        "{\"V\":2,\"L\":{\"t\":\"p\",\"w\":-1,\"h\":24,\"x\":0,\"y\":0}}",
        "{\"V\":3,\"L\":{\"t\":\"p\",\"w\":80,\"h\":24,\"x\":0,\"y\":0}}"};
    for(size_t i=0;i<KM_COUNT(texts);++i) CHECK(!try_text(l,texts[i]));
    static const unsigned depths[]={2,100,199,200,1001,1002,50000};
    for(size_t i=0;i<KM_COUNT(depths);++i) {
        char *text=nested(depths[i]),*old=nested_old(depths[i]);
        bool good=try_text(l,text); if(depths[i]>1001) CHECK(!good);
        good=try_text(l,old); CHECK(good==(depths[i]<=1001));
        km_layout_resize(l,40,12); km_layout_resize(l,80,24);
        km_free(text); km_free(old);
    }
    /* Many panes in one text: more than there are is an error, and quick. */
    KmBuf out={0}; km_buf_add_string(&out,"{\"V\":2,\"L\":{\"t\":\"h\",\"w\":199999,\"h\":1,\"x\":0,\"y\":0,\"c\":[");
    for(int i=0;i<100000;++i) km_buf_printf(&out,"%s{\"t\":\"p\",\"w\":1,\"h\":1,\"x\":%d,\"y\":0}",i?",":"",i*2);
    km_buf_add_string(&out,"]}}"); char *many=km_buf_take(&out);
    CHECK(!try_text(l,many)); km_free(many);
    /* Damaged text, always the same. */
    for(uint32_t pane=1;pane<6;++pane) CHECK(km_layout_split(l,pane-1,pane,pane&1?KM_SPLIT_LEFTRIGHT:KM_SPLIT_TOPBOTTOM,-1,0));
    km_layout_float(l,2,5,5,20,6);
    char *good[]={km_layout_print(l,0,0,NULL,0),km_layout_print(l,KM_LAYOUT_OLD,0,NULL,0)};
    static const char bytes[]="{}[]:,\"0123456789-aVLtphvwxyzilcI\\ ";
    uint32_t seed=1; int applied=0;
    for(int round=0;round<4000;++round) {
        char *text=km_strdup(good[round&1]); size_t length=strlen(text);
        for(int i=0;i<1+round%3;++i) {
            seed=seed*1103515245u+12345u; size_t at=(seed>>8)%length;
            seed=seed*1103515245u+12345u; text[at]=bytes[(seed>>8)%(sizeof(bytes)-1)];
        }
        if(round&1) { /* with a right checksum, or nothing else would be looked at */
            unsigned sum=0; char mark[5];
            for(const char *s=text+5;*s;++s) sum=((sum>>1)+((sum&1)<<15)+(unsigned char)*s)&0xffff;
            snprintf(mark,sizeof(mark),"%04x",sum); memcpy(text,mark,4); text[4]=',';
        }
        applied+=try_text(l,text);
        km_layout_resize(l,(unsigned)(round%90),(unsigned)(round%31));
        km_layout_spread(l,(uint32_t)(round%6));
        km_free(text);
    }
    CHECK(applied>0);
    km_free(good[0]); km_free(good[1]); km_layout_free(l);
}
static void check_place(const KmLayout *l, uint32_t pane, int x, int y, unsigned cols, unsigned rows) {
    KmPlace p={0};
    CHECK(km_layout_place(l,pane,&p));
    CHECK_INT(p.x,x); CHECK_INT(p.y,y); CHECK_INT(p.cols,cols); CHECK_INT(p.rows,rows);
}
static void test_borders(void) {
    /* 0 | 1 over 2 */
    KmLayout *l=km_layout_new(80,24,0); uint32_t pane=99; KmSplit split;
    CHECK(km_layout_split(l,0,1,KM_SPLIT_LEFTRIGHT,-1,0)); CHECK(km_layout_split(l,1,2,KM_SPLIT_TOPBOTTOM,-1,0));
    check_place(l,0,0,0,40,24); check_place(l,1,41,0,39,12); check_place(l,2,41,13,39,11);
    CHECK(km_layout_border_at(l,40,3,&pane,&split)); CHECK_INT(pane,0); CHECK_INT(split,KM_SPLIT_LEFTRIGHT);
    CHECK(km_layout_border_at(l,50,12,&pane,&split)); CHECK_INT(pane,1); CHECK_INT(split,KM_SPLIT_TOPBOTTOM);
    CHECK(!km_layout_border_at(l,10,3,&pane,&split)); CHECK(!km_layout_border_at(l,UINT_MAX,UINT_MAX,&pane,&split));
    KmLayout *copy=km_layout_copy(l);
    CHECK(km_layout_drag(l,40,3,30,3)); check_place(l,0,0,0,30,24); check_place(l,1,31,0,49,12);
    CHECK(km_layout_drag(l,50,12,50,15)); check_place(l,1,31,0,49,15); check_place(l,2,31,16,49,8);
    CHECK(km_layout_drag(l,30,15,35,10)); /* the corner moves both */
    check_place(l,0,0,0,35,24); check_place(l,1,36,0,44,10); check_place(l,2,36,11,44,13);
    CHECK(!km_layout_drag(l,5,5,6,6));
    check_place(copy,0,0,0,40,24); check_place(copy,2,41,13,39,11);
    km_layout_remove(copy,1); check_place(copy,2,41,0,39,24); CHECK_INT(km_layout_count(l),3);
    km_layout_free(copy); km_layout_free(l);
}
static void test_names(void) {
    CHECK_INT(km_layout_find("tiled"),km_layout_find("t"));
    CHECK_INT(km_layout_find("even"),-1); CHECK_INT(km_layout_find("nothing"),-1);
    CHECK_TEXT(km_layout_name(km_layout_find("even-h")),"even-horizontal");
    int index=-1; for(int i=0;i<7;++i) index=km_layout_next(index,1);
    CHECK_TEXT(km_layout_name(index),"tiled"); CHECK_TEXT(km_layout_name(km_layout_next(index,1)),"even-horizontal");
}
static void test_parse(void) {
    static const uint32_t panes[]={7,8}; char *error=NULL;
    KmLayout *l=km_layout_new(80,24,0); CHECK(km_layout_split(l,0,1,KM_SPLIT_TOPBOTTOM,5,0));
    char *text=km_layout_print(l,0,0,NULL,0); km_layout_free(l);
    l=km_layout_parse(text,panes,2,&error); CHECK(l && !error);
    if(l) { check_place(l,7,0,0,80,18); check_place(l,8,0,19,80,5); km_layout_free(l); }
    /* With fewer panes the last places go. With more it fails. */
    l=km_layout_parse(text,panes,1,&error); CHECK(l && !error);
    if(l) { check_place(l,7,0,0,80,24); km_layout_free(l); }
    static const uint32_t three[]={7,8,9};
    CHECK(!km_layout_parse(text,three,3,&error)); CHECK(error);
    km_free(error); km_free(text);
}
int main(int argc, char **argv) {
    if(argc>1) { for(int i=1;i<argc;++i) replay(argv[i]); return test_result(); }
    test_borders(); test_names(); test_parse(); test_hostile();
    replay("data/layout_cases.txt");
    return test_result();
}
