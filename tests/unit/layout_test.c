/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "layout.h"
#include "test.h"

/* The reason the reference gave for the command that runs now. */
static const char *reason;
static bool check_error(bool good, char *error) {
    CHECK(good==!error);
    if(error && !strstr(reason,error)) { CHECK_TEXT(error,reason); }
    km_free(error);
    return good;
}

/* A window as far as layouts need one: what the commands of tmux do around them. */
typedef struct {
    KmLayout *layout;
    unsigned first_cols,first_rows;
    uint32_t next,active,last[256]; size_t last_count;
    uint32_t zoom_back;            /* zoom this again after the command */
    KmLayoutRules rules; KmLayoutTraits traits;
    uint32_t over[64]; size_t over_count; /* panes made with -A */
    int last_layout;
    char options[4][32]; unsigned columns;
} Window;

static uint32_t pane_at(const Window *w, const char *index) {
    uint32_t panes[256]; size_t count=km_layout_order(w->layout,panes,KM_COUNT(panes));
    size_t i=(size_t)atoi(index);
    return i<count?panes[i]:KM_PANE_NONE;
}
static bool is_over(const Window *w, uint32_t pane) {
    for(size_t i=0;i<w->over_count;++i) if(w->over[i]==pane) return true;
    return false;
}
static bool floats(const Window *w, uint32_t pane) {
    KmPlace p; return km_layout_place(w->layout,pane,&p) && p.floating;
}
static bool shown(const Window *w, uint32_t pane) { KmPlace p; return km_layout_place(w->layout,pane,&p); }
static void set_traits(Window *w) {
    uint32_t panes[256]; size_t count=km_layout_order(w->layout,panes,KM_COUNT(panes));
    for(size_t i=0;i<count;++i) {
        KmLayoutTraits t=w->traits; t.over_zoom=is_over(w,panes[i]);
        km_layout_set_traits(w->layout,panes[i],&t);
    }
    km_layout_set_rules(w->layout,&w->rules);
}
static void last_remove(Window *w, uint32_t pane) {
    size_t kept=0;
    for(size_t i=0;i<w->last_count;++i) if(w->last[i]!=pane) w->last[kept++]=w->last[i];
    w->last_count=kept;
}
static void set_active(Window *w, uint32_t pane) {
    if(pane==w->active) return;
    if(km_layout_zoomed(w->layout)!=KM_PANE_NONE && !shown(w,pane)) km_layout_unzoom(w->layout);
    last_remove(w,pane); last_remove(w,w->active);
    memmove(w->last+1,w->last,w->last_count*sizeof(*w->last));
    w->last[0]=w->active; ++w->last_count;
    w->active=pane; km_layout_set_active(w->layout,pane);
}
static bool active_over(const Window *w) {
    return km_layout_zoomed(w->layout)!=KM_PANE_NONE && is_over(w,w->active) && floats(w,w->active);
}
static void push_zoom(Window *w, bool keep) {
    w->zoom_back=keep?km_layout_zoomed(w->layout):KM_PANE_NONE;
    km_layout_unzoom(w->layout);
}
static void zoom(Window *w, uint32_t pane) {
    if(km_layout_count(w->layout)<2) return;
    if(!is_over(w,w->active) || !floats(w,w->active)) set_active(w,pane);
    km_layout_zoom(w->layout,pane);
}
static void pop_zoom(Window *w) {
    if(w->zoom_back==KM_PANE_NONE) return;
    uint32_t pane=w->zoom_back; w->zoom_back=KM_PANE_NONE;
    if(!is_over(w,w->active) || !floats(w,w->active) || pane_at(w,"0")==KM_PANE_NONE) pane=w->active;
    uint32_t panes[256]; size_t count=km_layout_order(w->layout,panes,KM_COUNT(panes)); bool found=false;
    for(size_t i=0;i<count;++i) found|=panes[i]==pane;
    zoom(w,found?pane:w->active);
}
static void lost(Window *w, uint32_t pane) {
    uint32_t panes[256]; size_t count=km_layout_order(w->layout,panes,KM_COUNT(panes)),i=0;
    last_remove(w,pane);
    if(w->active!=pane) return;
    while(i<count && panes[i]!=pane) ++i;
    w->active=w->last_count?w->last[0]:i?panes[i-1]:panes[i+1];
    last_remove(w,w->active);
    km_layout_set_active(w->layout,w->active);
}
static int number(const char *s) { return !strcmp(s,"-")?KM_UNSET:atoi(s); }
static bool has(const char *flags, char c) { return strchr(flags,c); }

static bool place_request(Window *w, uint32_t pane, char **a, KmPlace *place) {
    KmFloatRequest r={.cols=number(a[0]),.rows=number(a[1]),.x=number(a[2]),.y=number(a[3])};
    char *error=NULL; bool good=km_layout_choose_place(w->layout,pane,w->traits.borderless,&r,place,&error);
    return check_error(good,error);
}
static bool do_split(Window *w, uint32_t pane, char **a) {
    KmSplit split=*a[0]=='h'?KM_SPLIT_LEFTRIGHT:KM_SPLIT_TOPBOTTOM;
    unsigned flags=(has(a[2],'b')?KM_SPLIT_BEFORE:0)|(has(a[2],'f')?KM_SPLIT_FULL_SIZE:0);
    int size=!strcmp(a[1],"-")?-1:atoi(a[1]);
    bool restore=active_over(w) && shown(w,pane),good;
    if(!restore) km_layout_unzoom(w->layout);
    bool floating=floats(w,pane);
    KmLayout *before=km_layout_copy(w->layout);
    if(floating) {
        good=km_layout_split_floating(w->layout,pane,w->next,split,flags,w->traits.borderless,KM_PANE_NONE);
        /* tmux looks for space before it ends the zoom. */
        if(good) { km_layout_free(w->layout); w->layout=before; before=NULL; }
    }
    if(!floating || good) push_zoom(w,restore);
    if(floating) {
        if(good) good=km_layout_split_floating(w->layout,pane,w->next,split,flags,w->traits.borderless,KM_PANE_NONE);
        else { km_layout_free(w->layout); w->layout=before; before=NULL; }
    } else good=km_layout_split(w->layout,pane,w->next,split,size,flags);
    km_layout_free(before);
    if(good) {
        set_traits(w);
        if(!has(a[2],'d')) set_active(w,w->next);
        ++w->next;
    }
    if(good || restore) pop_zoom(w);
    return good;
}
static bool do_float(Window *w, uint32_t pane, char **a) {
    KmPlace place;
    if(!place_request(w,KM_PANE_NONE,a,&place)) return false;
    push_zoom(w,has(a[4],'A') || active_over(w));
    place.pane=w->next++;
    CHECK(km_layout_add_floating(w->layout,pane,&place,has(a[4],'b')?KM_SPLIT_BEFORE:0,KM_PANE_NONE));
    if(has(a[4],'A')) w->over[w->over_count++]=place.pane;
    set_traits(w);
    if(!has(a[4],'d')) set_active(w,place.pane);
    pop_zoom(w);
    return true;
}
static bool do_apply(Window *w, const char *text, const char *expected) {
    KmLayoutFocus focus; char *error=NULL;
    bool good=km_layout_apply(w->layout,text,0,&focus,&error);
    CHECK(good==!error);
    if(error) {
        /* The reference puts the layout after the reason. */
        char *full=km_printf("fail %s: %s",error,text),*name=strstr(full,"window @0 "),*id;
        if(name && (id=strstr(expected,"window @"))) {
            char *numbered=km_printf("fail window @%d has%s",atoi(id+8),strstr(full," has")+4);
            km_free(full); full=numbered;
        }
        CHECK_TEXT(full,expected);
        km_free(full); km_free(error);
        return false;
    }
    if(focus.focus) {
        if(focus.active!=KM_PANE_NONE) set_active(w,focus.active);
        memcpy(w->last,focus.last,focus.last_count*sizeof(*w->last)); w->last_count=focus.last_count;
    }
    km_free(focus.last);
    return true;
}
static bool do_option(Window *w, const char *name, const char *value) {
    static const char *const sizes[]={"main-pane-width","main-pane-height","other-pane-width","other-pane-height"};
    for(size_t i=0;i<4;++i) if(!strcmp(name,sizes[i])) snprintf(w->options[i],sizeof(w->options[i]),"%s",value);
    if(!strcmp(name,"tiled-layout-max-columns")) w->columns=(unsigned)atoi(value);
    if(!strcmp(name,"pane-border-status")) w->rules.border_status=
        *value=='t'?KM_BORDER_STATUS_TOP:*value=='b'?KM_BORDER_STATUS_BOTTOM:KM_BORDER_STATUS_OFF;
    if(!strcmp(name,"pane-scrollbars")) w->rules.bars=!strcmp(value,"on");
    if(!strcmp(name,"pane-scrollbars-position")) w->rules.bars_left=!strcmp(value,"left");
    if(!strcmp(name,"pane-scrollbars-style")) { unsigned width,pad; sscanf(value,"width=%u,pad=%u",&width,&pad); w->traits.bar=width+pad; }
    if(!strcmp(name,"pane-border-lines")) w->traits.borderless=!strcmp(value,"none");
    set_traits(w);
    return true;
}
static bool do_layout(Window *w, int index) {
    KmLayoutSizes sizes={w->options[0],w->options[1],w->options[2],w->options[3],w->columns};
    km_layout_unzoom(w->layout);
    w->last_layout=index; km_layout_arrange(w->layout,index,&sizes);
    return true;
}
static bool resize_to(Window *w, uint32_t pane, KmSplit split, int size) {
    KmPlace places[256]; unsigned cols,rows; size_t count;
    km_layout_size(w->layout,&cols,&rows);
    if(!floats(w,pane)) km_layout_unzoom(w->layout);
    count=km_layout_places(w->layout,w->rules.border_status,places,KM_COUNT(places));
    for(size_t i=0;i<count && split==KM_SPLIT_TOPBOTTOM;++i) {
        if(places[i].pane!=pane) continue;
        if(w->rules.border_status==KM_BORDER_STATUS_TOP && places[i].y==1) ++size;
        if(w->rules.border_status==KM_BORDER_STATUS_BOTTOM && places[i].y+(int)places[i].rows==(int)rows-1) ++size;
    }
    if(!floats(w,pane)) { km_layout_resize_pane_to(w->layout,pane,split,(unsigned)size); return true; }
    char *error=NULL; bool good=km_layout_resize_floating_to(w->layout,pane,split,(unsigned)size,&error);
    return check_error(good,error);
}
static bool resize_by(Window *w, uint32_t pane, char way, int change) {
    KmSplit split=way=='L' || way=='R'?KM_SPLIT_LEFTRIGHT:KM_SPLIT_TOPBOTTOM;
    bool back=way=='L' || way=='U';
    if(!floats(w,pane)) km_layout_unzoom(w->layout);
    if(!floats(w,pane)) { km_layout_resize_pane(w->layout,pane,split,back?-change:change,true); return true; }
    char *error=NULL; bool good=km_layout_resize_floating(w->layout,pane,split,change,back,&error);
    return check_error(good,error);
}
static bool do_swap(Window *w, uint32_t from, uint32_t to, bool stay) {
    push_zoom(w,false);
    if(from==to) return true;
    CHECK(km_layout_swap(w->layout,from,to));
    set_traits(w);
    if(!stay) { set_active(w,to); return true; }
    if(w->active==from) set_active(w,to);
    if(w->active==to) set_active(w,from);
    return true;
}
static bool do_rotate(Window *w, bool down) {
    push_zoom(w,false);
    km_layout_rotate(w->layout,down);
    uint32_t panes[256]; size_t count=km_layout_order(w->layout,panes,KM_COUNT(panes)),i=0;
    while(panes[i]!=w->active) ++i;
    set_active(w,panes[down?(i+count-1)%count:(i+1)%count]);
    return true;
}
/* move-pane with new coordinates or a direction. */
static bool do_move(Window *w, uint32_t pane, char **a, bool nudge) {
    KmPlace p; unsigned cols,rows; km_layout_size(w->layout,&cols,&rows);
    if(!floats(w,pane)) return false;
    km_layout_place(w->layout,pane,&p);
    if(nudge) {
        int n=atoi(a[1]);
        switch(*a[0]) { case 'U': p.y-=n; break; case 'D': p.y+=n; break; case 'L': p.x-=n; break; default: p.x+=n; }
    } else {
        int x=atoi(a[0]),y=atoi(a[1]),border=w->traits.borderless?0:1;
        if(x<-(int)cols || x>(int)cols || y<-(int)rows || y>(int)rows) return false;
        p.x=x+border; p.y=y+border;
    }
    return km_layout_move_floating(w->layout,pane,p.x,p.y,p.cols,p.rows);
}
/* The commands that work on two windows. The other one has two panes and ends with the command. */
static bool do_across(Window *w, uint32_t pane, bool join, char **a) {
    uint32_t from=w->next; bool good=true;
    Window other={.next=from+1,.active=from,.zoom_back=KM_PANE_NONE};
    other.layout=km_layout_new(w->first_cols,w->first_rows,from);
    km_layout_set_active(other.layout,from);
    if(km_layout_split(other.layout,from,from+1,KM_SPLIT_LEFTRIGHT,-1,0)) ++other.next;
    w->next=other.next;
    if(join && pane!=KM_PANE_NONE) {
        good=km_layout_join(w->layout,pane,other.layout,from,*a[0]=='h'?KM_SPLIT_LEFTRIGHT:KM_SPLIT_TOPBOTTOM,
            !strcmp(a[1],"-")?-1:atoi(a[1]),(has(a[2],'b')?KM_SPLIT_BEFORE:0)|(has(a[2],'f')?KM_SPLIT_FULL_SIZE:0));
        if(good) {
            other.active=from+1; km_layout_set_active(other.layout,from+1);
            if(!has(a[2],'d')) set_active(w,from);
        }
    } else if(pane!=KM_PANE_NONE) {
        push_zoom(w,false);
        CHECK(km_layout_swap_between(other.layout,from,w->layout,pane));
        /* The moved panes are still the active ones when tmux looks, and go from the lists after. */
        if(!has(a[0],'d') || other.active==from) other.active=pane;
        if(!has(a[0],'d') || w->active==pane) set_active(w,from);
        last_remove(w,pane); km_layout_set_active(other.layout,other.active);
    } else good=false;
    set_traits(w);
    const char *expected=strchr(reason,'{');
    if(!km_layout_count(other.layout)) CHECK(!expected);
    else {
        char *text=km_layout_print(other.layout,0,0,NULL,0);
        CHECK_TEXT(text,expected?expected:"");
        km_free(text);
    }
    km_layout_free(other.layout);
    return good;
}
static void check_old(const Window *w) {
    char *all=km_layout_print(w->layout,KM_LAYOUT_OLD,0,w->last,w->last_count);
    char *visible=km_layout_print(w->layout,KM_LAYOUT_OLD|KM_LAYOUT_VISIBLE,0,w->last,w->last_count);
    char *text=km_printf("ok %s %s",all,visible);
    CHECK_TEXT(text,reason);
    km_free(all); km_free(visible); km_free(text);
}
static bool run(Window *w, char *line, const char *expected) {
    char *text=strchr(line,' '),*a[8]={0}; size_t count=0;
    text=text?text+1:line+strlen(line);
    if(!strncmp(line,"apply ",6)) return do_apply(w,text,expected);
    char *words=km_strdup(text),*rest=words,*word; bool good=true;
    while(count<8 && (word=strsep(&rest," "))) a[count++]=word;
    char name[16]; snprintf(name,sizeof(name),"%.*s",(int)strcspn(line," "),line);
#define IS(s) (!strcmp(name,s))
    if(IS("resize")) km_layout_resize(w->layout,(unsigned)atoi(a[0]),(unsigned)atoi(a[1]));
    else if(IS("layout")) do_layout(w,km_layout_find(a[0]));
    else if(IS("next") || IS("prev")) do_layout(w,km_layout_next(w->last_layout,IS("next")?1:-1));
    else if(IS("rotate")) do_rotate(w,*a[0]=='D');
    else if(IS("option")) do_option(w,a[0],a[1]);
    else if(IS("print")) check_old(w);
    else if(IS("bring") || IS("trade")) good=do_across(w,pane_at(w,a[0]),IS("bring"),a+1);
    else {
        uint32_t pane=pane_at(w,a[0]),other=IS("join") || IS("swap")?pane_at(w,a[1]):0;
        if(pane==KM_PANE_NONE || other==KM_PANE_NONE) good=false;
        else if(IS("split")) good=do_split(w,pane,a+1);
        else if(IS("float")) good=do_float(w,pane,a+1);
        else if(IS("break")) {
            KmPlace p;
            good=!floats(w,pane) && km_layout_zoomed(w->layout)==KM_PANE_NONE && place_request(w,pane,a+1,&p);
            if(good) {
                km_layout_float(w->layout,pane,p.x,p.y,p.cols,p.rows);
                if(!has(a[5],'d')) set_active(w,pane);
            }
        } else if(IS("tile")) {
            km_layout_unzoom(w->layout);
            good=km_layout_tile(w->layout,pane);
            if(good && !has(a[1],'d')) set_active(w,pane);
        } else if(IS("join")) {
            if(pane==other) { km_layout_unzoom(w->layout); good=km_layout_tile(w->layout,pane); }
            else good=km_layout_join(w->layout,other,w->layout,pane,*a[2]=='h'?KM_SPLIT_LEFTRIGHT:KM_SPLIT_TOPBOTTOM,
                !strcmp(a[3],"-")?-1:atoi(a[3]),(has(a[4],'b')?KM_SPLIT_BEFORE:0)|(has(a[4],'f')?KM_SPLIT_FULL_SIZE:0));
            if(good && !has(a[4],'d')) set_active(w,pane);
        } else if(IS("swap")) good=do_swap(w,pane,other,has(a[2],'d'));
        else if(IS("kill")) {
            push_zoom(w,is_over(w,pane));
            lost(w,pane); km_layout_remove(w->layout,pane);
            pop_zoom(w);
        } else if(IS("select")) {
            if(!shown(w,pane)) push_zoom(w,false);
            if(pane!=w->active) { km_layout_raise(w->layout,pane); set_active(w,pane); }
        } else if(IS("zoom")) { if(!km_layout_unzoom(w->layout)) zoom(w,pane); }
        else if(IS("spread")) { km_layout_unzoom(w->layout); km_layout_spread(w->layout,pane); }
        else if(IS("size")) good=resize_by(w,pane,*a[1],atoi(a[2]));
        else if(IS("sizex")) good=resize_to(w,pane,KM_SPLIT_LEFTRIGHT,atoi(a[1]));
        else if(IS("sizey")) good=resize_to(w,pane,KM_SPLIT_TOPBOTTOM,atoi(a[1]));
        else if(IS("put")) good=km_layout_put(w->layout,pane,a[1]);
        else if(IS("depth")) { good=floats(w,pane); km_layout_set_depth(w->layout,pane,(unsigned)atoi(a[1])); }
        else if(IS("move") || IS("nudge")) good=do_move(w,pane,a+1,IS("nudge"));
        else CHECK(!"known command");
    }
    km_free(words);
    return good;
}
/* The same line as tests/reference/layout_cases.py prints: layout, visible layout, size, places. */
static char *describe(const Window *w, const char *expected) {
    KmBuf out={0}; const KmLayout *l=w->layout; unsigned cols,rows; km_layout_size(l,&cols,&rows);
    char *all=km_layout_print(l,0,0,w->last,w->last_count),*visible=km_layout_print(l,KM_LAYOUT_VISIBLE,0,w->last,w->last_count);
    bool zoomed=km_layout_zoomed(l)!=KM_PANE_NONE;
    if(!zoomed) CHECK_TEXT(visible,all);
    km_buf_printf(&out,"%s %s %ux%u",all,zoomed?visible:"-",cols,rows);
    km_free(all); km_free(visible);
    KmPlace places[256]; uint32_t panes[256];
    size_t count=km_layout_places(l,w->rules.border_status,places,KM_COUNT(places)),n=km_layout_order(l,panes,KM_COUNT(panes));
    const char *place=strrchr(expected,'}');
    for(size_t i=0;i<n;++i) {
        const KmPlace *p=NULL; char mark[32]; snprintf(mark,sizeof(mark)," %zu:",i);
        for(size_t j=0;j<count;++j) if(places[j].pane==panes[i]) p=&places[j];
        if(p) { km_buf_printf(&out,"%s%d.%d.%u.%u",mark,p->x,p->y,p->cols,p->rows); continue; }
        /* A hidden pane keeps its old place in tmux. */
        const char *old=place?strstr(place,mark):NULL;
        if(old) km_buf_add(&out,old,1+strcspn(old+1," "));
    }
    return km_buf_take(&out);
}
static char *next_line(FILE *f, char **line, size_t *size) {
    ssize_t n=getline(line,size,f);
    if(n<=0) return NULL;
    while(n && ((*line)[n-1]=='\n' || (*line)[n-1]==' ')) (*line)[--n]=0;
    return *line;
}
static void replay(const char *path) {
    FILE *f=fopen(path,"r"); CHECK(f);
    if(!f) return;
    char *op=NULL,*status=NULL,*state=NULL; size_t sizes[3]={0}; Window w={0}; unsigned long line=0; int skipped=0,bad=0;
    while(bad<10 && next_line(f,&op,&sizes[0])) {
        ++line;
        if(!strncmp(op,"> new ",6)) {
            unsigned cols,rows; sscanf(op+6,"%u %u",&cols,&rows);
            km_layout_free(w.layout);
            w=(Window){.layout=km_layout_new(cols,rows,0),.first_cols=cols,.first_rows=rows,.next=1,.zoom_back=KM_PANE_NONE,.traits={.bar=1},.last_layout=-1,
                       .options={"80","24","0","0"}};
            set_traits(&w); skipped=0;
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
