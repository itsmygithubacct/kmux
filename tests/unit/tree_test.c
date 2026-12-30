/* SPDX-License-Identifier: MIT */
#include "colour.h"
#include "test.h"
#include "tree.h"
#include "tree_cases.h"
#include "tty.h"
#include "variables.h"

/* The list of all choose modes, with things to choose that need no server. */
typedef struct { KmTree *tree; bool without_two; unsigned items,freed,tagged; } Data;
static void add(Data *d, KmTreeItem *parent, uint64_t tag, const char *name, const char *text, KmTreeItem **out) {
    int *item=km_alloc(sizeof(*item)); *item=(int)tag; ++d->items;
    KmTreeItem *made=km_tree_add(d->tree,parent,item,tag,name,text,!parent); if(parent) km_tree_item_align(made,1);
    if(out) *out=made;
}
static void build(void *data, const KmSort *sort, uint64_t *current, const char *filter) {
    Data *d=data; KmTreeItem *session,*window; (void)sort;
    if(*current==UINT64_MAX) *current=2; /* the current window, at the start */
    if(filter && !strcmp(filter,"0")) return;
    add(d,NULL,1,"one","S2",&session);
    add(d,session,2,"0","Wfirst",&window); add(d,window,3,"0","P0",NULL);
    add(d,session,4,"1","Wsecond",&window); add(d,window,5,"0","P0",NULL); add(d,window,6,"1","P1",NULL);
    if(d->without_two) return;
    add(d,NULL,7,"two","S1",&session); add(d,session,8,"0","Wthird",&window); add(d,window,9,"0","P0",NULL);
}
static Data *counted;
static void free_item(void *item) { ++counted->freed; km_free(item); }
static void draw(void *data, void *item, KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows) {
    (void)data; CHECK(item && cols && rows && x+cols<=s->cols && y+rows<=s->rows);
}
/* As in choose-tree: windows by their name, sessions by theirs. */
static bool search(void *data, void *item, const char *text, bool ignore_case) {
    static const char *const names[]={"","one","first","cat","second","cat","cat","two","third","cat"}; (void)data; (void)ignore_case;
    return strstr(names[*(int *)item],text)!=NULL;
}
static bool act(void *data, KmClient *c, KmKey key, const KmMouse *m, unsigned x, bool finished) { (void)data; (void)c; (void)key; (void)m; (void)x; return finished; }
static const KmSortOrder orders[]={KM_SORT_INDEX,KM_SORT_NAME,KM_SORT_NONE};
static const char *const help[]={"line",NULL};
static const KmTreeKind kind={.build=build,.free_item=free_item,.draw=draw,.search=search,.act=act,.orders=orders,.help=help,.item_word="item"};
static bool open(KmPane *p, KmItem *item, const KmScope *target, KmArgs *args) {
    Data *d=counted; (void)item; (void)target; d->tree=km_tree_new(p,&kind,d,args); km_tree_view_name(d->tree,"preview"); km_tree_start(d->tree,args); return true;
}
static const KmMode mode={.name="test-mode",.open=open,.close=km_tree_close,.resize=km_tree_resize,.key=km_tree_key,.update=km_tree_update};

static KmWindow window; static KmPane pane;
static void setup(unsigned cols, unsigned rows) {
    window=(KmWindow){.options=km_options_new(km_server.window_options),.cols=cols,.rows=rows};
    pane=(KmPane){.window=&window,.options=km_options_new(window.options),.screen=km_screen_new(cols,rows,0),.cols=cols,.rows=rows};
    km_list_add(&window.panes,&pane); window.active=&pane;
}
static void teardown(void) {
    if(pane.mode) { mode.close(&pane); km_screen_free(pane.mode_screen); }
    km_screen_free(pane.screen); km_options_free(pane.options); km_options_free(window.options); km_list_free(&window.panes);
}
static void start(Data *d, const char *flag) {
    static const KmArgSpec spec={"N",0,0,NULL}; KmArg words[]={{.string=km_strdup("choose-tree")},{.string=km_strdup(flag?flag:"")}}; char *error=NULL;
    KmArgs *args=km_args_parse(&spec,words,flag?2:1,&error); CHECK(args!=NULL); if(!flag) km_free(words[1].string);
    counted=d; pane.mode=&mode; open(&pane,NULL,&(KmScope){0},args); km_args_free(args);
}
static void line_text(const KmScreen *s, unsigned y, KmBuf *out) {
    km_buf_clear(out);
    for(unsigned x=0;x<s->cols;++x) {
        KmCell c; km_grid_get(s->grid,x,km_grid_history(s->grid)+y,&c); if(c.flags&KM_CELL_PADDING) continue;
        const char *drawn=c.attr&KM_ATTR_CHARSET && c.size==1?km_acs_utf8((uint8_t)c.text[0]):NULL;
        if(drawn) km_buf_add_string(out,drawn); else km_buf_add(out,c.text,c.size);
    }
    while(km_buf_length(out) && km_buf_data(out)[km_buf_length(out)-1]==' ') --out->end;
}
static unsigned current_row(const KmScreen *s, int32_t bg) {
    for(unsigned y=0;y<s->rows;++y) { KmCell c; km_grid_get(s->grid,0,km_grid_history(s->grid)+y,&c); if(c.bg==bg) return y+1; }
    return 0;
}
static void press(const char *name) {
    mode.key(&pane,NULL,km_key_parse(name)&~KM_KEY_FLAGS,NULL);
}

static void test_steps(void) {
    Data d={0}; KmBuf text={0}; char *error=NULL; setup(34,10);
    CHECK(km_options_set(window.options,"tree-mode-selection-style","bg=colour200",false,&error)); start(&d,"-N");
    for(size_t i=0;i<KM_COUNT(tree_steps);++i) {
        if(i) press(tree_steps[i].key);
        int before=test_failures; CHECK_INT(current_row(pane.mode_screen,km_colour_parse("colour200")),tree_steps[i].row);
        for(unsigned y=0;y<10;++y) {
            if(!strncmp(tree_steps[i].lines[y],"│",strlen("│")) && y>2) continue; /* what the preview shows is up to the mode */
            line_text(pane.mode_screen,y,&text); CHECK_TEXT(km_buf_string(&text),tree_steps[i].lines[y]);
        }
        if(test_failures!=before) fprintf(stderr,"  in step %zu, key %s\n",i,tree_steps[i].key);
    }
    km_buf_free(&text); teardown(); CHECK_INT(d.items,d.freed);
}

/* Things go away while their line is the current one. */
static void test_gone(void) {
    Data d={0}; setup(34,10); start(&d,"-N");
    press("End"); CHECK(km_tree_current_tag(d.tree)==8); press("t"); CHECK_INT(km_tree_tagged(d.tree),1);
    d.without_two=true; mode.update(&pane); CHECK(km_tree_current_tag(d.tree)==4); CHECK_INT(km_tree_tagged(d.tree),0);
    CHECK(km_tree_go(d.tree,1)); CHECK(!km_tree_go(d.tree,99)); CHECK(km_tree_current_tag(d.tree)==1);
    uint32_t id=km_tree_id(d.tree); CHECK(km_tree_find(id)==d.tree); teardown(); CHECK(km_tree_find(id)==NULL); CHECK_INT(d.items,d.freed);
}
/* No size and no keys may write outside or leave the list in a wrong state. */
static void test_random(void) {
    static const char *const keys[]={"Up","Down","Left","Right","Home","End","PPage","NPage","t","T","C-t","O","r","v","M-+","M--","F1","n","N","x","f","C-s","Enter","1","C-u","Escape_"};
    Data d={0}; setup(34,10); start(&d,NULL); srand(5);
    for(unsigned i=0;i<20000;++i) {
        const char *key=keys[(size_t)rand()%KM_COUNT(keys)];
        if(strcmp(key,"Escape_")) press(key);
        else mode.resize(&pane,1+(unsigned)rand()%70,1+(unsigned)rand()%40);
        if(rand()%50==0) { d.without_two=!d.without_two; mode.update(&pane); }
        if(!pane.mode) { test_failures++; break; }
    }
    teardown(); CHECK_INT(d.items,d.freed);
}
static void test_text(void) {
    srand(7);
    for(unsigned i=0;i<20000;++i) {
        KmScreen *s=km_screen_new(1+(unsigned)rand()%30,1+(unsigned)rand()%12,0); char text[64]; size_t n=(size_t)rand()%sizeof(text);
        for(size_t k=0;k<n;++k) { static const char *const some="ab  \n\t\xe6\xbc\xa2\xc3\xa4\xff\x01"; text[k]=some[(size_t)rand()%strlen(some)]; }
        text[n?n-1:0]=0;
        unsigned x=(unsigned)rand()%s->cols,y=(unsigned)rand()%s->rows,cols=(unsigned)rand()%(s->cols-x+1),rows=(unsigned)rand()%(s->rows-y+1);
        km_screen_move(s,(int)x,(int)y); km_tree_text(s,x,cols,rows,rand()%2,NULL,text); km_tree_box(s,x,y,cols,rows,NULL); km_tree_waiting(s,rand()%2?-1:1234567);
        for(unsigned row=0;row<s->rows;++row) for(unsigned col=0;col<x;++col) {
            KmCell c; km_grid_get(s->grid,col,km_grid_history(s->grid)+row,&c); if(s->cols<18) CHECK(c.size==0 || c.text[0]==' ');
        }
        km_screen_free(s);
    }
}
int main(void) {
    km_server.options=km_options_new(NULL); km_options_defaults(km_server.options,KM_SCOPE_SERVER);
    km_server.session_options=km_options_new(NULL); km_options_defaults(km_server.session_options,KM_SCOPE_SESSION);
    km_server.window_options=km_options_new(NULL); km_options_defaults(km_server.window_options,KM_SCOPE_WINDOW);
    km_variables_init();
    test_steps(); test_gone(); test_random(); test_text();
    km_options_free(km_server.options); km_options_free(km_server.session_options); km_options_free(km_server.window_options);
    return test_result();
}
