/* SPDX-License-Identifier: MIT */
#include "keys.h"
#include "screen.h"
#include "test.h"
#include "keys_data.h"
#include "keys_regress_data.h"

/* The bytes as text, with 0 shown as \377 like in the recorded data. */
static const char *sent(KmBuf *b) {
    for(size_t i=0;i<km_buf_length(b);++i) if(!km_buf_data(b)[i]) km_buf_data(b)[i]=0xff;
    return km_buf_string(b);
}
static const char *visible(const char *s) {
    static char out[2][256]; static int turn; char *p=out[turn^=1],*start=p;
    for(;*s && p<start+250;++s) if((unsigned char)*s<32 || *s==127) p+=sprintf(p,"\\%03o",*s); else *p++=*s;
    *p=0; return start;
}
static void check_sent(const char *mode, const char *key, KmBuf *b, const char *expected) {
    ++test_checks;
    if(!strcmp(sent(b),expected)) return;
    ++test_failures;
    fprintf(stderr,"FAIL %s %s: \"%s\"",mode,key,visible(sent(b))); fprintf(stderr,", expected \"%s\"\n",visible(expected));
}
static void check_mouse(KmMouse m, unsigned x, unsigned y, uint32_t mode, const char *expected) {
    KmBuf b={0}; km_mouse_encode(&b,&m,x,y,mode); check_sent("mouse","",&b,expected); km_buf_free(&b);
}

/* The first line of what was sent, as cat -tv shows it. */
static const char *shown(const KmBuf *b) {
    static char text[128]; size_t n=0;
    for(size_t i=0;i<km_buf_length(b) && n<sizeof(text)-3;++i) {
        uint8_t c=km_buf_data(b)[i];
        if(c=='\n') break;
        if(c<' ' || c==0x7f) { text[n++]='^'; c^=0x40; }
        text[n++]=(char)c;
    }
    text[n]=0; return text;
}
static void test_regress(void) {
    KmBuf b={0};
    for(size_t i=0;i<KM_COUNT(regress_keys);++i) {
        KmKeyTarget target={.mode=regress_keys[i].extended?KM_MODE_KEYS_EXTENDED:0,.backspace=0x7f};
        KmKey key=km_key_parse(regress_keys[i].key);
        CHECK(key!=KM_KEY_UNKNOWN); km_buf_clear(&b); CHECK(km_key_encode(&b,key,&target));
        if(strcmp(shown(&b),regress_keys[i].shown)) fprintf(stderr,"key %s\n",regress_keys[i].key);
        CHECK_TEXT(shown(&b),regress_keys[i].shown);
    }
    km_buf_free(&b);
}

int main(void) {
    KmBuf b={0};
    test_regress();
    for(size_t i=0;i<KM_COUNT(key_names);++i) {
        KmKey key=km_key_parse(key_names[i][0]);
        /* bind-key refuses None and Unknown alike. */
        if(!key_names[i][1]) { if(key!=KM_KEY_UNKNOWN && key!=KM_KEY_NONE) CHECK_TEXT(key_names[i][0],"unknown"); }
        else CHECK_TEXT(km_key_name(key,false),key_names[i][1]);
    }
    CHECK_INT(km_key_parse("C-;"),(KmKey)';'|KM_KEY_CTRL);
    for(size_t i=1;i<KM_COUNT(key_order);++i)
        if((km_key_parse(key_order[i-1])&~KM_KEY_FLAGS)>=(km_key_parse(key_order[i])&~KM_KEY_FLAGS))
            CHECK_TEXT(key_order[i-1],key_order[i]);
    CHECK_TEXT(km_key_name(KM_KEY_UP|KM_KEY_CURSOR|KM_KEY_META|KM_KEY_IMPLIED_META,true),"M-Up[CI]");
    CHECK_TEXT(km_key_name('q'|KM_KEY_LITERAL,true),"q[L]");
    CHECK_TEXT(km_key_name(KM_KEY_FOCUS_IN,false),"FocusIn");
    CHECK_TEXT(km_key_name(KM_KEY_MOUSE_CODE(KM_MOUSE_MOVE,KM_AT_STATUS_LEFT,0),false),"MouseMoveStatusLeft");
    CHECK_TEXT(km_key_name(KM_KEY_BYTE(0xe9),false),"");
    /* No code can run past the buffer. */
    for(int i=0;i<64;++i) CHECK(strlen(km_key_name((KmKey)-1>>i,true))<64);

    for(size_t m=0;m<KM_COUNT(key_modes);++m) {
        KmKeyTarget target={.extended_format=key_modes[m].format,.backspace=0x7f};
        if(!strncmp(key_modes[m].mode,"ext1",4)) target.mode|=KM_MODE_KEYS_EXTENDED;
        if(!strncmp(key_modes[m].mode,"ext2",4)) target.mode|=KM_MODE_KEYS_EXTENDED_2;
        if(strstr(key_modes[m].mode,"app")) target.mode|=KM_MODE_KCURSOR|KM_MODE_KKEYPAD;
        for(size_t i=0;i<KM_COUNT(sent_keys);++i) {
            KmKey key=km_key_parse(sent_keys[i]);
            km_buf_clear(&b);
            /* send-keys types a name it does not know and a key that cannot be sent. */
            if(key==KM_KEY_UNKNOWN || !km_key_encode(&b,key,&target)) km_buf_add_string(&b,sent_keys[i]);
            check_sent(key_modes[m].mode,sent_keys[i],&b,key_modes[m].sent[i]);
        }
    }
    /* The backspace option. */
    static const struct { const char *option,*sent; } backspace[]={{"C-h","\b"},{"C-?","\177"},{"^H","\b"},{"x","x"},{"M-x",""},{"C-_","\037"}};
    for(size_t i=0;i<KM_COUNT(backspace);++i) {
        KmKeyTarget target={.backspace=km_key_parse(backspace[i].option)};
        km_buf_clear(&b); km_key_encode(&b,KM_KEY_BACKSPACE,&target); check_sent("backspace",backspace[i].option,&b,backspace[i].sent);
    }
    /* Paste marks only for a program that asked. */
    KmKeyTarget paste={.backspace=0x7f}; km_buf_clear(&b);
    km_key_encode(&b,KM_KEY_PASTE_START|KM_KEY_IMPLIED_META,&paste); CHECK_INT(km_buf_length(&b),0);
    paste.mode=KM_MODE_BRACKETPASTE;
    km_key_encode(&b,KM_KEY_PASTE_START|KM_KEY_IMPLIED_META,&paste); km_key_encode(&b,KM_KEY_PASTE_END,&paste);
    check_sent("paste","",&b,"\033[200~\033[201~");
    /* Keys from a terminal: a leading escape stays outside unless it belongs to the sequence. */
    km_buf_clear(&b); km_key_encode(&b,KM_KEY_UP|KM_KEY_CURSOR|KM_KEY_META,&(KmKeyTarget){.mode=KM_MODE_KCURSOR});
    check_sent("escape","Up",&b,"\033\033OA");
    km_buf_clear(&b); km_key_encode(&b,'x'|KM_KEY_LITERAL|KM_KEY_CTRL,&(KmKeyTarget){0}); check_sent("literal","x",&b,"x");
    km_buf_clear(&b); km_key_encode(&b,KM_KEY_BYTE(0xe9),&(KmKeyTarget){0}); CHECK_INT(km_buf_length(&b),0);

    uint32_t press=KM_MODE_MOUSE_STANDARD,drag=KM_MODE_MOUSE_BUTTON,all=KM_MODE_MOUSE_ALL;
    KmMouse down={.valid=true,.sgr=true},up={.valid=true,.sgr=true,.release=true},move={.valid=true,.sgr=true,.button=35};
    KmMouse dragging={.valid=true,.sgr=true,.button=32},old_move={.valid=true,.button=35,.last_button=3};
    check_mouse(down,4,5,0,""); check_mouse(down,4,5,KM_MODE_MOUSE_SGR,"");
    check_mouse(down,4,5,press,"\033[M %&"); check_mouse(down,4,5,press|KM_MODE_MOUSE_SGR,"\033[<0;5;6M");
    check_mouse(up,4,5,press,"\033[M#%&"); check_mouse(up,4,5,press|KM_MODE_MOUSE_SGR,"\033[<0;5;6m");
    check_mouse(dragging,4,5,press|KM_MODE_MOUSE_SGR,""); check_mouse(dragging,4,5,drag|KM_MODE_MOUSE_SGR,"\033[<32;5;6M");
    check_mouse(move,4,5,drag|KM_MODE_MOUSE_SGR,""); check_mouse(move,4,5,all|KM_MODE_MOUSE_SGR,"\033[<35;5;6M");
    check_mouse(old_move,4,5,drag,""); check_mouse(old_move,4,5,all|KM_MODE_MOUSE_SGR,"\033[MC%&");
    check_mouse(down,300,400,press,"\033[M \377\377");
    check_mouse(down,94,300,press|KM_MODE_MOUSE_UTF8,"\033[M \177\305\215"); check_mouse(down,3000,0,press|KM_MODE_MOUSE_UTF8,"");
    km_buf_free(&b);
    return test_result();
}
