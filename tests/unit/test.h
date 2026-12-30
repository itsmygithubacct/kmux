/* SPDX-License-Identifier: MIT */
#ifndef KMUX_TEST_H
#define KMUX_TEST_H
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* A failed check is reported and counted, and the test goes on. End main with
 * return test_result(); */
static int test_failures,test_checks;
#define CHECK(condition) do { ++test_checks; if(!(condition)) { ++test_failures; \
    fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#condition); } } while(0)
#define CHECK_INT(actual,expected) do { long long a_=(long long)(actual),e_=(long long)(expected); \
    ++test_checks; if(a_!=e_) { ++test_failures; \
    fprintf(stderr,"FAIL %s:%d: %s is %lld, expected %lld\n",__FILE__,__LINE__,#actual,a_,e_); } } while(0)
#define CHECK_TEXT(actual,expected) do { const char *a_=(actual),*e_=(expected); ++test_checks; \
    if(!a_ || !e_ || strcmp(a_,e_)) { if(a_ || e_) { ++test_failures; \
    fprintf(stderr,"FAIL %s:%d: %s\n  is       \"%s\"\n  expected \"%s\"\n",__FILE__,__LINE__,#actual, \
            a_?a_:"(null)",e_?e_:"(null)"); } } } while(0)
static inline int test_result(void) {
    printf("%d checks, %d failed\n",test_checks,test_failures);
    return test_failures?1:0;
}
#endif
