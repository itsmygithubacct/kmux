/* SPDX-License-Identifier: MIT */
/* The data of images: base64, the size of a PNG, and files that a program names. */
#define _GNU_SOURCE
#include "graphics.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

bool km_base64_add(KmBuf *out, const char *text, size_t n) {
    uint32_t bits=0; unsigned count=0;
    while(n && text[n-1]=='=') --n;
    uint8_t *to=km_buf_reserve(out,n/4*3+3),*first=to;
    for(size_t i=0;i<n;++i) {
        char c=text[i]; int v=c>='A' && c<='Z'?c-'A':c>='a' && c<='z'?c-'a'+26:c>='0' && c<='9'?c-'0'+52:c=='+'?62:c=='/'?63:-1;
        if(v<0) return false;
        bits=bits<<6|(uint32_t)v;
        if(++count==4) { *to++=(uint8_t)(bits>>16); *to++=(uint8_t)(bits>>8); *to++=(uint8_t)bits; bits=count=0; }
    }
    if(count>1) { *to++=(uint8_t)(bits>>(count==2?4:10)); if(count==3) *to++=(uint8_t)(bits>>2); }
    out->end+=(size_t)(to-first); return true;
}

/* ---- the start of compressed data (RFC 1950 and 1951), only as much as the head of a PNG needs */
typedef struct { const uint8_t *in; size_t size,at; uint32_t held; unsigned count; bool ended; } Bits;
static unsigned take(Bits *b, unsigned n) { /* n<=16 */
    while(b->count<n) {
        if(b->at==b->size) { b->ended=true; return 0; }
        b->held|=(uint32_t)b->in[b->at++]<<b->count; b->count+=8;
    }
    unsigned v=b->held&((1u<<n)-1); b->held>>=n; b->count-=n; return v;
}
typedef struct { uint16_t count[16],symbol[288]; } Codes;
static void make_codes(Codes *c, const uint8_t *lengths, unsigned n) {
    uint16_t at[16]={0}; memset(c,0,sizeof(*c));
    for(unsigned i=0;i<n;++i) ++c->count[lengths[i]];
    c->count[0]=0;
    for(unsigned i=1;i<15;++i) at[i+1]=(uint16_t)(at[i]+c->count[i]);
    for(unsigned i=0;i<n;++i) if(lengths[i]) c->symbol[at[lengths[i]]++]=(uint16_t)i;
}
static int next_symbol(Bits *b, const Codes *c) {
    int code=0,first=0,index=0;
    for(unsigned length=1;length<16;++length) {
        code|=(int)take(b,1); if(b->ended) return -1;
        int count=c->count[length]; if(code-count<first) return c->symbol[index+code-first];
        index+=count; first=(first+count)<<1; code<<=1;
    }
    return -1;
}
static bool read_codes(Bits *b, Codes *letters, Codes *distances) {
    static const uint8_t order[19]={16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    uint8_t lengths[320]={0}; unsigned nl=take(b,5)+257,nd=take(b,5)+1,nc=take(b,4)+4,n=0; if(nl>286 || nd>30) return false;
    for(unsigned i=0;i<nc;++i) lengths[order[i]]=(uint8_t)take(b,3);
    make_codes(letters,lengths,19); memset(lengths,0,sizeof(lengths));
    while(n<nl+nd) {
        int s=next_symbol(b,letters); if(s<0) return false;
        if(s<16) { lengths[n++]=(uint8_t)s; continue; }
        if(s==16 && !n) return false;
        uint8_t value=s==16?lengths[n-1]:0; unsigned times=s==16?3+take(b,2):s==17?3+take(b,3):11+take(b,7);
        if(n+times>nl+nd) return false;
        while(times--) lengths[n++]=value;
    }
    make_codes(letters,lengths,nl); make_codes(distances,lengths+nl,nd); return !b->ended;
}
static size_t inflate_start(const uint8_t *in, size_t size, uint8_t *out, size_t most) {
    static const uint16_t base[29]={3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258},
        far[30]={1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    Bits b={.in=in,.size=size,.at=2}; size_t n=0; bool last=false; Codes letters,distances;
    while(!last && n<most && !b.ended) {
        last=take(&b,1); unsigned kind=take(&b,2);
        if(!kind) {
            b.held=b.count=0; if(b.size-b.at<4) return n;
            size_t length=(size_t)in[b.at]|(size_t)in[b.at+1]<<8; b.at+=4;
            for(;length && b.at<size && n<most;--length) out[n++]=in[b.at++];
            if(length) return n;
            continue;
        }
        if(kind==1) {
            uint8_t lengths[288]; for(unsigned i=0;i<288;++i) lengths[i]=i<144?8:i<256?9:i<280?7:8;
            make_codes(&letters,lengths,288); memset(lengths,5,30); make_codes(&distances,lengths,30);
        } else if(kind==3 || !read_codes(&b,&letters,&distances)) return n;
        while(n<most) {
            int s=next_symbol(&b,&letters); if(s<0 || s>285) return n;
            if(s<256) { out[n++]=(uint8_t)s; continue; }
            if(s==256) break;
            unsigned l=(unsigned)s-257,length=base[l]+(l<8 || l==28?0:take(&b,(l-4)/4)); int d=next_symbol(&b,&distances); if(d<0 || d>29) return n;
            size_t back=far[d]+(d<4?0:take(&b,(unsigned)(d-2)/2)); if(b.ended || back>n) return n;
            for(;length-- && n<most;++n) out[n]=out[n-back];
        }
    }
    return n;
}
bool km_zlib_starts(const uint8_t *p, size_t n) { return n>=6 && (p[0]&15)==8 && !((p[0]<<8|p[1])%31) && !(p[1]&32); }
bool km_png_size(const uint8_t *p, size_t n, bool compressed, unsigned *width, unsigned *height) {
    enum { HEAD=24 }; uint8_t head[HEAD];
    if(compressed) { if(!km_zlib_starts(p,n)) return false; n=inflate_start(p,n,head,HEAD); p=head; }
    if(n<HEAD || memcmp(p,"\211PNG\r\n\032\n\0\0\0\rIHDR",16)) return false;
    *width=(unsigned)p[16]<<24|(unsigned)p[17]<<16|(unsigned)p[18]<<8|p[19]; *height=(unsigned)p[20]<<24|(unsigned)p[21]<<16|(unsigned)p[22]<<8|p[23]; return true;
}

/* ---- files */
static bool below(const char *path, const char *folder) {
    size_t n=strlen(folder); while(n>1 && folder[n-1]=='/') --n;
    return n && !strncmp(path,folder,n) && path[n]=='/';
}
static bool is_sensitive(const char *path) {
    return below(path,"/proc") || below(path,"/sys") || (below(path,"/dev") && !below(path,"/dev/shm"));
}
/* The same, wherever they are mounted. */
static bool is_kernel(int fd) {
    enum { PROC=0x9fa0, SYSFS=0x62656572, DEBUG=0x64626720, TRACE=0x74726163, CGROUP=0x27e0eb, CGROUP2=0x63677270, SECURITY=0x73636673 };
    static const unsigned long kinds[]={PROC,SYSFS,DEBUG,TRACE,CGROUP,CGROUP2,SECURITY}; struct statfs fs;
    if(fstatfs(fd,&fs)) return true;
    for(size_t i=0;i<KM_COUNT(kinds);++i) if((unsigned long)fs.f_type==kinds[i]) return true;
    return false;
}
/* Only a file that says it is for this, in a folder for temporary files. A link itself goes, not what it leads to. */
static void remove_temporary(const char *path) {
    const char *slash=strrchr(path,'/'),*own=getenv("TMPDIR"); char folder[PATH_MAX],full[PATH_MAX],temporary[PATH_MAX];
    if(!slash || !strstr(path,"tty-graphics-protocol") || (size_t)(slash-path)>=sizeof(folder)) return;
    snprintf(folder,sizeof(folder),"%.*s",(int)(slash-path),path); if(!realpath(*folder?folder:"/",full)) return;
    if((size_t)snprintf(folder,sizeof(folder),"%s/",full)>=sizeof(folder)) return;
    if(below(folder,"/tmp") || below(folder,"/var/tmp") || below(folder,"/dev/shm") || (own && *own=='/' && realpath(own,temporary) && strcmp(temporary,"/") && below(folder,temporary))) unlink(path);
}
static int open_file(const char *path) {
    char full[PATH_MAX]; struct stat before,now;
    /* Looked at first, since to open something can already do something. */
    if(*path!='/' || !realpath(path,full) || is_sensitive(full) || lstat(full,&before) || !S_ISREG(before.st_mode)) return -1;
    int fd=open(full,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_NOCTTY|O_CLOEXEC); if(fd<0) return -1;
    if(fstat(fd,&now) || !S_ISREG(now.st_mode) || now.st_dev!=before.st_dev || now.st_ino!=before.st_ino || is_kernel(fd)) { close(fd); return -1; }
    return fd;
}
bool km_graphics_read_file(char medium, const char *path, size_t offset, size_t size, size_t most, KmBuf *out) {
    int fd; struct stat st; char name[NAME_MAX+2]; bool good=false,regular;
    if(medium=='s') {
        while(*path=='/') ++path;
        if(!*path || strchr(path,'/') || strlen(path)>=NAME_MAX) return false;
        snprintf(name,sizeof(name),"/%s",path); fd=shm_open(name,O_RDONLY|O_NONBLOCK|O_CLOEXEC,0); /* anybody can make a FIFO there, and to open it would wait */
    } else fd=open_file(path);
    if(fd<0) return false;
    regular=!fstat(fd,&st) && S_ISREG(st.st_mode);
    if(regular && st.st_size>=0 && (uint64_t)st.st_size>offset) {
        uint64_t there=(uint64_t)st.st_size-offset; good=size<=there;
        if(!size) { size=there>most?most:(size_t)there; good=true; }
        if(size>most) good=false;
        if(good) {
            uint8_t *to=km_buf_reserve(out,size); size_t got=0;
            while(got<size) {
                ssize_t n=pread(fd,to+got,size-got,(off_t)(offset+got));
                if(n<0 && errno==EINTR) continue;
                if(n<=0) break;
                got+=(size_t)n;
            }
            good=got==size; if(good) out->end+=got;
        }
    }
    close(fd);
    if(!regular) return false;
    if(medium=='s') shm_unlink(name); else if(medium=='t') remove_temporary(path);
    return good;
}
