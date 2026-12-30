/* SPDX-License-Identifier: MIT */
#include "environ.h"
#include "test.h"

static void add(void *data, const char *name, const char *value, bool hidden) { km_buf_printf(data,"%s%s%s%s;",hidden?"h ":"",name,value?"=":" unset",value?value:""); }
static void check(const KmEnviron *e, const char *expected) {
    KmBuf out={0}; km_environ_each(e,add,&out); char *text=km_buf_take(&out); CHECK_TEXT(text?text:"",expected); km_free(text);
}
static void check_vector(const KmEnviron *e, const char *expected) {
    KmBuf out={0}; char **all=km_environ_vector(e);
    for(char **p=all;*p;++p) { km_buf_printf(&out,"%s;",*p); km_free(*p); }
    km_free(all); char *text=km_buf_take(&out); CHECK_TEXT(text?text:"",expected); km_free(text);
}
int main(void) {
    KmEnviron *e=km_environ_new(),*other=km_environ_new(); const char *value; bool hidden;
    check(e,""); check_vector(e,""); CHECK(!km_environ_get(e,"A")); km_environ_remove(e,"A");
    km_environ_set(e,"B","2",false); km_environ_put(e,"A=1=1",false); km_environ_put(e,"C=",true); km_environ_put(e,"none",false); km_environ_put(e,"=x",false);
    check(e,"A=1=1;B=2;h C=;"); check_vector(e,"A=1=1;B=2;"); /* hidden ones are not for programs */
    CHECK(km_environ_find(e,"C",&value,&hidden) && hidden); CHECK_TEXT(value,"");
    km_environ_set(e,"B",km_environ_get(e,"B"),false); CHECK_TEXT(km_environ_get(e,"B"),"2"); /* its own old value */
    /* Unset is not the same as absent. */
    km_environ_clear(e,"B"); CHECK(!km_environ_get(e,"B")); CHECK(km_environ_find(e,"B",&value,&hidden) && !value && !hidden); check_vector(e,"A=1=1;");
    km_environ_set(other,"A","other",false); km_environ_set(other,"B","other",false); km_environ_set(other,"Z","26",false); km_environ_copy(e,other);
    check(other,"A=1=1;B unset;h C=;Z=26;");
    km_environ_remove(e,"A"); check(e,"B unset;h C=;");

    /* update-environment: a name that the client does not have is recorded as unset, a pattern only if nothing matches it. */
    KmEnviron *client=km_environ_new(); km_environ_set(client,"SSH_A","a",false); km_environ_set(client,"SSH_B","b",false); km_environ_set(client,"DISPLAY",":1",false); km_environ_set(client,"SECRET","s",false);
    KmEnviron *session=km_environ_new(); km_environ_set(session,"OLD","kept",false); km_environ_set(session,"DISPLAY",":0",false); km_environ_set(session,"GONE","g",false);
    km_environ_update((const char *const []){"DISPLAY","GONE","SSH_*"},3,client,session);
    check(session,"DISPLAY=:1;GONE unset;OLD=kept;SSH_A=a;SSH_B=b;");

    /* Many, in no order. */
    KmEnviron *many=km_environ_new(); char name[16]; unsigned found=0;
    for(unsigned i=0;i<1000;++i) { snprintf(name,sizeof(name),"V%03u",i*7919%1000); km_environ_set(many,name,name+1,false); }
    for(unsigned i=0;i<1000;++i) { snprintf(name,sizeof(name),"V%03u",i); const char *v=km_environ_get(many,name); found+=v && !strcmp(v,name+1); if(i&1) km_environ_remove(many,name); }
    CHECK_INT(found,1000); found=0; char **all=km_environ_vector(many); for(char **p=all;*p;++p) { found+=!p[1] || strcmp(*p,p[1])<0; } for(char **p=all;*p;++p) km_free(*p); km_free(all); CHECK_INT(found,500);
    km_environ_free(many); km_environ_free(session); km_environ_free(client); km_environ_free(other); km_environ_free(e); km_environ_free(NULL);
    return test_result();
}
