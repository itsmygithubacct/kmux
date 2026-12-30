/* SPDX-License-Identifier: MIT */
/* The Kitty graphics protocol: answers and places as recorded from a terminal, animations against a simple model of one,
 * files, and nonsense. */
#define _GNU_SOURCE
#include "../../src/graphics.h"
#include "utf8.h"
#include "vt.h"
#include "test.h"
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static KmBuf replies; static KmScreen *s; static KmVt *vt; static KmPalette palette;
static void on_reply(void *data, const void *bytes, size_t n) { (void)data; km_buf_add(&replies,bytes,n); }
static void on_graphics(void *data, char kind, const void *bytes, size_t n) {
    (void)data; KmBuf out={0}; const KmGraphicsPane pane={10,19,KM_COLOUR_DEFAULT}; if(kind!='G') return;
    km_graphics_command(s,&pane,bytes,n,&out); if(km_buf_length(&out)) { km_buf_add_byte(&out,0); km_vt_answer(vt,(const char *)km_buf_data(&out)); } km_buf_free(&out);
}
static const KmVtHost host={.reply=on_reply,.graphics=on_graphics};
static void stop(void) { km_vt_free(vt); km_screen_free(s); vt=NULL; s=NULL; km_buf_clear(&replies); }
static void start(unsigned cols, unsigned rows, unsigned history) { stop(); palette=KM_PALETTE_DEFAULT; s=km_screen_new(cols,rows,history); vt=km_vt_new(s,&palette,&host,NULL); }
static void feed(const char *text) { km_vt_feed(vt,text,strlen(text)); }
static const char *answers(void) { static KmBuf copy; km_buf_clear(&copy); km_buf_add(&copy,km_buf_data(&replies),km_buf_length(&replies)); km_buf_clear(&replies); return km_buf_string(&copy); }

/* ---- recorded */
static void unescape(char *line, KmBuf *out) { /* \033, and !text*times! */
    km_buf_clear(out);
    for(char *p=line;*p;) {
        if(*p=='\\') { km_buf_add_byte(out,(uint8_t)((p[1]-'0')*64+(p[2]-'0')*8+p[3]-'0')); p+=4; }
        else if(*p=='!' && strchr(p,'*') && strchr(p+1,'!')>strchr(p,'*')) {
            char *star=strchr(p,'*'); long n=strtol(star+1,NULL,10);
            if(star-p==5) { while(n--) km_buf_add(out,p+1,4); p=strchr(p+1,'!')+1; } else km_buf_add_byte(out,(uint8_t)*p++);
        } else km_buf_add_byte(out,(uint8_t)*p++);
    }
}
static void test_recorded(void) {
    FILE *f=fopen("data/graphics_cases.txt","r"); if(!f) f=fopen("tests/data/graphics_cases.txt","r");
    char *name=NULL,*in=NULL,*want=NULL; size_t a=0,b=0,c=0; KmBuf input={0},expected={0}; unsigned count=0; CHECK(f!=NULL); if(!f) return;
    start(80,24,1000);
    while(getline(&name,&a,f)>0) {
        if(*name=='#') continue;
        if(getline(&in,&b,f)<=0 || getline(&want,&c,f)<=0) break;
        name[strcspn(name,"\n")]=in[strcspn(in,"\n")]=want[strcspn(want,"\n")]=0;
        unescape(in,&input); unescape(want,&expected); if(!strncmp(in,"\\033[r",6)) feed("\033[?1049l"); /* as in tmux, a reset does not leave the alternate screen */ km_vt_feed(vt,km_buf_data(&input),km_buf_length(&input)); const char *got=answers(); ++count;
        if(*want=='*') { bool there=strstr(got,";OK")!=NULL; CHECK_INT(there,want[1]=='O'); if(there!=(want[1]=='O')) fprintf(stderr,"  %s\n",name); }
        else { CHECK_TEXT(got,km_buf_string(&expected)); if(strcmp(got,km_buf_string(&expected))) fprintf(stderr,"  %s\n",name); }
    }
    CHECK(count>600); free(name); free(in); free(want); fclose(f); km_buf_free(&input); km_buf_free(&expected);
}

/* ---- data */
static void test_data(void) {
    KmBuf b={0}; CHECK(km_base64_add(&b,"aGVsbG8",7)); CHECK_TEXT(km_buf_string(&b),"hello"); km_buf_clear(&b); CHECK(!km_base64_add(&b,"aG!s",4)); CHECK_INT(km_buf_length(&b),0); km_buf_free(&b);
    /* The head of a PNG of 300x7, compressed in three ways: stored, fixed codes, dynamic codes. */
    static const uint8_t png[]="\211PNG\r\n\032\n\0\0\0\rIHDR\0\0\1\54\0\0\0\7"; unsigned w=0,h=0; CHECK(km_png_size(png,24,false,&w,&h)); CHECK_INT(w,300); CHECK_INT(h,7); CHECK(!km_png_size(png,23,false,&w,&h));
    uint8_t stored[2+5+24]={0x78,0x01,0x01,24,0,(uint8_t)~24,0xff}; memcpy(stored+7,png,24); w=h=0; CHECK(km_png_size(stored,sizeof(stored),true,&w,&h)); CHECK_INT(w,300); CHECK_INT(h,7);
    for(uint32_t i=0;i<KM_HOLDER_MARKS;++i) { uint32_t mark=km_holder_mark(i); CHECK(mark && km_holder_number(mark)==(int)i); CHECK_INT(km_utf8_width(mark),0); }
    CHECK_INT(km_utf8_width(KM_HOLDER),1); CHECK_INT(km_holder_number('a'),-1); CHECK_INT(km_holder_mark(KM_HOLDER_MARKS),0);
    srand(3);
    for(int i=0;i<20000;++i) { uint8_t junk[64]={0x78,0x9c}; for(size_t k=2;k<sizeof(junk);++k) junk[k]=(uint8_t)rand(); if(i%2) junk[2]=(uint8_t)(junk[2]&~6)|4; km_png_size(junk,2+(size_t)rand()%62,true,&w,&h); }
}

/* ---- files */
static void send_file(char medium, const char *path, const char *more, const char *want) {
    static const char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; char text[512]; size_t n=(size_t)snprintf(text,sizeof(text),"\033_Gi=5,f=24,s=2,v=2,t=%c%s;",medium,more);
    for(size_t i=0,size=strlen(path);i<size;i+=3) {
        unsigned v=(unsigned)(uint8_t)path[i]<<16|(i+1<size?(unsigned)(uint8_t)path[i+1]<<8:0)|(i+2<size?(uint8_t)path[i+2]:0);
        text[n++]=digits[v>>18]; text[n++]=digits[v>>12&63]; text[n++]=i+1<size?digits[v>>6&63]:'='; text[n++]=i+2<size?digits[v&63]:'=';
    }
    strcpy(text+n,"\033\\"); feed(text); const char *got=answers(); char full[128]; snprintf(full,sizeof(full),"\033_Gi=5;%s\033\\",want); CHECK_TEXT(got,full); if(strcmp(got,full)) fprintf(stderr,"  %c %s\n",medium,path);
}
static void put_file(const char *path) { int fd=open(path,O_CREAT|O_WRONLY|O_TRUNC,0600); CHECK(fd>=0 && write(fd,"abcdefghijkl",12)==12); close(fd); }
static void test_files(void) {
    static const char bad[]="EBADF:Failed to read image file"; char folder[]="/tmp/graphicsXXXXXX",path[128],link[128]; start(80,24,0); CHECK(mkdtemp(folder)!=NULL);
    snprintf(path,sizeof(path),"%s/a",folder); snprintf(link,sizeof(link),"%s/link",folder); put_file(path);
    send_file('f',path,"","OK"); CHECK(!memcmp(km_images_find(s->images,5,0)->steps[0].data->bytes,"abcdefghijkl",12)); send_file('f',path,",m=1","OK");
    send_file('f',path,",s=1,v=1,S=3,O=6","OK"); CHECK(!memcmp(km_images_find(s->images,5,0)->steps[0].data->bytes,"ghi",3)); send_file('f',path,",S=13",bad); send_file('f',path,",O=1",bad); send_file('f',path,",s=1,v=1,O=4294967295",bad); send_file('f',path,",S=4294967295",bad);
    CHECK(!symlink(path,link)); send_file('f',link,"","OK"); unlink(link); CHECK(!symlink("/proc/self/environ",link)); send_file('f',link,",s=1,v=1",bad); unlink(link);
    CHECK(!symlink("/dev/zero",link)); send_file('f',link,"",bad); unlink(link); CHECK(!mkfifo(link,0600)); send_file('f',link,"",bad); unlink(link); CHECK(!symlink(link,link)); send_file('f',link,"",bad); unlink(link);
    send_file('f',"/proc/self/environ",",s=1,v=1",bad); send_file('f',"/proc/1/../self/environ",",s=1,v=1",bad); send_file('f',"/sys/kernel/mm/transparent_hugepage/enabled",",s=1,v=1",bad); send_file('f',"/dev/null","",bad);
    send_file('f',folder,"",bad); send_file('f',"/none","",bad); send_file('f',"a","",bad); send_file('f',"","",bad); send_file('t',path,"","OK"); CHECK(!access(path,F_OK)); /* not a name for this */
    char temporary[160]; snprintf(temporary,sizeof(temporary),"%s/tty-graphics-protocol-1",folder); put_file(temporary); send_file('f',temporary,"","OK"); CHECK(!access(temporary,F_OK)); send_file('t',temporary,"","OK"); CHECK(access(temporary,F_OK));
    CHECK(!symlink(path,temporary)); send_file('t',temporary,"","OK"); CHECK(access(temporary,F_OK) && !access(path,F_OK));
    const char *home=getenv("HOME"); /* not a folder for temporary files */
    if(home && !access(home,W_OK) && strncmp(home,"/tmp",4)) { snprintf(temporary,sizeof(temporary),"%s/tty-graphics-protocol-1",home); put_file(temporary); send_file('t',temporary,"","OK"); CHECK(!access(temporary,F_OK)); unlink(temporary); }
    for(int i=0;i<2;++i) {
        int fd=shm_open("/graphics-test",O_CREAT|O_RDWR,0600); CHECK(fd>=0 && write(fd,"abcdefghijkl",12)==12); close(fd); send_file('s',i?"graphics-test":"/graphics-test","","OK"); send_file('s',"/graphics-test","",bad);
    }
    CHECK(!mkfifo("/dev/shm/graphics-fifo",0600)); send_file('s',"/graphics-fifo","",bad); CHECK(!access("/dev/shm/graphics-fifo",F_OK)); unlink("/dev/shm/graphics-fifo"); /* does not wait, and leaves it */
    send_file('s',"/../tmp/a","",bad); send_file('s',"","",bad); unlink(path); rmdir(folder);
}

/* ---- animations. A terminal of 4x4 pixels, where a pixel is there or not. */
enum { SIDE=4, FRAMES=24 };
typedef struct { uint32_t frame[FRAMES][SIDE*SIDE]; unsigned count; uint64_t sent; } Film;
static void apply(Film *t, const KmImageStep *step, bool change) {
    if(step->kind==KM_STEP_REMOVE) { memmove(t->frame[step->frame-1],t->frame[step->frame],(t->count-step->frame)*sizeof(t->frame[0])); --t->count; return; }
    if(step->kind==KM_STEP_COMPOSE) {
        uint32_t from[SIDE*SIDE]; memcpy(from,t->frame[step->base-1],sizeof(from));
        for(unsigned y=0;y<step->height;++y) for(unsigned x=0;x<step->width;++x) { uint32_t p=from[(step->from_y+y)*SIDE+step->from_x+x]; if(step->replace || p>>24) t->frame[step->frame-1][(step->y+y)*SIDE+step->x+x]=p; }
        return;
    }
    unsigned at=step->kind==KM_STEP_ROOT?0:step->frame-1; bool fresh=(step->kind==KM_STEP_ROOT || step->fresh) && !change; uint32_t *to=t->frame[at];
    if(fresh) { ++t->count; CHECK_INT(t->count,at+1); for(int i=0;i<SIDE*SIDE;++i) to[i]=step->base?t->frame[step->base-1][i]:__builtin_bswap32(step->background); }
    size_t size=step->format==KM_PIXELS_RGB?3:4;
    for(unsigned y=0;y<step->height && step->y+y<SIDE;++y) for(unsigned x=0;x<step->width && step->x+x<SIDE;++x) {
        const uint8_t *p=step->data->bytes+(y*step->width+x)*size; uint32_t v=(uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(size==4?(uint32_t)p[3]<<24:0xff000000u);
        if(change || step->replace || step->kind==KM_STEP_ROOT || v>>24) to[(step->y+y)*SIDE+step->x+x]=v;
    }
}
/* What the terminal writer does. */
static void follow(Film *t, const KmImage *image) {
    for(size_t i=0;i<image->step_count;++i) { const KmImageStep *p=&image->steps[i]; if(p->serial<=t->sent) continue; apply(t,p,p->created<=t->sent); t->sent=p->serial; }
}
static bool same_film(const Film *a, const Film *b) {
    if(a->count!=b->count) return false;
    for(unsigned f=0;f<a->count;++f) for(int i=0;i<SIDE*SIDE;++i) { uint32_t x=a->frame[f][i],y=b->frame[f][i]; if(x!=y && (x>>24 || y>>24)) return false; }
    return true;
}
static void test_films(void) {
    size_t most=0; srand(5);
    for(int round=0;round<150;++round) {
        start(20,10,0); KmImages *images=km_images_of(s); KmImage *image=km_image_new(SIDE,SIDE); image->id=1; Film whole={0},behind={0}; bool simple=round%3==0;
        for(int step=0;step<400;++step) {
            KmGraphicsKeys k={0}; bool root=!step; unsigned kind=root || simple?9:(unsigned)rand()%12; char *wrong=NULL; KmImageStep mine={0};
            if(kind==0 && image->frames>1) { k.r=1+(unsigned)rand()%image->frames; mine=(KmImageStep){.kind=KM_STEP_REMOVE,.frame=k.r}; CHECK(km_frames_remove(images,image,k.r)); }
            else if(kind<4) {
                k.r=1+(unsigned)rand()%image->frames; k.c=1+(unsigned)rand()%image->frames; k.w=1+(unsigned)rand()%SIDE; k.h=1+(unsigned)rand()%SIDE; if(rand()%2) k.w=k.h=SIDE;
                k.x=(unsigned)rand()%(SIDE-k.w+1); k.y=(unsigned)rand()%(SIDE-k.h+1); k.X=(unsigned)rand()%(SIDE-k.w+1); k.Y=(unsigned)rand()%(SIDE-k.h+1); k.C=(unsigned)rand()%2;
                mine=(KmImageStep){.kind=KM_STEP_COMPOSE,.frame=k.c,.base=k.r,.x=k.x,.y=k.y,.from_x=k.X,.from_y=k.Y,.width=k.w,.height=k.h,.replace=k.C};
                wrong=km_frames_compose(images,image,&k);
            } else {
                bool rgb=rand()%2,full=root || rand()%3==0; unsigned w=full?SIDE:1+(unsigned)rand()%SIDE,h=full?SIDE:1+(unsigned)rand()%SIDE; uint8_t data[SIDE*SIDE*4]; size_t size=(size_t)w*h*(rgb?3:4);
                for(size_t i=0;i<size;++i) data[i]=(uint8_t)(rgb || i%4!=3?rand():rand()%2*255);
                k.x=full?0:(unsigned)rand()%SIDE; k.y=full?0:(unsigned)rand()%SIDE; k.X=(unsigned)rand()%2; k.Y=rand()%2?0xff00ffff:0; k.r=root || simple?1:(unsigned)rand()%(image->frames+1); if(!k.r && image->frames>=FRAMES-2) k.r=1;
                if(!k.r) k.c=(unsigned)rand()%(image->frames+1);
                KmImageStep d={.kind=root?KM_STEP_ROOT:KM_STEP_FRAME,.data=km_blob_new(data,size),.format=rgb?KM_PIXELS_RGB:KM_PIXELS_RGBA,.width=w,.height=h}; mine=d;
                if(root) { KmImageStep *first=km_image_add_step(image); uint64_t created=first->created; *first=d; first->created=first->serial=created; km_blob_ref(d.data); km_images_count(images,image,size,false,true); km_images_add(images,image); }
                else { mine.x=k.x; mine.y=k.y; mine.replace=k.X; mine.background=k.Y; mine.fresh=!k.r; mine.frame=k.r?k.r:image->frames+1; mine.base=k.c; wrong=km_frames_add(images,image,&k,&d); }
            }
            if(!wrong) apply(&whole,&mine,false);
            km_free(wrong); km_blob_unref(mine.data); if(image->step_count>most) most=image->step_count;
            if(rand()%4==0) { follow(&behind,image); CHECK(same_film(&whole,&behind)); }
            if(rand()%4==0) { Film late={0}; follow(&late,image); bool good=same_film(&whole,&late); CHECK(good); if(!good) { fprintf(stderr,"  round %d step %d\n",round,step); break; } }
        }
        if(simple) CHECK(image->step_count<=65);
    }
    fprintf(stderr,"# at most %zu steps of 400\n",most);
}

/* ---- nonsense. Everything has to fit together afterwards. */
static void check_all(void) {
    const KmImages *a=s->images; if(!a) return;
    size_t bytes=0,frames=0; unsigned placed=0;
    for(size_t i=0;i<a->images.count;++i) {
        const KmImage *image=a->images.items[i]; CHECK(!image->gone && image->step_count && image->frames); placed+=image->placed; size_t sum=0;
        for(size_t n=0;n<image->step_count;++n) if(image->steps[n].data) { sum+=image->steps[n].data->size; *(n?&frames:&bytes)+=image->steps[n].data->size; }
        CHECK_INT(image->bytes,sum);
    }
    CHECK_INT(placed,a->placement_count); CHECK_INT(a->bytes,bytes+km_buf_length(&a->upload.data)); CHECK_INT(a->frame_bytes,frames); CHECK(a->bytes<=km_graphics_limit);
    for(size_t i=0;i<a->placement_count;++i) { int64_t x,y; const KmPlacement *p=&a->placements[i]; CHECK(!p->image->gone && !p->dead && (!i || a->placements[i-1].place<p->place)); km_placement_position(a,p,&x,&y); }
}
/* The rows for the cursor can be many more than those of the image: it is gone before it was ever seen. */
static void test_scrolled_away(void) {
    static const char pixels[]="AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"; char text[256]; /* 1x19 */
    for(int history=0;history<2;++history) for(int kind=0;kind<3;++kind) {
        start(20,5,history?100:0); feed("\033[5;1H"); snprintf(text,sizeof(text),"\033_Ga=%c,f=24,s=1,v=19,X=9%s;%s\033\\",kind==2?'t':'T',kind?",i=5":"",pixels); feed(text);
        if(kind==2) feed("\033_Ga=p,i=5,X=9\033\\");
        CHECK_TEXT(answers(),kind==2?"\033_Gi=5;OK\033\\\033_Gi=5;OK\033\\":kind?"\033_Gi=5;OK\033\\":""); CHECK_INT(s->images->placement_count,history); CHECK_INT(s->images->images.count,kind || history); CHECK_INT(s->cy,4);
    }
}
static void test_random(void) {
    static const char *const other[]={"\033[2J","\033[3J","\033[5S","\033[3T","\033[2;5r","\033[r","\033[?1049h","\033[?1049l","\033c","\n\n\n\n","\033[H","\033M\033M","text and more text\r\n","\033[9;9H","\033[3L"};
    static const char keys[]="atfsvmoqiIpxywhXYcrCUzPQHVdSO"; km_graphics_limit=20000; km_graphics_total_limit=30000; srand(7);
    for(int round=0;round<60;++round) {
        start(30,12,round%2?50:0);
        for(int step=0;step<700;++step) {
            KmBuf b={0}; unsigned n=(unsigned)rand()%9; km_buf_add_string(&b,"\033_G");
            if(rand()%5==0) { km_buf_clear(&b); km_buf_add_string(&b,other[(size_t)rand()%KM_COUNT(other)]); km_vt_feed(vt,km_buf_data(&b),km_buf_length(&b)); km_buf_free(&b); continue; }
            unsigned w=1+(unsigned)rand()%40,h=1+(unsigned)rand()%30; int kind=rand()%9;
            if(kind<3) km_buf_printf(&b,"a=%c,f=24,s=%u,v=%u,i=%d",kind?'T':'t',w,h,rand()%9); else if(kind<5) km_buf_printf(&b,"a=p,i=%d,p=%d",rand()%9,rand()%5);
            else if(kind==5) km_buf_printf(&b,"a=f,f=24,s=%u,v=%u,i=%d",w%9+1,h%9+1,rand()%9); else if(kind==6) km_buf_printf(&b,"a=d,d=%c",keys[(size_t)rand()%(sizeof(keys)-1)]); else if(kind==7) km_buf_printf(&b,"a=c,i=%d,r=1,c=2",rand()%9); else km_buf_printf(&b,"q=0");
            while(n--) {
                static const long long numbers[]={0,1,2,3,4,5,7,30,-1,-3,4294967295ll,2147483647ll,-2147483648ll,4294967296ll,99999}; char key=keys[(size_t)rand()%(sizeof(keys)-1)]; if(strchr("svmfto",key) && rand()%8) continue;
                km_buf_printf(&b,",%c=",key); if(strchr("ato",key) || key=='d') km_buf_add_byte(&b,(uint8_t)"tTpdfaczqiIAxyrR"[rand()%16]); else km_buf_printf(&b,"%lld",numbers[(size_t)rand()%KM_COUNT(numbers)]);
            }
            size_t size=kind==5?(size_t)(w%9+1)*(h%9+1)*4:(size_t)w*h*4; if(rand()%9==0) { size=(size_t)rand()%999; if(rand()%2) km_buf_add_string(&b,",m=1"); }
            km_buf_add_byte(&b,';'); if(kind<3 || kind==5 || kind==8) for(size_t i=0;i<size;++i) km_buf_add_byte(&b,rand()%2000?'B':'!');
            km_buf_add_string(&b,"\033\\"); km_vt_feed(vt,km_buf_data(&b),km_buf_length(&b)); km_buf_free(&b); if(step%7==0) check_all();
        }
        check_all(); if(rand()%2) km_screen_resize(s,10+(unsigned)rand()%50,5+(unsigned)rand()%20,true); check_all(); answers();
    }
    stop(); CHECK_INT(km_graphics_total(),0); km_graphics_limit=(size_t)320<<20; km_graphics_total_limit=(size_t)1024<<20;
}
int main(void) { test_data(); test_recorded(); test_files(); test_films(); test_scrolled_away(); test_random(); stop(); km_buf_free(&replies); return test_result(); }
