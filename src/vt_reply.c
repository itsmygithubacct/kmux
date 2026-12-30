/* SPDX-License-Identifier: MIT */
/* Answers to a program's questions. Some have to come from a client's terminal, and later
 * ones wait for those, because programs expect answers in the order they asked. */
#include "vt_state.h"
#include <stdio.h>
#include <string.h>

enum { WAIT_MS=500, CHECK_MS=100, REQUESTS_MAX=4096 };

static void send(KmVt *vt, const char *text, size_t n) { if(vt->host.reply && n) vt->host.reply(vt->data,text,n); }
static void remove_first(KmVt *vt) {
    VtRequest *r=vt->requests; vt->requests=r->next; --vt->request_count;
    if(!vt->requests) vt->requests_end=&vt->requests;
    km_free(r->text); km_free(r);
}
void vt_drop_requests(KmVt *vt) { while(vt->requests) remove_first(vt); km_timer_stop(&vt->request_timer); }
/* Send what no longer has to wait. */
static void flush(KmVt *vt) {
    while(vt->requests && vt->requests->type==VT_REPLY) { send(vt,vt->requests->text,strlen(vt->requests->text)); remove_first(vt); }
    if(!vt->requests) km_timer_stop(&vt->request_timer);
}
static void check_requests(void *data) {
    KmVt *vt=data; uint64_t now=km_now_ms();
    while(vt->requests && (vt->requests->type==VT_REPLY || vt->requests->time+WAIT_MS<now)) {
        if(vt->requests->type==VT_REPLY) flush(vt); else remove_first(vt);
    }
    if(vt->requests) km_timer_start(&vt->request_timer,CHECK_MS,check_requests,vt);
}
static VtRequest *add_request(KmVt *vt, int type) {
    if(vt->request_count>=REQUESTS_MAX) return NULL;
    VtRequest *r=km_alloc(sizeof(*r)); r->type=type; r->time=km_now_ms();
    if(!vt->requests) vt->requests_end=&vt->requests;
    *vt->requests_end=r; vt->requests_end=&r->next;
    if(!vt->request_count++) km_timer_start(&vt->request_timer,CHECK_MS,check_requests,vt);
    return r;
}
void vt_reply(KmVt *vt, const char *format, ...) {
    va_list args; va_start(args,format); char *text=km_vprintf(format,args); va_end(args);
    if(!vt->requests) { send(vt,text,strlen(text)); km_free(text); return; }
    VtRequest *r=add_request(vt,VT_REPLY);
    if(r) r->text=text; else km_free(text);
}

static const char *end_of(bool bel) { return bel?"\007":"\033\\"; }
static char *colour_text(const char *what, unsigned index, int32_t colour, bool bel) {
    if(colour!=KM_COLOUR_NONE) colour=km_colour_to_rgb(colour);
    if(colour==KM_COLOUR_NONE) return NULL;
    unsigned r=(unsigned)colour>>16&0xFF,g=(unsigned)colour>>8&0xFF,b=(unsigned)colour&0xFF; char code[16];
    if(!strcmp(what,"palette")) snprintf(code,sizeof(code),"4;%u",index);
    else snprintf(code,sizeof(code),"%s",!strcmp(what,"fg")?"10":!strcmp(what,"bg")?"11":"12");
    return km_printf("\033]%s;rgb:%02x%02x/%02x%02x/%02x%02x%s",code,r,r,g,g,b,b,end_of(bel));
}
void km_vt_send_colour(KmVt *vt, const char *what, unsigned index, int32_t colour, bool bel) {
    char *text=colour_text(what,index,colour,bel);
    if(text) vt_reply(vt,"%s",text);
    km_free(text);
}
void km_vt_send_theme(KmVt *vt, bool light) { send(vt,light?"\033[?997;2n":"\033[?997;1n",9); }
void km_vt_send_clipboard(KmVt *vt, char target, const void *bytes, size_t n, bool bel) {
    static const char letters[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    KmBuf out={0}; const uint8_t *p=bytes;
    km_buf_add_string(&out,"\033]52;"); if(target) km_buf_add_byte(&out,(uint8_t)target);
    km_buf_add_byte(&out,';');
    for(size_t i=0;i<n;i+=3) {
        unsigned have=n-i<3?(unsigned)(n-i):3;
        unsigned v=(unsigned)p[i]<<16|(have>1?(unsigned)p[i+1]<<8:0)|(have>2?p[i+2]:0u);
        char four[4]={letters[v>>18],letters[v>>12&63],have>1?letters[v>>6&63]:'=',have>2?letters[v&63]:'='};
        km_buf_add(&out,four,4);
    }
    km_buf_add_string(&out,end_of(bel));
    send(vt,(const char *)km_buf_data(&out),km_buf_length(&out)); km_buf_free(&out);
}

void km_vt_wait_palette(KmVt *vt, unsigned index, bool bel) {
    VtRequest *r=add_request(vt,VT_ASK_PALETTE); if(r) { r->index=index; r->bel=bel; }
}
void km_vt_wait_clipboard(KmVt *vt, bool bel) { VtRequest *r=add_request(vt,VT_ASK_CLIPBOARD); if(r) r->bel=bel; }
/* An answer also shows that nothing will come for the questions before it. Returns with
 * the one it is for at the front, or false. */
static bool find(KmVt *vt, int type, unsigned index) {
    const VtRequest *r=vt->requests;
    while(r && (r->type!=(unsigned)type || r->index!=index)) r=r->next;
    if(!r) return false;
    while(vt->requests!=r) { flush(vt); if(vt->requests!=r) remove_first(vt); }
    return true;
}
void km_vt_answer(KmVt *vt, const char *text) { vt_reply(vt,"%s",text); }
int32_t km_vt_background(const KmVt *vt) { return vt->style.cell.bg; }
void km_vt_answer_palette(KmVt *vt, unsigned index, int32_t colour) {
    if(!find(vt,VT_ASK_PALETTE,index)) return;
    char *text=colour_text("palette",index,colour,vt->requests->bel);
    if(text) send(vt,text,strlen(text));
    km_free(text); remove_first(vt); flush(vt);
}
void km_vt_answer_clipboard(KmVt *vt, char target, const void *bytes, size_t n) {
    if(!find(vt,VT_ASK_CLIPBOARD,0)) return;
    km_vt_send_clipboard(vt,target,bytes,n,vt->requests->bel); remove_first(vt); flush(vt);
}
void km_vt_cancel_waiting(KmVt *vt) {
    while(vt->requests) { if(vt->requests->type==VT_REPLY) flush(vt); else remove_first(vt); }
    flush(vt);
}
