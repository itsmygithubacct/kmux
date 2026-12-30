/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "graphics.h"
#include "compose.h"
#include "layout_window.h"
#include "utf8.h"

enum { COLS=60, ROWS=20 }; /* of the client in the reference */

/* tty.h's side makes frames in the program. Here one is enough that never changes its size. */
static KmFrame frame_make(unsigned cols, unsigned rows) { KmFrame f={0}; km_frame_resize(&f,cols,rows); return f; }
static void frame_drop(KmFrame *f) { KmFrame *own=km_alloc(sizeof(*own)); *own=*f; km_frame_free(own); }

static int32_t parse_colour(const char *name) { return km_colour_parse(name); }
/* Styles in the tables: words with commas, "default" for none. */
static KmCell parse_style(const char *text, unsigned *dim) {
    KmCell c=KM_CELL_DEFAULT; char *copy=km_strdup(text),*rest=copy,*word; unsigned none; if(!dim) dim=&none;
    *dim=0;
    while((word=strsep(&rest,","))) {
        if(!strncmp(word,"fg=",3)) c.fg=parse_colour(word+3);
        else if(!strncmp(word,"bg=",3)) c.bg=parse_colour(word+3);
        else if(!strncmp(word,"dim=",4)) *dim=(unsigned)atoi(word+4);
        else if(!strcmp(word,"bold")) c.attr|=KM_ATTR_BRIGHT;
        else if(!strcmp(word,"reverse")) c.attr|=KM_ATTR_REVERSE;
    }
    km_free(copy);
    return c;
}

/* How a window looks, from the options in the table. */
typedef struct {
    Window window;
    char style[64],active_style[64],border[64],active_border[64],fill[80];
    KmLines lines; KmIndicators indicators; KmBorderStatus status,floating_status;
    bool line,line_top,bars,bars_left; unsigned bar_width,bar_pad; KmCell bar;
    uint32_t marked;
} Look;
static size_t choice(const char *value, const char *const *names) { size_t i=0; while(names[i] && strcmp(names[i],value)) ++i; return i; }
static void look_option(Look *l, const char *name, const char *value) {
    static const char *const lines[]={"single","double","heavy","simple","number","spaces","none",NULL},*const indicators[]={"off","colour","arrows","both",NULL};
    struct { const char *name; char *to; size_t size; } texts[]={{"window-style",l->style,sizeof(l->style)},{"window-active-style",l->active_style,sizeof(l->active_style)},
        {"pane-border-style",l->border,sizeof(l->border)},{"pane-active-border-style",l->active_border,sizeof(l->active_border)},{"fill-character",l->fill,sizeof(l->fill)}};
    for(size_t i=0;i<KM_COUNT(texts);++i) if(!strcmp(name,texts[i].name)) snprintf(texts[i].to,texts[i].size,"%s",value);
    if(!strcmp(name,"pane-border-lines")) l->lines=(KmLines)choice(value,lines);
    if(!strcmp(name,"pane-border-indicators")) l->indicators=(KmIndicators)choice(value,indicators);
    if(!strcmp(name,"pane-border-status")) {
        l->floating_status=*value=='t'?KM_BORDER_STATUS_TOP:*value=='b'?KM_BORDER_STATUS_BOTTOM:KM_BORDER_STATUS_OFF;
        l->status=strstr(value,"floating")?KM_BORDER_STATUS_OFF:l->floating_status;
    }
    if(!strcmp(name,"pane-scrollbars")) l->bars=!strcmp(value,"on");
    if(!strcmp(name,"pane-scrollbars-position")) l->bars_left=!strcmp(value,"left");
    if(!strcmp(name,"pane-scrollbars-style")) sscanf(value,"width=%u,pad=%u",&l->bar_width,&l->bar_pad);
    if(!strcmp(name,"status")) l->line=!strcmp(value,"on");
    if(!strcmp(name,"status-position")) l->line_top=!strcmp(value,"top");
}
static Look look_start(unsigned cols, unsigned rows) {
    Look l={.window=window_start(cols,rows),.border="fg=green",.active_border="fg=red",.fill="#[fg=yellow]%",.indicators=KM_INDICATE_COLOUR,
            .line=true,.bar_width=1,.marked=KM_PANE_NONE};
    unsigned dim; l.bar=parse_style("bg=black,fg=white",&dim);
    return l;
}

/* The same text as in the reference, see fill.awk in compose_cases.py. */
static KmScreen *pane_screen(uint32_t id, unsigned cols, unsigned rows, unsigned history) {
    KmScreen *s=km_screen_new(cols,rows,2000); unsigned middle=rows/2;
    for(unsigned i=0;i<history;++i) km_grid_scroll_history(s->grid,KM_COLOUR_DEFAULT);
    unsigned top=km_grid_history(s->grid);
    for(unsigned y=0;y<rows;++y) {
        KmCell style=KM_CELL_DEFAULT;
        if(y!=middle && y%3==1) style.fg=(int32_t)(id%8);
        if(y!=middle && y%3==2) style.bg=(int32_t)((id+1)%8);
        for(unsigned x=0;x<cols;++x) {
            KmCell c=style;
            if(y!=middle && (x+y)%5==3 && x+1<cols) {
                c.size=3; c.width=2; memcpy(c.text,"漢",3); km_grid_set(s->grid,x,top+y,&c); km_grid_set_padding(s->grid,++x,top+y,c.bg);
            } else { c.text[0]=(char)('a'+id%26); km_grid_set(s->grid,x,top+y,&c); }
        }
    }
    s->cx=cols/2; s->cy=middle; s->mode=KM_MODE_CURSOR|KM_MODE_WRAP;
    if(id%3==0) { KmCell z=KM_CELL_DEFAULT; z.text[0]='z'; km_grid_set(s->grid,cols-1,top+middle,&z); s->cx=cols; }
    return s;
}
typedef struct { const KmScenePane *panes; KmScreen *made[256]; size_t count; } Titles;
static const KmScreen *pane_title(void *data, size_t pane, unsigned width) {
    Titles *t=data; const KmScenePane *p=&t->panes[pane]; char text[64]; unsigned x=0;
    KmScreen *s=km_screen_new(width,1,0); t->made[t->count++]=s;
    snprintf(text,sizeof(text),"P%u-abc漢def",p->index);
    for(const char *c=text;*c;) {
        KmCell cell=p->border; cell.width=*c&0x80?2:1; cell.size=*c&0x80?3:1; memcpy(cell.text,c,cell.size); c+=cell.size;
        if(x+cell.width>width) break;
        km_grid_set(s->grid,x,0,&cell); if(cell.width==2) km_grid_set_padding(s->grid,x+1,0,cell.bg);
        x+=cell.width;
    }
    return s;
}

static const char *next_number(const char *s, int *n) { char *end; *n=(int)strtol(s,&end,10); return end; }
/* A row of capture-pane -e into cells. The style goes on in the next row. */
static void parse_row(const char *s, KmCell *row, KmCell *style) {
    unsigned x=0; for(unsigned i=0;i<COLS;++i) row[i]=KM_CELL_DEFAULT;
    while(*s && x<COLS) {
        if(*s!='\033') {
            KmCell c=*style; c.size=(uint8_t)(*s&0x80?(*s&0x20?3:2):1); memcpy(c.text,s,c.size); s+=c.size;
            c.width=!memcmp(c.text,"漢",3)?2:1; row[x++]=c;
            if(c.width==2 && x<COLS) { row[x]=*style; row[x].size=0; row[x++].flags=KM_CELL_PADDING; }
            continue;
        }
        int n[16]={0}; size_t count=0;
        if(s[1]!='[') { fprintf(stderr,"unknown escape\n"); ++test_failures; return; }
        ++s; do { ++s; if(count<16) s=next_number(s,&n[count++]); } while(*s==';');
        ++s;
        for(size_t i=0;i<count;++i) {
            int32_t *to=n[i]>=40 && n[i]<50?&style->bg:&style->fg; int k=n[i];
            if(!k) { KmCell none=KM_CELL_DEFAULT; *style=none; }
            else if(k==1) style->attr|=KM_ATTR_BRIGHT;
            else if(k==7) style->attr|=KM_ATTR_REVERSE;
            else if(k==39 || k==49) *to=KM_COLOUR_DEFAULT;
            else if((k==38 || k==48) && n[i+1]==5) { *to=KM_COLOUR_256|n[i+2]; i+=2; }
            else if((k==38 || k==48) && n[i+1]==2) { *to=KM_RGB(n[i+2],n[i+3],n[i+4]); i+=4; }
            else if((k>=30 && k<38) || (k>=40 && k<48)) *to=k%10;
            else if(k>=90 && k<98) style->fg=k;
            else if(k>=100 && k<108) style->bg=k-10;
            else { fprintf(stderr,"unknown style %d\n",k); ++test_failures; }
        }
    }
}
static const char *line_text(const KmCell *c, char text[8]) {
    static const char *const lines[][2]={{"~","·"},{"q","─"},{"x","│"},{"l","┌"},{"k","┐"},{"m","└"},{"j","┘"},{"w","┬"},{"v","┴"},{"t","├"},
        {"u","┤"},{"n","┼"},{",","←"},{"+","→"},{"-","↑"},{".","↓"}};
    memcpy(text,c->text,c->size<7?c->size:7); text[c->size<7?c->size:7]=0;
    if(c->attr&KM_ATTR_CHARSET) for(size_t i=0;i<KM_COUNT(lines);++i) if(!strcmp(lines[i][0],text)) return lines[i][1];
    return text;
}
static bool same_cell(const KmCell *a, const KmCell *b) {
    char x[8],y[8]; const char *s=line_text(a,x),*t=line_text(b,y);
    if((a->flags&KM_CELL_PADDING) || (b->flags&KM_CELL_PADDING)) return (a->flags&KM_CELL_PADDING)==(b->flags&KM_CELL_PADDING);
    return !strcmp(s,t) && a->bg==b->bg && a->fg==b->fg && ((a->attr^b->attr)&(KM_ATTR_BRIGHT|KM_ATTR_REVERSE))==0;
}
static void show_row(const char *name, const KmCell *row) {
    fprintf(stderr,"  %s ",name);
    for(unsigned x=0;x<COLS;++x) { char text[8]; if(!(row[x].flags&KM_CELL_PADDING)) fputs(line_text(&row[x],text),stderr); }
    fputc('\n',stderr);
}

static bool check_screen(Look *l, FILE *f, const char *status, char **line, size_t *size, const char *where) {
    Window *w=&l->window; uint32_t ids[256],index[256]; KmScenePane panes[256]; KmScreen *screens[256]; size_t count=0;
    size_t known=km_layout_order(w->layout,index,KM_COUNT(index)); (void)known;
    size_t stacked=km_layout_stack(w->layout,ids,KM_COUNT(ids)); KmPlace places[256];
    size_t placed=km_layout_places(w->layout,w->rules.border_status,places,KM_COUNT(places));
    KmScene s=KM_SCENE_EMPTY; s.erases=KM_ERASES_END|KM_ERASES_START; /* tmux-256color */
    unsigned dim,active_dim; KmCell style=parse_style(l->style,&dim),active_style=parse_style(l->active_style,&active_dim);
    KmCell border=parse_style(l->border,NULL),active_border=parse_style(l->active_border,NULL);
    for(size_t i=stacked;i-->0;) {
        const KmPlace *p=NULL; for(size_t j=0;j<placed;++j) if(places[j].pane==ids[i]) p=&places[j];
        if(!p) continue;
        char key[16]; snprintf(key,sizeof(key)," %%%u:",ids[i]); const char *at=strstr(status,key);
        bool active=ids[i]==w->active; unsigned number=0; while(index[number]!=ids[i]) ++number;
        KmScreen *screen=screens[count]=pane_screen(ids[i],p->cols,p->rows,at?(unsigned)atoi(at+strlen(key)):0);
        panes[count]=(KmScenePane){.screen=screen,.x=p->x,.y=p->y,.cols=p->cols,.rows=p->rows,.floating=p->floating,.index=number,
            .fg=active && active_style.fg!=KM_COLOUR_DEFAULT?active_style.fg:style.fg,.bg=active && active_style.bg!=KM_COLOUR_DEFAULT?active_style.bg:style.bg,
            .dim=active?active_dim:dim,.lines=l->lines,.border=active?active_border:border,
            .status=!p->floating?l->status:l->lines==KM_LINES_NONE?KM_BORDER_STATUS_OFF:l->floating_status,
            .bar={.width=l->bars?l->bar_width:0,.pad=l->bars?l->bar_pad:0,.left=l->bars_left,.style=l->bar}};
        if(active) s.active=(int)count;
        if(ids[i]==l->marked) s.marked=(int)count;
        ++count;
    }
    KmScreen *line_screen=km_screen_new(COLS,1,0); KmCell c=parse_style("bg=blue",NULL);
    for(unsigned x=0;x<COLS;++x) { c.text[0]=x<11?"STATUS line"[x]:' '; km_grid_set(line_screen->grid,x,0,&c); }
    KmSceneScreen lines={line_screen,0,l->line_top?0:ROWS-1};
    Titles titles={.panes=panes};
    s.cols=COLS; s.rows=ROWS; s.status_lines=l->line; s.status_top=l->line_top; s.lines=&lines; s.line_count=l->line;
    km_layout_size(w->layout,&s.window_cols,&s.window_rows); s.panes=panes; s.pane_count=count; s.indicators=l->indicators;
    s.halves=km_layout_two_panes(w->layout,&s.halves_split); s.border=border; s.pane_status=pane_title; s.data=&titles;
    KmCell fill=parse_style("fg=yellow",NULL); fill.text[0]='%'; s.inside=s.outside=fill;
    if(strstr(l->fill,"is_inside")) { s.outside.text[0]='~'; s.outside.attr|=KM_ATTR_CHARSET; s.inside=parse_style("bg=blue",NULL); }
    km_compose_follow(&s,&s.view_x,&s.view_y);
    KmFrame frame=frame_make(COLS,ROWS); KmComposer composer={0};
    km_compose(&composer,&s,&frame);

    bool good=true; KmCell row[COLS],last=KM_CELL_DEFAULT; int cx=0,cy=0,flag=0;
    if(next_line(f,line,size)) sscanf(*line,"|%d %d %d",&cx,&cy,&flag);
    ++test_checks;
    if(frame.cursor_visible!=(flag!=0) || (flag && ((int)frame.cx!=cx || (int)frame.cy!=cy))) {
        good=false; fprintf(stderr,"FAIL %s: cursor %d at %u,%u, expected %d at %d,%d\n",where,frame.cursor_visible,frame.cx,frame.cy,flag,cx,cy);
    }
    for(unsigned y=0;y<ROWS && next_line(f,line,size);++y) {
        size_t end=strlen(*line); if(end>1) (*line)[end-1]=0; /* rows are between two bars */
        parse_row(*line+1,row,&last); ++test_checks;
        for(unsigned x=0;x<COLS && good;++x) {
            const KmCell *is=km_frame_cell(&frame,x,y);
            if(same_cell(is,&row[x])) continue;
            good=false; fprintf(stderr,"FAIL %s: column %u of row %u, colours %x %x attributes %x, expected %x %x %x\n",where,x,y,(unsigned)is->fg,(unsigned)is->bg,
                is->attr,(unsigned)row[x].fg,(unsigned)row[x].bg,row[x].attr);
            show_row("is      ",km_frame_cell(&frame,0,y)); show_row("expected",row);
        }
    }
    if(!good) ++test_failures;
    for(size_t i=0;i<count;++i) km_screen_free(screens[i]);
    for(size_t i=0;i<titles.count;++i) km_screen_free(titles.made[i]);
    km_screen_free(line_screen); km_composer_free(&composer); frame_drop(&frame);
    return good;
}
/* A pane hidden by a zoomed one cannot be marked. */
static bool is_shown(const Window *w, uint32_t pane) {
    KmPlace places[256]; size_t n=km_layout_places(w->layout,w->rules.border_status,places,KM_COUNT(places));
    for(size_t i=0;i<n;++i) if(places[i].pane==pane) return true;
    return false;
}
static void replay(const char *path) {
    FILE *f=fopen(path,"r"); CHECK(f); if(!f) return;
    char *op=NULL,*status=NULL,*state=NULL; size_t sizes[3]={0}; Look l={0}; unsigned long line=0; int bad=0,screens=0; bool skipped=false;
    while(bad<12 && next_line(f,&op,&sizes[0])) {
        ++line; if(*op!='>') continue;
        if(!strncmp(op,"> new ",6)) {
            unsigned cols,rows; sscanf(op+6,"%u %u",&cols,&rows); km_layout_free(l.window.layout); l=look_start(cols,rows); skipped=false;
            next_line(f,&state,&sizes[2]); ++line; continue;
        }
        if(!next_line(f,&status,&sizes[1]) || !next_line(f,&state,&sizes[2])) break;
        line+=2; if(skipped) { if(!strcmp(op,"> screen")) { for(int i=0;i<=ROWS;++i) next_line(f,&state,&sizes[2]); line+=ROWS+1; } continue; }
        char where[160]; snprintf(where,sizeof(where),"%s:%lu",path,line-2);
        if(!strcmp(op,"> screen")) {
            char *text=describe(&l.window,state); ++test_checks;
            if(strcmp(text,state)) { ++test_failures; ++bad; skipped=true; fprintf(stderr,"FAIL %s: layout\n  is       %s\n  expected %s\n",where,text,state); }
            km_free(text); ++screens;
            if(!check_screen(&l,f,status,&state,&sizes[2],where)) { ++bad; skipped=true; }
            line+=ROWS+1; continue;
        }
        char *name=strchr(op+2,' '),*value=name?strchr(name+1,' '):NULL;
        if(!strncmp(op,"> draw ",7) || !strncmp(op,"> option ",9)) { *value=0; look_option(&l,name+1,value+1); *value=' '; }
        if(!strncmp(op,"> draw ",7)) continue;
        if(!strncmp(op,"> mark ",7)) {
            uint32_t pane=pane_at(&l.window,op+7); if(pane==KM_PANE_NONE || !is_shown(&l.window,pane)) continue;
            l.marked=l.marked==pane?KM_PANE_NONE:pane;
            if(floats(&l.window,pane) && pane!=l.window.active) { km_layout_raise(l.window.layout,pane); set_active(&l.window,pane); }
            continue;
        }
        reason=status; CHECK(run(&l.window,op+2,status)==(*status=='o'));
    }
    CHECK(screens>0);
    km_layout_free(l.window.layout); free(op); free(status); free(state); fclose(f);
}


/* Parts that the tables do not reach. */

static KmScreen *text_screen(unsigned cols, unsigned rows, const char *const *lines) {
    KmScreen *s=km_screen_new(cols,rows,100); s->mode=KM_MODE_CURSOR;
    for(unsigned y=0;y<rows && lines && lines[y];++y) {
        unsigned x=0;
        for(const char *t=lines[y];*t && x<cols;) {
            KmCell c=KM_CELL_DEFAULT; c.size=*t&0x80?3:1; c.width=*t&0x80?2:1; memcpy(c.text,t,c.size); t+=c.size;
            km_grid_set(s->grid,x,km_grid_history(s->grid)+y,&c);
            if(c.width==2) km_grid_set_padding(s->grid,x+1,km_grid_history(s->grid)+y,c.bg);
            x+=c.width;
        }
    }
    return s;
}
static char *row_text(KmFrame *f, unsigned y) {
    KmBuf out={0};
    for(unsigned x=0;x<f->cols;++x) { const KmCell *c=km_frame_cell(f,x,y); if(!(c->flags&KM_CELL_PADDING)) km_buf_add(&out,c->text,c->size); }
    return km_buf_take(&out);
}
static void check_row(KmFrame *f, unsigned y, const char *expected) { char *t=row_text(f,y); CHECK_TEXT(t,expected); km_free(t); }
/* One pane that fills a client without a status line. */
static KmScene single(KmScenePane *p, const KmScreen *screen) {
    *p=(KmScenePane){.screen=screen,.cols=screen->cols,.rows=screen->rows,.fg=KM_COLOUR_DEFAULT,.bg=KM_COLOUR_DEFAULT,
                     .border=KM_CELL_DEFAULT,.bar={.style=KM_CELL_DEFAULT}};
    KmScene s=KM_SCENE_EMPTY;
    s.cols=s.window_cols=screen->cols; s.rows=s.window_rows=screen->rows; s.panes=p; s.pane_count=1; s.active=0;
    return s;
}

static void test_over(void) {
    static const char *const below[]={"ab漢漢cdef","漢漢漢漢漢","0123456789"},*const above[]={"XY漢"};
    KmScreen *screen=text_screen(10,3,below),*menu=text_screen(4,1,above); KmScenePane p; KmScene s=single(&p,screen);
    KmFrame f=frame_make(10,3); KmComposer k={0};
    KmSceneScreen over={menu,3,0}; s.over=&over; s.over_count=1;
    km_compose(&k,&s,&f); check_row(&f,0,"ab XY漢def"); check_row(&f,1,"漢漢漢漢漢");
    CHECK(f.cursor_visible); /* only no_cursor and focus change that */
    over.y=1; km_compose(&k,&s,&f); check_row(&f,1,"漢 XY漢 漢");
    over.x=8; over.y=1; km_compose(&k,&s,&f); check_row(&f,1,"漢漢漢漢XY");
    over.x=7; km_compose(&k,&s,&f); check_row(&f,1,"漢漢漢 XY ");
    over.x=-3; km_compose(&k,&s,&f); check_row(&f,1,"  漢漢漢漢");
    /* A menu of the window moves with the view, one over everything does not. */
    s.over_count=0; s.menus=&over; s.menu_count=1; over.x=5; over.y=2; s.cols=10; s.window_cols=20; s.view_x=2;
    km_compose(&k,&s,&f); check_row(&f,2,"234XY漢9x~");
    s.view_x=0; s.focus=&over; menu->cx=1; km_compose(&k,&s,&f); CHECK(f.cursor_visible); CHECK_INT(f.cx,6); CHECK_INT(f.cy,2);
    s.focus=NULL; s.no_cursor=true; km_compose(&k,&s,&f); CHECK(!f.cursor_visible); CHECK_INT(f.mode,0);
    km_composer_free(&k); frame_drop(&f); km_screen_free(screen); km_screen_free(menu);
}
static void test_colours(void) {
    KmScreen *screen=text_screen(8,1,NULL); KmScenePane p; KmScene s=single(&p,screen); KmFrame f=frame_make(8,1); KmComposer k={0};
    KmCell cells[8]; for(int i=0;i<8;++i) { cells[i]=KM_CELL_DEFAULT; cells[i].text[0]=(char)('a'+i); }
    cells[1].fg=1; cells[2].fg=1; cells[2].attr=KM_ATTR_BRIGHT; cells[3].fg=1; cells[3].flags=KM_CELL_NOPALETTE;
    cells[4].fg=KM_COLOUR_256|200; cells[5].fg=KM_COLOUR_THEME|2; cells[6].us=1; cells[7].bg=2;
    for(unsigned i=0;i<8;++i) km_grid_set(screen->grid,i,0,&cells[i]);
    KmPalette palette=KM_PALETTE_DEFAULT; int32_t theme[KM_THEME_COLOURS]; for(int i=0;i<KM_THEME_COLOURS;++i) theme[i]=KM_RGB(i,i,i);
    km_palette_set(&palette,1,KM_RGB(1,2,3)); km_palette_set(&palette,9,KM_RGB(9,9,9)); km_palette_set(&palette,200,2); km_palette_set(&palette,2,3);
    p.palette=&palette; p.fg=5; p.bg=6; s.theme=theme;
    km_compose(&k,&s,&f);
    CHECK_INT(km_frame_cell(&f,0,0)->fg,5); CHECK_INT(km_frame_cell(&f,0,0)->bg,6);
    CHECK_INT(km_frame_cell(&f,1,0)->fg,KM_RGB(1,2,3)); CHECK_INT(km_frame_cell(&f,2,0)->fg,KM_RGB(9,9,9));
    CHECK_INT(km_frame_cell(&f,3,0)->fg,1); CHECK_INT(km_frame_cell(&f,3,0)->bg,KM_COLOUR_DEFAULT);
    CHECK_INT(km_frame_cell(&f,4,0)->fg,3); /* 200 is 2, and 2 is 3 */
    CHECK_INT(km_frame_cell(&f,5,0)->fg,KM_RGB(2,2,2)); CHECK_INT(km_frame_cell(&f,6,0)->us,KM_RGB(1,2,3)); CHECK_INT(km_frame_cell(&f,7,0)->bg,3);
    p.palette=NULL; p.fg=p.bg=KM_COLOUR_DEFAULT; p.dim=50; s.default_fg=KM_RGB(200,100,50); km_compose(&k,&s,&f);
    CHECK_INT(km_frame_cell(&f,0,0)->fg,KM_RGB(100,50,25)); CHECK_INT(km_frame_cell(&f,0,0)->bg,KM_COLOUR_DEFAULT);
    km_palette_free(&palette); km_composer_free(&k); frame_drop(&f); km_screen_free(screen);
}
static void test_links(void) {
    KmScreen *screen=text_screen(8,1,NULL); KmScenePane p; KmScene s=single(&p,screen); KmFrame f=frame_make(8,1); KmComposer k={0};
    if(!screen->links) screen->links=km_links_new();
    uint32_t one=km_links_put(screen->links,"http://one",""),two=km_links_put(screen->links,"http://two","x"),of[8]={one,one,two,0,two,one,9999999,0};
    for(unsigned i=0;i<8;++i) { KmCell c=KM_CELL_DEFAULT; c.text[0]='l'; c.link=of[i]; km_grid_set(screen->grid,i,0,&c); }
    for(int round=0;round<2;++round) {
        km_compose(&k,&s,&f); CHECK_INT(f.link_count,2);
        static const uint32_t expected[8]={1,1,2,0,2,1,0,0};
        for(unsigned i=0;i<8;++i) CHECK_INT(km_frame_cell(&f,i,0)->link,expected[i]);
        CHECK_TEXT(f.links[0].uri,"http://one"); CHECK_TEXT(f.links[1].uri,"http://two"); CHECK(f.links[0].id && strcmp(f.links[0].id,f.links[1].id));
    }
    km_composer_free(&k); frame_drop(&f); km_screen_free(screen);
}
static void test_bars(void) {
    static const char *const text[]={"abcdefghij","abcdefghij","abcdefghij","abcdefghij"};
    KmScreen *screen=text_screen(10,4,text); KmScenePane p; KmScene s=single(&p,screen); KmFrame f=frame_make(10,4); KmComposer k={0}; unsigned y,rows;
    km_compose_slider(&p,&y,&rows); CHECK_INT(y,0); CHECK_INT(rows,4);
    for(int i=0;i<4;++i) km_grid_scroll_history(screen->grid,KM_COLOUR_DEFAULT);
    km_compose_slider(&p,&y,&rows); CHECK_INT(y,2); CHECK_INT(rows,2);
    p.bar.moved=true; p.bar.lines=28; p.bar.offset=0; km_compose_slider(&p,&y,&rows); CHECK_INT(y,0); CHECK_INT(rows,1);
    p.bar.offset=28; km_compose_slider(&p,&y,&rows); CHECK_INT(y,3); CHECK_INT(rows,1); /* never outside */
    /* Over the pane: covers text, and hides the cursor. */
    p.bar.width=1; p.bar.pad=1; p.bar.overlay=true; p.bar.style.fg=1; p.bar.style.bg=2; screen->cx=9; screen->cy=1;
    km_compose(&k,&s,&f); CHECK(!f.cursor_visible); CHECK_INT(km_frame_cell(&f,9,0)->bg,2); CHECK_INT(km_frame_cell(&f,9,3)->bg,1);
    CHECK_INT(km_frame_cell(&f,8,0)->bg,KM_COLOUR_DEFAULT);
    p.bar.left=true; km_compose(&k,&s,&f); CHECK(f.cursor_visible); CHECK_INT(km_frame_cell(&f,0,0)->bg,2);
    km_composer_free(&k); frame_drop(&f); km_screen_free(screen);
}
static void drawn(KmFrame *f) { f->moved=false; memset(f->changed,0,f->rows); }
static void test_scroll(void) {
    KmScreen *screen=text_screen(10,6,NULL); KmScenePane p; KmScene s=single(&p,screen); KmFrame f=frame_make(10,6); KmComposer k={0};
    KmCell c=KM_CELL_DEFAULT;
#define WRITE(row,letter) do { c.text[0]=letter; km_grid_set(screen->grid,0,km_grid_history(screen->grid)+(row),&c); } while(0)
    for(unsigned y=0;y<6;++y) WRITE(y,(char)('a'+y));
    drawn(&f); km_compose(&k,&s,&f); CHECK_INT(f.scroll_lines,0);
    drawn(&f); km_compose(&k,&s,&f); CHECK_INT(f.scroll_lines,0);
    WRITE(5,'z'); km_grid_scroll_history(screen->grid,KM_COLOUR_DEFAULT); km_grid_scroll_history(screen->grid,KM_COLOUR_DEFAULT); WRITE(5,'g');
    drawn(&f); km_compose(&k,&s,&f); CHECK_INT(f.scroll_lines,2); CHECK_INT(f.scroll_top,0); CHECK_INT(f.scroll_bottom,5);
    km_grid_scroll_region(screen->grid,1,3,KM_COLOUR_DEFAULT,false);
    drawn(&f); km_compose(&k,&s,&f); CHECK_INT(f.scroll_lines,1); CHECK_INT(f.scroll_top,1); CHECK_INT(f.scroll_bottom,3);
    /* A line that goes on in the next row. */
    unsigned first=km_grid_history(screen->grid);
    km_grid_set_line_flags(screen->grid,first+2,KM_LINE_WRAPPED); km_grid_set_line_flags(screen->grid,first+5,KM_LINE_WRAPPED);
    drawn(&f); km_compose(&k,&s,&f); for(unsigned y=0;y<6;++y) CHECK_INT(f.wrapped[y],y==2);
    /* Not when the pane is narrower than the client. */
    km_grid_scroll_history(screen->grid,KM_COLOUR_DEFAULT); p.cols=9;
    drawn(&f); km_compose(&k,&s,&f); CHECK_INT(f.scroll_lines,0); for(unsigned y=0;y<6;++y) CHECK(!f.wrapped[y]);
    km_composer_free(&k); frame_drop(&f); km_screen_free(screen);
}
/* What the terminal writer has to know apart from text: blanks that tmux erases, and borders between panes. */
static void test_blanks(void) {
    static const char *const text[]={"a         b","a          b",NULL};
    KmScreen *screen=text_screen(20,2,text); KmScenePane p; KmScene s=single(&p,screen); KmFrame f=frame_make(20,2); KmComposer k={0};
    p.fg=3; km_compose(&k,&s,&f);
    CHECK_INT(km_frame_cell(&f,1,0)->fg,3); CHECK_INT(km_frame_cell(&f,9,0)->fg,3); CHECK_INT(km_frame_cell(&f,10,0)->fg,3); /* 9 blanks, and 9 at the end */
    CHECK_INT(km_frame_cell(&f,19,0)->fg,3); CHECK_INT(km_frame_cell(&f,1,1)->fg,KM_COLOUR_DEFAULT); CHECK_INT(km_frame_cell(&f,10,1)->fg,KM_COLOUR_DEFAULT);
    CHECK_INT(km_frame_cell(&f,11,1)->fg,3);
    s.erases=KM_ERASES_END|KM_ERASES_START; km_compose(&k,&s,&f); CHECK_INT(km_frame_cell(&f,1,1)->fg,3); /* not in the middle */
    s.erases=15; p.bg=4; km_compose(&k,&s,&f); CHECK_INT(km_frame_cell(&f,1,1)->fg,KM_COLOUR_DEFAULT);
    s.erases=7; km_compose(&k,&s,&f); CHECK_INT(km_frame_cell(&f,2,1)->fg,3); s.erases=15; p.bg=KM_COLOUR_DEFAULT;
    KmScenePane panes[2]={p,p}; panes[0].cols=9; panes[1].x=10; panes[1].cols=10; s.panes=panes; s.pane_count=2; s.active=0;
    km_compose(&k,&s,&f); CHECK(km_frame_cell(&f,9,0)->flags&KM_CELL_ISOLATE); CHECK(!(km_frame_cell(&f,8,0)->flags&KM_CELL_ISOLATE));
    panes[0].cols=panes[1].cols=20; panes[0].rows=1; panes[1]=panes[0]; s.pane_count=1; s.window_rows=2;
    km_compose(&k,&s,&f); CHECK(!(km_frame_cell(&f,3,1)->flags&KM_CELL_ISOLATE));
    km_composer_free(&k); frame_drop(&f); km_screen_free(screen);
}
/* The view goes with a cursor outside the window, if the window is smaller in one direction only. */
static void test_view(void) {
    KmScreen *screen=text_screen(20,4,NULL); KmScenePane p; KmScene s=single(&p,screen); unsigned x,y;
    s.cols=60; s.rows=20; s.window_cols=30; s.window_rows=24; p.x=160; screen->cx=15; km_compose_follow(&s,&x,&y); CHECK_INT(x,145); CHECK_INT(y,0);
    p.x=0; km_compose_follow(&s,&x,&y); CHECK_INT(x,0);
    p.x=-20; km_compose_follow(&s,&x,&y); CHECK_INT((int)x,-30);
    p.x=0; p.y=22; km_compose_follow(&s,&x,&y); CHECK_INT(y,4); p.y=19; screen->cy=1; km_compose_follow(&s,&x,&y); CHECK_INT(y,4);
    /* Everything is 30 columns further right then. */
    KmFrame f=frame_make(60,20); KmComposer k={0}; s.view_x=(unsigned)-30; s.view_y=0; p.x=p.y=0; p.fg=5; km_compose(&k,&s,&f);
    CHECK_INT(km_frame_cell(&f,29,0)->fg,s.border.fg); CHECK_INT(km_frame_cell(&f,30,0)->text[0],' '); CHECK_INT(f.cx,45);
    km_composer_free(&k); frame_drop(&f); km_screen_free(screen);
}
static void test_modes(void) {
    KmScreen *one=text_screen(4,2,NULL),*two=text_screen(5,2,NULL); KmFrame f=frame_make(10,3); KmComposer k={0};
    KmScenePane panes[2]={{.screen=one,.cols=4,.rows=2,.border=KM_CELL_DEFAULT},{.screen=two,.x=5,.cols=5,.rows=2,.border=KM_CELL_DEFAULT}};
    KmScene s=KM_SCENE_EMPTY; s.cols=s.window_cols=10; s.rows=3; s.window_rows=2; s.status_lines=1; s.status_top=true; s.panes=panes; s.pane_count=2; s.active=0;
    one->mode|=KM_MODE_MOUSE_STANDARD|KM_MODE_BRACKETPASTE; two->mode|=KM_MODE_MOUSE_ALL; one->cx=1; one->cy=1;
    km_compose(&k,&s,&f); CHECK_INT(f.cx,1); CHECK_INT(f.cy,2); CHECK_INT(f.mode&KM_MODES_MOUSE,KM_MODE_MOUSE_STANDARD); CHECK(f.mode&KM_MODE_BRACKETPASTE);
    s.mouse=true; km_compose(&k,&s,&f); CHECK_INT(f.mode&KM_MODES_MOUSE,KM_MODE_MOUSE_ALL);
    two->mode=KM_MODE_CURSOR; km_compose(&k,&s,&f); CHECK_INT(f.mode&KM_MODES_MOUSE,KM_MODE_MOUSE_BUTTON);
    s.mouse_moves=true; km_compose(&k,&s,&f); CHECK(f.mode&KM_MODE_MOUSE_ALL);
    /* A prompt over the pane's first row, as the status line is at the top. */
    static const char *const ask[]={"yes?"}; KmScreen *prompt=text_screen(4,1,ask); panes[0].prompt=prompt;
    km_compose(&k,&s,&f); char *t=row_text(&f,1); CHECK(!strncmp(t,"yes?",4)); km_free(t);
    km_composer_free(&k); frame_drop(&f); km_screen_free(one); km_screen_free(two); km_screen_free(prompt);
}
/* Places and sizes that make no sense. Nothing may be written outside the frame, and it must be quick. */
static unsigned next_random(size_t n) { static uint32_t seed=7; seed=seed*1103515245u+12345u; return (seed>>8)%(unsigned)n; }
static void test_hostile(void) {
    KmScreen *small=text_screen(5,3,NULL),*wide=text_screen(300,2,NULL); KmComposer k={0};
    static const int odd[]={INT32_MIN,-10000,-3,-1,0,1,2,7,30,10000,INT32_MAX};
    static const unsigned sizes[]={0,1,2,5,40,10000};
    for(int round=0;round<3000;++round) {
        KmFrame f=frame_make(next_random(40),next_random(12)); KmScenePane panes[4]; KmSceneScreen screens[3]; KmScene s=KM_SCENE_EMPTY;
        for(int i=0;i<4;++i) panes[i]=(KmScenePane){.screen=next_random(2)?small:wide,.x=odd[next_random(KM_COUNT(odd))],.y=odd[next_random(KM_COUNT(odd))],
            .cols=sizes[next_random(KM_COUNT(sizes))],.rows=sizes[next_random(KM_COUNT(sizes))],.floating=next_random(2)!=0,.border=KM_CELL_DEFAULT,
            .lines=(KmLines)next_random(7),.status=(KmBorderStatus)next_random(3),.dim=next_random(200),.prompt=next_random(3)?NULL:small,
            .bar={.width=sizes[next_random(5)],.pad=sizes[next_random(5)],.left=next_random(2)!=0,.overlay=next_random(2)!=0,.moved=next_random(2)!=0,
                  .offset=next_random(100),.lines=next_random(100),.style=KM_CELL_DEFAULT}};
        for(int i=0;i<3;++i) screens[i]=(KmSceneScreen){next_random(2)?small:wide,odd[next_random(KM_COUNT(odd))],odd[next_random(KM_COUNT(odd))]};
        s.cols=f.cols; s.rows=f.rows; s.status_lines=next_random(6); s.status_top=next_random(2)!=0; s.lines=screens; s.line_count=1;
        s.window_cols=sizes[next_random(KM_COUNT(sizes))]; s.window_rows=sizes[next_random(KM_COUNT(sizes))]; s.view_x=sizes[next_random(KM_COUNT(sizes))];
        s.panes=panes; s.pane_count=4; s.active=(int)next_random(5)-(int)(round%2); if(s.active<-1 || s.active>3) s.active=-1;
        s.marked=next_random(4); s.indicators=KM_INDICATE_BOTH; s.halves=true; s.menus=screens+1; s.menu_count=1; s.over=screens+2; s.over_count=1;
        if(next_random(2)) s.focus=&screens[2];
        if(next_random(2)) km_compose_follow(&s,&s.view_x,&s.view_y);
        km_compose(&k,&s,&f);
        for(size_t i=0;i<(size_t)f.cols*f.rows;++i) if(!f.cells[i].size && !(f.cells[i].flags&KM_CELL_PADDING)) { CHECK(!"every cell is written"); break; }
        CHECK(!f.cursor_visible || (f.cx<f.cols && f.cy<f.rows));
        frame_drop(&f);
    }
    km_composer_free(&k); km_screen_free(small); km_screen_free(wide);
}
/* Only what changed is drawn again. That has to give what a new compositor makes of the same scene, and rows without a
 * mark have to be the ones that were there before. */
static void scribble(KmScreen *s) {
    unsigned y=next_random(s->rows),x=next_random(s->cols),top=km_grid_history(s->grid); KmCell c=KM_CELL_DEFAULT;
    c.text[0]=(char)('a'+next_random(26)); if(!next_random(3)) c.fg=(int32_t)next_random(8);
    if(!next_random(4)) c.bg=(int32_t)next_random(8);
    char uri[8]="http:x"; uri[5]=(char)('a'+next_random(5)); if(!next_random(4)) c.link=km_links_put(s->links,uri,NULL);
    switch(next_random(8)) {
    case 0: km_grid_scroll_history(s->grid,KM_COLOUR_DEFAULT); break;
    case 1: if(s->rows>1) km_grid_scroll_region(s->grid,0,1+next_random(s->rows-1),KM_COLOUR_DEFAULT,next_random(2)); break;
    case 2: km_grid_clear(s->grid,x,top+y,s->cols-x,1,(int32_t)next_random(8)); break;
    case 3: if(x+1<s->cols) { memcpy(c.text,"漢",3); c.size=3; c.width=2; km_grid_set(s->grid,x,top+y,&c); km_grid_set_padding(s->grid,x+1,top+y,c.bg); break; }
        /* fall through */
    case 4: s->cx=next_random(s->cols+1); s->cy=next_random(s->rows); s->mode^=next_random(3)?0:KM_MODE_CURSOR; break;
    case 5: km_grid_set_line_flags(s->grid,top+y,km_grid_line_flags(s->grid,top+y)^KM_LINE_WRAPPED); break;
    case 6: if(!next_random(6)) { km_links_reset(s->links); for(unsigned n=0;n<s->rows;++n) km_grid_clear(s->grid,0,top+n,s->cols,1,KM_COLOUR_DEFAULT); } break;
    default: for(unsigned n=0;n<4 && x+n<s->cols;++n) km_grid_set(s->grid,x+n,top+y,&c); break;
    }
}
static bool same_picture(const KmFrame *a, unsigned y, const KmFrame *b, unsigned from) {
    for(unsigned x=0;x<a->cols;++x) {
        KmCell c=a->row[y][x],d=b->row[from][x]; const char *one=c.link?a->links[c.link-1].uri:"",*two=d.link?b->links[d.link-1].uri:"";
        if(strcmp(one,two)) return false;
        if(c.size!=d.size || memcmp(c.text,d.text,c.size) || c.fg!=d.fg || c.bg!=d.bg || c.us!=d.us || c.attr!=d.attr || c.flags!=d.flags || c.width!=d.width) return false;
    }
    return true;
}
/* Images come and go, move and scroll, and text shows some by placeholders. */
static void change_pictures(KmScreen *s) {
    KmImages *all=km_images_of(s); unsigned x=next_random(s->cols),y=next_random(s->rows),top=km_grid_history(s->grid);
    uint32_t line=km_grid_counters(s->grid).added+y;
    switch(next_random(9)) {
    case 0: case 1: { static const char image[]="q\"1;1;40;40#1;2;9;9;9#1~"; s->cx=x; s->cy=y; km_images_put_sixel(s,image,sizeof(image)-1,10,20,KM_COLOUR_DEFAULT); break; }
    case 2: case 3: {
        KmImage *i=km_image_new(50,60); i->id=1+next_random(3); KmImage *old=km_images_find(all,i->id,0); if(old) km_images_drop(all,old);
        km_images_add(all,i);
        for(unsigned n=1+next_random(3);n--;) km_images_add_place(all,&(KmPlacement){.image=i,.id=n+1,.line=line,.x=x,.holders=next_random(2),
            .how={.cols=5,.rows=3,.width=50,.height=60,.cell_width=10,.cell_height=20,.z=(int32_t)next_random(3)-1}});
        break;
    }
    case 4: km_images_clear(s,next_random(2)); break;
    case 5: if(all->placement_count) { KmPlacement *p=&all->placements[next_random((unsigned)all->placement_count)]; if(!p->holders) { p->line=line; p->x=x; } } break;
    default: for(unsigned n=0;n<4 && x+n<s->cols;++n) {
            KmCell c=KM_CELL_DEFAULT; size_t size=km_utf8_encode(KM_HOLDER,c.text); c.fg=1+(int32_t)(x%3); if(next_random(2)) c.us=1+(int32_t)next_random(3);
            if(!n || !next_random(3)) { size+=km_utf8_encode(km_holder_mark(y%3),c.text+size); size+=km_utf8_encode(km_holder_mark(n),c.text+size); }
            c.size=(uint8_t)size; km_grid_set(s->grid,x+n,top+y,&c);
        }
    }
}
static bool same_images(const KmFrame *a, const KmFrame *b) {
    if(a->image_count!=b->image_count) return false;
    for(size_t i=0;i<a->image_count;++i) {
        const KmFrameImage *p=&a->images[i],*q=&b->images[i];
        if(p->image!=q->image || p->place!=q->place || p->x!=q->x || p->y!=q->y || p->cols!=q->cols || p->rows!=q->rows || p->from_x!=q->from_x || p->from_y!=q->from_y ||
           p->holders!=q->holders || p->pane!=q->pane || p->image->gone || (!p->holders && (p->x+p->cols>a->cols || p->y+p->rows>a->rows || !p->cols || !p->rows))) return false;
    }
    return true;
}
static const KmScreen *a_title(void *data, size_t pane, unsigned width) { (void)width; return ((KmScreen **)data)[pane]; }
static void test_again(void) {
    unsigned quick=0,marked=0,rows_seen=0,shown=0,boxes=0,held=0;
    for(int round=0;round<120;++round) {
        enum { PANES=3 }; KmScreen *screens[PANES],*titles[PANES],*line=text_screen(40,1,NULL),*other=text_screen(9,3,NULL); KmScenePane panes[PANES]; KmPalette palettes[PANES];
        int32_t theme[KM_THEME_COLOURS]={0}; KmScene s=KM_SCENE_EMPTY; bool whole=round%3==0,pictures=round%2;
        for(int i=0;i<PANES;++i) {
            screens[i]=text_screen(whole?40:19,i==2?4:5,NULL); titles[i]=text_screen(12,1,NULL); palettes[i]=KM_PALETTE_DEFAULT;
            panes[i]=(KmScenePane){.screen=screens[i],.cols=screens[i]->cols,.rows=screens[i]->rows,.border=KM_CELL_DEFAULT,.fg=KM_COLOUR_DEFAULT,.bg=KM_COLOUR_DEFAULT,
                .palette=&palettes[i],.status=round%4==1?KM_BORDER_STATUS_TOP:KM_BORDER_STATUS_OFF,.bar={.style=KM_CELL_DEFAULT,.overlay=true,.width=round%5==2?1:0}};
        }
        if(whole) panes[1].y=6; else panes[1].x=20;
        panes[2].x=7; panes[2].y=whole?20:3; panes[2].floating=true; /* outside, or over both */
        KmSceneScreen lines[1]={{line,0,11}},menu[1]={{other,4,2}};
        s.cols=s.window_cols=40; s.rows=12; s.window_rows=11; s.status_lines=1; s.lines=lines; s.line_count=1; s.panes=panes; s.pane_count=PANES; s.active=0;
        s.theme=theme; s.menus=menu; s.pane_status=a_title; s.data=titles;
        KmFrame f=frame_make(40,12),was=frame_make(40,12); KmComposer k={0};
        for(int step=0;step<25;++step) {
            for(unsigned n=next_random(4);n--;) scribble(next_random(5)?screens[next_random(PANES)]:next_random(3)?line:next_random(2)?other:titles[next_random(PANES)]);
            if(!next_random(4)) { KmScenePane *p=&panes[next_random(PANES)]; switch(next_random(14)) {
                case 0: p->fg=(int32_t)next_random(8); break;
                case 1: p->bg=(int32_t)next_random(8); break;
                case 2: p->border.fg=(int32_t)next_random(8); break;
                case 3: p->x+=(int)next_random(3)-1; break;
                case 4: s.menu_count^=1; break;
                case 5: s.active=(int)next_random(PANES); break;
                case 6: km_palette_set((KmPalette *)&palettes[p-panes],next_random(8),(int32_t)next_random(8)); break;
                case 7: p->lines=(KmLines)next_random(7); break;
                case 8: s.marked=(int)next_random(PANES+1)-1; break;
                case 9: theme[next_random(KM_THEME_COLOURS)]=(int32_t)next_random(8); break;
                case 10: s.view_x=next_random(3); break;
                case 11: p->dim=next_random(50); break;
                case 12: p->screen=next_random(2)?screens[p-panes]:screens[next_random(PANES)]; break;
                default: p->prompt=p->prompt?NULL:other; break;
            } }
            if(pictures && !next_random(3)) change_pictures(screens[next_random(PANES)]);
            if(pictures && !next_random(12)) s.shows=next_random(4);
            for(int i=0;i<PANES;++i) panes[i].images=panes[i].screen->images;
            KmFrame all=frame_make(40,12); KmComposer fresh={0}; const KmComposed *last=k.last; bool old=step>0;
            km_compose(&k,&s,&f); km_compose(&fresh,&s,&all); quick+=k.last==last;
            for(unsigned y=0;y<12;++y) {
                bool good=same_picture(&f,y,&all,y) && f.wrapped[y]==all.wrapped[y]; CHECK(good);
                if(f.changed[y]) { ++marked; continue; }
                unsigned from=f.moved && y>=f.scroll_top && y<=f.scroll_bottom?y+f.scroll_lines:y;
                CHECK(old && (!f.moved || y<f.scroll_top || y>f.scroll_bottom || from<=f.scroll_bottom) && same_picture(&f,y,&was,from));
            }
            rows_seen+=12; CHECK(same_images(&f,&all)); shown+=f.image_count>0;
            for(unsigned y=0;y<12;++y) for(unsigned x=0;x<40;++x) { held+=(f.row[y][x].flags&KM_CELL_IMAGE)!=0; boxes+=!memcmp(f.row[y][x].text,"+",1); }
            CHECK(f.cx==all.cx && f.cy==all.cy && f.cursor_visible==all.cursor_visible && f.mode==all.mode);
            km_composer_free(&fresh); frame_drop(&all);
            /* What the terminal has now. Links are numbers of the frame, so they are copied as well. */
            km_frame_clear_links(&was); for(size_t i=0;i<f.link_count;++i) { was.links=km_realloc(was.links,f.link_count,sizeof(*was.links)); was.links[i].uri=km_strdup(f.links[i].uri); was.links[i].id=km_strdup(f.links[i].id); was.link_count=i+1; }
            for(unsigned y=0;y<12;++y) memcpy(was.row[y],f.row[y],40*sizeof(KmCell));
            drawn(&f);
        }
        km_composer_free(&k); frame_drop(&f); frame_drop(&was); km_screen_free(line); km_screen_free(other);
        for(int i=0;i<PANES;++i) { km_screen_free(screens[i]); km_screen_free(titles[i]); km_palette_free(&palettes[i]); }
    }
    CHECK(quick>120*25/2); CHECK(marked<rows_seen/2); /* it is worth it */
    fprintf(stderr,"# %u frames with images, %u placeholders, %u cells of boxes\n",shown,held,boxes); CHECK(shown>200); CHECK(held>50); CHECK(boxes>200);
    fprintf(stderr,"# %u of %d scenes were the same but for lines, %u of %u rows marked\n",quick,120*25,marked,rows_seen);
}
int main(int argc, char **argv) {
    if(argc>1) { for(int i=1;i<argc;++i) replay(argv[i]); return test_result(); }
    test_over(); test_colours(); test_links(); test_bars(); test_scroll(); test_blanks(); test_view(); test_modes(); test_hostile(); test_again();
    replay("data/compose_cases.txt");
    return test_result();
}
