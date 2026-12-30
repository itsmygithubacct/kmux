/* SPDX-License-Identifier: MIT */
#ifndef KMUX_TEST_CASES_H
#define KMUX_TEST_CASES_H
/* Cases recorded from the real tmux, see tests/record.py. */
#include "base.h"
#include "test.h"
static inline char *case_unescape(const char *s, size_t n, size_t *length) {
    KmBuf out={0};
    for(size_t i=0;i<n;++i) {
        if(s[i]!='\\' || i+1==n) { km_buf_add_byte(&out,(uint8_t)s[i]); continue; }
        if(s[++i]=='z') continue;
        if(s[i]=='x' && i+2<n) {
            char hex[3]={s[i+1],s[i+2],0};
            km_buf_add_byte(&out,(uint8_t)strtoul(hex,NULL,16)); i+=2;
        } else km_buf_add_byte(&out,(uint8_t)(s[i]=='n'?'\n':s[i]=='t'?'\t':s[i]));
    }
    *length=km_buf_length(&out);
    return km_buf_take(&out);
}
/* Calls run for each case and compares what it returns, which is freed. */
static inline void run_cases(const char *path, char *(*run)(const char *input, size_t length)) {
    FILE *file=fopen(path,"r"); char *line=NULL; size_t size=0; ssize_t n;
    CHECK(file!=NULL);
    if(!file) return;
    for(unsigned number=1;(n=getline(&line,&size,file))>0;++number) {
        char *tab=strchr(line,'\t');
        if(!strncmp(line,"# ",2) || !strncmp(line,"#!",2) || *line=='\n') continue;
        if(line[n-1]=='\n') line[--n]=0;
        if(!tab) { fprintf(stderr,"%s:%u: no result recorded\n",path,number); ++test_failures; continue; }
        size_t input_length,length;
        char *input=case_unescape(line,(size_t)(tab-line),&input_length);
        char *expected=case_unescape(tab+1,(size_t)(line+n-tab-1),&length),*actual=run(input,input_length);
        ++test_checks;
        if(strcmp(actual,expected)) {
            ++test_failures;
            fprintf(stderr,"FAIL %s:%u: %.*s\n  is       \"%s\"\n  expected \"%s\"\n",path,number,(int)(tab-line),line,actual,expected);
        }
        km_free(input); km_free(expected); km_free(actual);
    }
    free(line); fclose(file);
}
#endif
