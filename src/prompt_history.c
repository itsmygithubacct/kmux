/* SPDX-License-Identifier: MIT */
/* What was typed at prompts, and the user's file for it. */
#define _GNU_SOURCE
#include "prompt.h"
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { FILE_MAX=64*1024*1024 };
static KmStrings lines[KM_PROMPT_TYPES];
static size_t added[KM_PROMPT_TYPES]; /* since the file was read */
/* The file whose lines are in memory. Only this one may be written, and only if it is still the same. */
static struct { char *path; bool exists; struct stat st; } known;

size_t km_prompt_history_count(KmPromptType type) { return type<KM_PROMPT_TYPES?lines[type].count:0; }
const char *km_prompt_history_line(KmPromptType type, size_t i) { return i<km_prompt_history_count(type)?lines[type].items[i]:NULL; }
void km_prompt_history_clear(KmPromptType type) { if(type<KM_PROMPT_TYPES) km_strings_free(&lines[type]); }
static void drop(KmStrings *l, size_t n) {
    for(size_t i=0;i<n;++i) km_free(l->items[i]);
    l->count-=n; memmove(l->items,l->items+n,(l->count+1)*sizeof(*l->items));
}
void km_prompt_history_add(KmPromptType type, const char *line) {
    if(type>=KM_PROMPT_TYPES) return;
    KmStrings *l=&lines[type]; size_t limit=(size_t)km_options_number(km_server.options,"prompt-history-limit");
    if(!l->count || strcmp(l->items[l->count-1],line)) { km_strings_add(l,line); ++added[type]; }
    if(l->count>limit) drop(l,l->count-limit); /* the limit may have become smaller */
}

/* ---- The file */
static char *file_path(void) {
    const char *name=km_options_string(km_server.options,"history-file"),*home=getenv("HOME");
    if(*name=='/') return km_strdup(name);
    if(strncmp(name,"~/",2)) return NULL;
    if(!home || !*home) { const struct passwd *user=getpwuid(getuid()); home=user?user->pw_dir:NULL; }
    return home?km_printf("%s%s",home,name+1):NULL;
}
static void add_from_file(char *line) {
    char *colon=strchr(line,':'); KmPromptType type=KM_PROMPT_INVALID;
    if(colon) { *colon=0; type=km_prompt_type(line); *colon=':'; }
    /* Files of old versions have commands only, without the type. */
    if(type==KM_PROMPT_INVALID) km_prompt_history_add(KM_PROMPT_COMMAND,line); else km_prompt_history_add(type,colon+1);
}
/* All of a plain file, or false with errno. A pipe must not block the server. */
static bool read_all(int fd, struct stat *st, KmBuf *out) {
    if(fstat(fd,st)<0) return false;
    if(!S_ISREG(st->st_mode)) { errno=EINVAL; return false; }
    for(;;) {
        ssize_t n=read(fd,km_buf_reserve(out,65536),65536);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) return !n;
        out->end+=(size_t)n; if(km_buf_length(out)>FILE_MAX) { errno=EFBIG; return false; }
    }
}
static void forget(void) { km_free(known.path); memset(&known,0,sizeof(known)); }
void km_prompt_history_load(void) {
    forget(); memset(added,0,sizeof(added));
    char *path=file_path(); if(!path) return;
    KmBuf text={0}; bool good=false; int fd=open(path,O_RDONLY|O_CLOEXEC|O_NONBLOCK|O_NOCTTY);
    if(fd>=0) {
        known.exists=true; good=read_all(fd,&known.st,&text); int error=errno; close(fd); errno=error;
        if(good && km_buf_length(&text) && memchr(km_buf_data(&text),0,km_buf_length(&text))) { good=false; errno=EILSEQ; } /* not text */
    } else good=errno==ENOENT;
    if(good) {
        size_t n=km_buf_length(&text); char *line=km_buf_string(&text);
        for(char *end=line+n,*next;line<end;line=next) {
            next=memchr(line,'\n',(size_t)(end-line)); if(next) *next++=0; else next=end;
            add_from_file(line);
        }
        known.path=path;
    } else { km_log("history: %s: %s",path,strerror(errno)); km_free(path); forget(); }
    memset(added,0,sizeof(added)); km_buf_free(&text);
}
/* False if it is another file than the one that was read, or has changed since. */
static bool is_known(const char *path) {
    struct stat st; if(!known.path || strcmp(path,known.path)) return false;
    if(stat(path,&st)<0) return errno==ENOENT;
    return known.exists && st.st_dev==known.st.st_dev && st.st_ino==known.st.st_ino && st.st_size==known.st.st_size &&
           st.st_mtim.tv_sec==known.st.st_mtim.tv_sec && st.st_mtim.tv_nsec==known.st.st_mtim.tv_nsec;
}
/* Another server may have written the file meanwhile, or the option names another file now. Reads that
 * and puts the lines that are new here after it. False if there is nothing to write, or it cannot be read. */
static bool merge(void) {
    KmStrings own[KM_PROMPT_TYPES]={0}; bool any=false;
    for(int type=0;type<KM_PROMPT_TYPES;++type) {
        KmStrings *l=&lines[type]; size_t n=added[type]<l->count?added[type]:l->count;
        for(size_t i=l->count-n;i<l->count;++i) { km_strings_add(&own[type],l->items[i]); any=true; }
    }
    if(any) {
        for(int type=0;type<KM_PROMPT_TYPES;++type) km_prompt_history_clear((KmPromptType)type);
        km_prompt_history_load();
    }
    for(int type=0;type<KM_PROMPT_TYPES;++type) {
        for(size_t i=0;i<own[type].count;++i) km_prompt_history_add((KmPromptType)type,own[type].items[i]);
        km_strings_free(&own[type]);
    }
    return any && known.path;
}
static bool write_all(int fd, const KmBuf *text) {
    const uint8_t *p=km_buf_data(text); size_t left=km_buf_length(text);
    while(left) {
        ssize_t n=write(fd,p,left);
        if(n>0) { p+=n; left-=(size_t)n; } else if(n<0 && errno!=EINTR) return false;
    }
    return true;
}
/* Writes a new file and puts it in the place of the old one, so that there is a whole file at any time. */
static bool replace(const char *path, const KmBuf *text) {
    struct stat old; bool exists=!stat(path,&old); if(exists && !S_ISREG(old.st_mode)) { errno=EINVAL; return false; }
    if(!exists && errno!=ENOENT) return false;
    char *made=km_printf("%s.XXXXXX",path); int fd=mkostemp(made,O_CLOEXEC); if(fd<0) { km_free(made); return false; }
    bool good=(!exists || !fchmod(fd,old.st_mode&0777)) && write_all(fd,text) && !fsync(fd); int error=errno;
    if(close(fd)<0 && good) { good=false; error=errno; }
    if(good && rename(made,path)<0) { good=false; error=errno; }
    if(!good) unlink(made);
    km_free(made); errno=error; return good;
}
void km_prompt_history_save(void) {
    char *path=file_path(); if(!path) return;
    if(!is_known(path) && !merge()) { km_free(path); return; }
    /* A link stays a link to the file it names. */
    struct stat st; bool link=!lstat(path,&st) && S_ISLNK(st.st_mode);
    char *real=link?realpath(path,NULL):NULL; KmBuf text={0};
    for(int type=0;type<KM_PROMPT_TYPES;++type) for(size_t i=0;i<lines[type].count;++i)
        km_buf_printf(&text,"%s:%s\n",km_prompt_type_name((KmPromptType)type),lines[type].items[i]);
    if((link && !real) || !replace(real?real:path,&text)) km_log("history: %s: %s",path,strerror(errno));
    km_buf_free(&text); free(real); km_free(path);
}
