/* SPDX-License-Identifier: MIT */
#include "links.h"
#include "test.h"
int main(void) {
    KmLinks *a=km_links_new(),*b=km_links_new(); const char *uri,*id,*external;
    CHECK_INT(km_links_put(a,"http://a/","x"),1); CHECK_INT(km_links_put(a,"http://a/","x"),1);
    CHECK_INT(km_links_put(a,"http://a/","y"),2); CHECK_INT(km_links_put(a,"http://b/","x"),3);
    CHECK_INT(km_links_put(a,"http://a/",""),4); CHECK_INT(km_links_put(a,"http://a/",NULL),5); /* never the same */
    CHECK_INT(km_links_put(b,"b\x01\xC3\xA9","i\nd"),1);
    CHECK(km_links_get(a,3,&uri,&id,&external)); CHECK_TEXT(uri,"http://b/"); CHECK_TEXT(id,"x"); CHECK_TEXT(external,"tmux3");
    CHECK(km_links_get(b,1,&uri,&id,&external)); CHECK_TEXT(uri,"b\\001\xC3\xA9"); CHECK_TEXT(id,"i\nd"); CHECK_TEXT(external,"tmux6");
    CHECK(!km_links_get(a,0,&uri,NULL,NULL)); CHECK(!km_links_get(a,6,NULL,NULL,NULL)); CHECK(!km_links_get(NULL,1,NULL,NULL,NULL));
    char longest[1027]; memset(longest,'u',sizeof(longest)); longest[1025]=0;
    CHECK_INT(km_links_put(a,longest,""),0); longest[1024]=0; CHECK_INT(km_links_put(a,longest,""),6);
    /* The oldest go first, whichever table they are in. */
    for(int i=0;i<4992;++i) km_links_put(b,"n",i&1?"":"same");
    CHECK(km_links_get(a,3,NULL,NULL,NULL)); CHECK_INT(km_links_put(b,"n","same"),2);
    for(int i=0;i<2498;++i) km_links_put(b,"n","");
    CHECK(!km_links_get(a,1,NULL,NULL,NULL)); CHECK(km_links_get(a,4,NULL,NULL,NULL));
    CHECK_INT(km_links_put(a,"http://a/","x"),7);
    KmLinks *shared=km_links_ref(a); km_links_free(a); CHECK(km_links_get(shared,7,&uri,NULL,NULL)); CHECK_TEXT(uri,"http://a/");
    km_links_reset(shared); CHECK(!km_links_get(shared,7,NULL,NULL,NULL)); CHECK_INT(km_links_put(shared,"z","z"),8);
    km_links_free(shared); km_links_free(b); km_links_free(NULL);
    return test_result();
}
