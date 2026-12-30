/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "menu.h"
#include "options.h"
#include "test.h"
#include <locale.h>
#include <string.h>

/* A window and a client without a server around them. */
static KmWindow window; static KmSession session; static KmWinlink place; static KmClient client;
static int chosen_choice,calls; static KmKey chosen_key;
static void chosen(void *data, KmClient *c, int choice, KmKey key) { (void)data; CHECK((c==NULL)==(choice<0)); ++calls; chosen_choice=choice; chosen_key=key; }

static KmMenu *menu_of(const char *const *names) {
    KmMenu *m=km_menu_new("title"); const KmScope scope=km_scope(&client,NULL,NULL,NULL);
    for(;*names;names+=2) km_menu_add(m,NULL,&scope,names[0],*names[1]?km_key_parse(names[1]):KM_KEY_NONE,NULL);
    return m;
}
static void show(KmMenu *m, unsigned flags, int choice, unsigned x, unsigned y) {
    const KmMenuStart start={.window=&window,.flags=flags,.choice=choice,.x=x,.y=y,.lines=KM_BOX_SIMPLE,.chosen=chosen}; calls=0; chosen_choice=-2;
    km_menu_open(m,&client,&start);
}
static void press(const char *keys) {
    char *copy=km_strdup(keys),*rest=copy; for(char *key;(key=strsep(&rest," "));) CHECK(km_menu_key(&client,km_key_parse(key),NULL));
    km_free(copy);
}
static void mouse(unsigned button, unsigned x, unsigned y, bool release) {
    const KmMouse m={.valid=true,.sgr=true,.button=button,.x=x,.y=y,.release=release,.status_at=-1}; km_menu_key(&client,KM_KEY_MOUSE,&m);
}
static const char *row(unsigned y) {
    static char *text; KmSceneScreen s=km_menu_draw(&window); KmCell last=KM_CELL_DEFAULT; km_free(text);
    text=km_grid_text(s.screen->grid,NULL,0,y,s.screen->cols,0,&last); return text;
}
/* Two lines, one that cannot be chosen, a line between, two more. */
static const char *const names[]={"First","f","Second","C-b","","","-Not this","n","Fourth","Enter","Last","",NULL};

static void test_look(void) {
    KmMenu *m=menu_of(names); CHECK_INT(km_menu_count(m),6); CHECK_INT(km_menu_rows(m),8); CHECK_INT(km_menu_cols(m),18);
    show(m,KM_MENU_NO_MOUSE,0,100,100); CHECK_INT(window.menu_x,22); CHECK_INT(window.menu_y,2); /* it is moved to fit */
    CHECK_TEXT(row(0),"+-title----------+"); CHECK_TEXT(row(1),"| First      (f) |"); CHECK_TEXT(row(2),"| Second   (C-b) |"); CHECK_TEXT(row(3),"+----------------+");
    CHECK_TEXT(row(4),"| Not this       |"); CHECK_TEXT(row(7),"+----------------+"); km_menu_close(&window); CHECK_INT(calls,1); CHECK_INT(chosen_choice,-1);
    /* As wide as the client allows: 40 less the border. The end of the name is what stays, as in tmux. */
    static const char *const wide[]={"0123456789012345678901234567890123456789","F12",NULL}; m=menu_of(wide); CHECK_INT(km_menu_cols(m),40); show(m,0,0,0,0);
    CHECK_TEXT(row(1),"| 12345678901234567890123456789> (F12) |"); km_menu_close(&window);
    m=km_menu_new(""); const KmScope scope=km_scope(&client,NULL,NULL,NULL); km_menu_add(m,NULL,&scope,"",KM_KEY_NONE,NULL); km_menu_add(m,NULL,&scope,"#{?0,x,}",'a',NULL);
    CHECK_INT(km_menu_count(m),0); km_menu_free(m);
}
static void check_keys(const char *keys, int choice, const char *key) {
    show(menu_of(names),KM_MENU_NO_MOUSE,0,0,0); press(keys); CHECK_INT(chosen_choice,choice); CHECK_INT(calls,1); CHECK(chosen_key==(choice<0?KM_KEY_NONE:*key?km_key_parse(key):KM_KEY_NONE));
    CHECK(!window.menu); km_menu_close(&window);
}
static void test_keys(void) {
    check_keys("f",0,"f"); check_keys("C-b",1,"C-b"); check_keys("Down C-b",1,"C-b"); check_keys("Down Down j Enter",4,"Enter"); check_keys("Escape",-1,""); check_keys("q",-1,""); check_keys("C-c",-1,"");
    check_keys("x n Tab q",-1,""); check_keys("Up q",-1,"");
    show(menu_of(names),KM_MENU_NO_MOUSE,99,0,0); CHECK_INT(km_menu_draw(&window).screen->cy,6); press("Down"); CHECK_INT(km_menu_draw(&window).screen->cy,1); press("Up"); CHECK_INT(km_menu_draw(&window).screen->cy,6); km_menu_close(&window);
    show(menu_of(names),KM_MENU_NO_MOUSE,2,0,0); CHECK_INT(km_menu_draw(&window).screen->cy,5); km_menu_close(&window); /* the next that can be chosen */
    show(menu_of(names),KM_MENU_NO_MOUSE|KM_MENU_TAB,5,0,0); press("Tab"); CHECK_INT(chosen_choice,-1); CHECK(!km_menu_key(&client,'x',NULL));
}
static void test_mouse(void) {
    show(menu_of(names),0,0,0,0); mouse(34,3,1,false); CHECK_INT(km_menu_draw(&window).screen->cy,1); mouse(34,3,2,false); mouse(2,3,2,true); CHECK_INT(chosen_choice,1);
    show(menu_of(names),0,0,0,0); mouse(2,30,5,true); CHECK_INT(chosen_choice,-1); /* let go outside */
    show(menu_of(names),0,0,0,0); mouse(35,3,1,false); CHECK(window.menu!=NULL); mouse(34,3,4,false); mouse(2,3,4,true); CHECK_INT(chosen_choice,-1); /* not one that cannot be chosen */
    show(menu_of(names),KM_MENU_STAY_OPEN,0,0,0); mouse(2,30,5,true); CHECK(window.menu!=NULL); mouse(35,3,1,false); mouse(0,3,1,false); CHECK_INT(chosen_choice,0);
    show(menu_of(names),0,0,0,0); mouse(34,3,1,false); mouse(2,3,2,true); CHECK_INT(chosen_choice,0); /* movement chooses, not the place where it is let go */
    show(menu_of(names),KM_MENU_NO_MOUSE,0,0,0); mouse(0,3,2,false); CHECK(window.menu!=NULL); mouse(2,3,2,false); CHECK(!window.menu);
}
static uint32_t seed=4711;
static uint32_t number(uint32_t below) { seed=seed*1103515245u+12345u; return (seed>>8)%below; }
static void test_random(void) {
    static const char *const keys[]={"Up","Down","Home","End","PPage","NPage","Tab","BTab","BSpace","j","k","g","G","C-f","x","Enter"};
    static const char *const texts[]={"","-","-off","a","#[fg=red]red","\xe6\xbc\xa2\xe5\xad\x97","\xff\xfe","#[align=right]r","name with words","-#[bold]x"};
    for(unsigned round=0;round<3000;++round) {
        const char *list[42]={0}; unsigned n=number(20); for(unsigned i=0;i<n;++i) { list[2*i]=texts[number(KM_COUNT(texts))]; list[2*i+1]=number(3)?"":"z"; }
        window.cols=1+number(60); window.rows=1+number(25); client.cols=1+number(60); client.view_x=number(20); client.view_y=number(20);
        KmMenu *m=menu_of(list); if(!km_menu_count(m)) { km_menu_free(m); continue; }
        show(m,number(8),(int)number(25)-2,number(100),number(100));
        for(unsigned i=0;i<40 && window.menu;++i) {
            if(number(4)) press(keys[number(KM_COUNT(keys))]); else mouse(number(128),number(70),number(30),number(2));
            if(!window.menu) break;
            if(!number(5)) { window.cols=1+number(60); window.rows=1+number(25); km_menu_fit(&window); }
            const KmSceneScreen s=km_menu_draw(&window); CHECK(s.x>=0 && s.y>=0 && s.screen->cy<s.screen->rows);
        }
        km_menu_close(&window); CHECK_INT(calls,1);
    }
}
int main(void) {
    setlocale(LC_CTYPE,"C.UTF-8");
    km_server.options=km_options_new(NULL); km_options_defaults(km_server.options,KM_SCOPE_SERVER);
    km_server.session_options=km_options_new(NULL); km_options_defaults(km_server.session_options,KM_SCOPE_SESSION);
    km_server.window_options=km_options_new(NULL); km_options_defaults(km_server.window_options,KM_SCOPE_WINDOW);
    window.references=1; window.options=km_options_new(km_server.window_options); window.cols=40; window.rows=10;
    session.options=km_options_new(km_server.session_options); session.references=1; session.current=&place; place.window=&window; place.session=&session; client.session=&session; client.cols=40; client.rows=10;
    test_look(); test_keys(); test_mouse(); test_random();
    km_options_free(window.options); km_options_free(session.options); return test_result();
}
