/* SPDX-License-Identifier: MIT */
/* Runs data/vt_cases.txt and compares with what tmux 3.8a did, see tools/vt_reference.py.
 * An argument is the name of the only case to run. */
#define _POSIX_C_SOURCE 200809L
#include "vt.h"
#include "test.h"
#include <sys/types.h>

static KmBuf replies;
static void on_reply(void *data, const void *bytes, size_t n) { (void)data; km_buf_add(&replies,bytes,n); }
static const KmVtHost host={.reply=on_reply};

static size_t unescape(char *text) {
    char *out=text;
    for(const char *p=text;*p;++p) {
        if(*p!='\\') { *out++=*p; continue; }
        unsigned byte=0;
        switch(*++p) {
        case 'e': *out++=27; break;
        case 'n': *out++='\n'; break;
        case 'r': *out++='\r'; break;
        case 't': *out++='\t'; break;
        case 'x': if(sscanf(p+1,"%2x",&byte)==1) { *out++=(char)byte; p+=2; } break;
        default: *out++=*p;
        }
    }
    return (size_t)(out-text);
}
static void add_state(KmBuf *b, const KmScreen *s) {
    static const struct { uint32_t mode; int number; } modes[]={{KM_MODE_KCURSOR,1},{KM_MODE_ORIGIN,6},{KM_MODE_WRAP,7},
        {KM_MODE_CURSOR_BLINKING,12},{KM_MODE_CURSOR,25},{KM_MODE_MOUSE_STANDARD,1000},{KM_MODE_MOUSE_BUTTON,1002},
        {KM_MODE_MOUSE_ALL,1003},{KM_MODE_FOCUSON,1004},{KM_MODE_MOUSE_UTF8,1005},{KM_MODE_MOUSE_SGR,1006},
        {KM_MODE_BRACKETPASTE,2004},{KM_MODE_SYNC,2026},{KM_MODE_THEME_UPDATES,2031}};
    static const char *const shapes[]={"default","block","underline","bar"};
    static const char *const progress[]={"hidden","normal","error","indeterminate","paused"};
    const char *comma="";
    km_buf_printf(b,"state %u,%u region=%u-%u alternate=%d insert=%d keypad=%d modes=",s->cx,s->cy,s->top,s->bottom,
                  s->saved_grid!=NULL,(s->mode&KM_MODE_INSERT)!=0,(s->mode&KM_MODE_KKEYPAD)!=0);
    for(size_t i=0;i<KM_COUNT(modes);++i) {
        if(!(s->mode&modes[i].mode) || (modes[i].number==12 && !(s->mode&KM_MODE_CURSOR_BLINKING_SET))) continue;
         km_buf_printf(b,"%s%d",comma,modes[i].number); comma=",";
    }
    km_buf_printf(b," cursor=%s,%s tabs=",shapes[s->cursor_style],km_colour_name(s->cursor_colour));
    comma=""; for(unsigned x=0;x<s->cols;++x) if(km_screen_has_tab(s,x)) { km_buf_printf(b,"%s%u",comma,x); comma=","; }
    km_buf_printf(b," progress=%s,%d path=%s title=%s\n",progress[s->progress],s->progress_value,s->path,s->title);
}
static void add_replies(KmBuf *b) {
    const uint8_t *p=km_buf_data(&replies); size_t n=km_buf_length(&replies);
    if(!n) return;
    km_buf_add_string(b,"reply ");
    for(size_t i=0;i<n;++i) {
        if(p[i]==27) km_buf_add_string(b,"\\e"); else if(p[i]=='\\') km_buf_add_string(b,"\\\\");
        else if(p[i]>=32 && p[i]<127) km_buf_add_byte(b,p[i]); else km_buf_printf(b,"\\x%02x",p[i]);
    }
    km_buf_add_byte(b,'\n');
}
/* The same short form as in the script: no blank cells, and runs of plain ones in one line. */
static void add_grid(KmBuf *b, const KmScreen *s) {
    static const char plain[]=" attr=NONE[0] fg=default[8] bg=default[8] us=default[8] link=NONE linkid=NONE";
    char *dump=km_grid_dump(s->grid,s->links); unsigned next_y=0,next_x=0;
    for(char *line=dump,*end;(end=strchr(line,'\n'));line=end+1) {
        unsigned y,x; char ch; int n=0; *end=0;
        if(sscanf(line,"\t\tC %u,%u data=(1,1,%c) flags=%n",&y,&x,&ch,&n)==3 && n &&
           (!strncmp(line+n,"NONE[",5) || !strncmp(line+n,"CLEARED[",8)) && !strcmp(line+n+strcspn(line+n," "),plain)) {
            if(ch==' ') continue;
            if(next_x && next_y==y && next_x==x) { --b->end; km_buf_printf(b,"%c\n",ch); }
            else km_buf_printf(b,"\t\t%u,%u %c\n",y,x,ch);
            next_y=y; next_x=x+1;
        } else { km_buf_printf(b,"%s\n",line); next_x=0; }
    }
    km_free(dump);
}
/* Next to the program, or in the source tree. */
static FILE *open_data(const char *name) {
    char path[100]; snprintf(path,sizeof(path),"data/%s",name); FILE *f=fopen(path,"r");
    if(!f) { snprintf(path,sizeof(path),"tests/data/%s",name); f=fopen(path,"r"); }
    if(!f) fprintf(stderr,"no %s\n",path);
    return f;
}
static bool same_text(const char *have, const char *want) {
    if(!strcmp(have,want)) return true;
    fprintf(stderr,"%.*s\n",(int)strcspn(want,"\n"),want);
    for(int shown=0;(*have || *want) && shown<4;) {
        size_t n=strcspn(have,"\n"),m=strcspn(want,"\n");
        if(n!=m || memcmp(have,want,n)) { fprintf(stderr,"  is       %.*s\n  expected %.*s\n",(int)n,have,(int)m,want); ++shown; }
        have+=n+(have[n]!=0); want+=m+(want[m]!=0);
    }
    return false;
}
int main(int argc, char **argv) {
    FILE *cases=open_data("vt_cases.txt"),*expected=open_data("vt_cases.expected"); if(!cases || !expected) return 1;
    char *line=NULL,*want=NULL; size_t space=0,want_space=0; ssize_t n=getline(&line,&space,cases);
    if(getline(&want,&want_space,expected)<0) return 1;
    unsigned count=0;
    while(n>0) {
        char name[64]; unsigned cols,rows,history;
        if(sscanf(line,"case %63s %u %u %u",name,&cols,&rows,&history)!=4) { n=getline(&line,&space,cases); continue; }
        KmPalette palette=KM_PALETTE_DEFAULT; KmScreen *s=km_screen_new(cols,rows,history);
        KmVt *vt=km_vt_new(s,&palette,&host,NULL); km_buf_clear(&replies);
        while((n=getline(&line,&space,cases))>0 && strncmp(line,"case ",5)) {
            line[strcspn(line,"\n")]=0;
            if(!strncmp(line,"feed ",5)) { size_t bytes=unescape(line+5); km_vt_feed(vt,line+5,bytes); }
            else if(sscanf(line,"size %u %u",&cols,&rows)==2) km_screen_resize(s,cols,rows,!s->saved_grid);
        }
        KmBuf have={0},wanted={0};
        km_buf_printf(&have,"case %s\n",name); add_state(&have,s); add_replies(&have); add_grid(&have,s);
        do km_buf_add_string(&wanted,want); while(getline(&want,&want_space,expected)>0 && strncmp(want,"case ",5));
        if(argc<2 || !strcmp(argv[1],name)) { ++count; CHECK(same_text(km_buf_string(&have),km_buf_string(&wanted))); }
        km_buf_free(&have); km_buf_free(&wanted); km_vt_free(vt); km_screen_free(s); km_palette_free(&palette);
    }
    CHECK(count>0); if(argc<2) CHECK(count>=150);
    free(line); free(want); fclose(cases); fclose(expected); return test_result();
}
