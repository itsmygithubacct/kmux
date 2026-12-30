/* SPDX-License-Identifier: MIT */
#include "tty_internal.h"
#include "colour.h"
#include <stdio.h>
#include <string.h>

enum { QUESTION_TIMEOUT_MS=5000, QUESTION_INTERVAL_MS=30000 };

void km_tty_put(KmTty *t, KmTtyCode code) { km_tty_put_n(t,code,NULL,0); }
void km_tty_put_n(KmTty *t, KmTtyCode code, const int *params, unsigned count) {
    const char *s=km_tty_string(t,code);
    if(count) km_terminfo_expand(t->out,s,params,count); else km_buf_add_string(t->out,s);
}
void km_tty_put_strings(KmTty *t, KmTtyCode code, const char *a, const char *b) {
    if(km_tty_has(t,code)) km_terminfo_expand_strings(t->out,km_tty_string(t,code),(const char *[]){a,b},b?2:1);
}

KmTty *km_tty_new(const KmTtyConfig *config, const KmTtyHost *host, void *data, KmBuf *out, char **error) {
    KmTty *t=km_alloc(sizeof(*t));
    if(host) t->host=*host;
    t->data=data; t->out=out; t->utf8=config->utf8;
    t->term=km_strdup(config->term?config->term:""); t->type=km_strdup("");
    t->options=(KmTtyOptions){.escape_time_ms=config->escape_time_ms,.assume_paste_ms=1,.erase=0x7f,.clear_on_attach=true};
    t->fg=t->bg=t->cursor_colour=KM_COLOUR_NONE; t->wait_palette=UINT32_MAX;
    if(!km_tty_set_up_features(t,config,error)) { km_tty_free(t); return NULL; }
    km_tty_build_keys(t);
    return t;
}
static void destroy(KmTty *t) {
    km_timer_stop(&t->question_timer); km_timer_stop(&t->clipboard_timer);
    km_tty_free_input(t); km_tty_free_links(t); km_tty_free_values(t); km_strings_free(&t->overrides);
    km_buf_free(&t->scratch); km_tty_images_free(t);
    km_free(t->shown); km_free(t->wanted); km_free(t->shown_cells); km_free(t->wanted_cells); km_free(t->shown_ends); km_free(t->wanted_ends); km_free(t->stale); km_free(t->matches); km_free(t->joined); km_free(t->hashes); km_free(t->title); km_free(t->path); km_free(t->term); km_free(t->type);
    km_free(t);
}
void km_tty_free(KmTty *t) {
    if(!t) return;
    t->freed=true;
    if(!t->busy) destroy(t);
}
void km_tty_enter(KmTty *t) { ++t->busy; }
bool km_tty_leave(KmTty *t) {
    if(--t->busy || !t->freed) return !t->freed;
    destroy(t); return false;
}
KmTtyOptions *km_tty_options(KmTty *t) { return &t->options; }
unsigned km_tty_colours(const KmTty *t) {
    return t->rgb?1u<<24:t->palette_256?256:(unsigned)km_tty_number(t,KM_TTYC_COLORS);
}
bool km_tty_utf8(const KmTty *t) { return t->utf8; }
const char *km_tty_type(const KmTty *t) { return t->type; }

/* Questions. Terminals answer them in the input, see tty_replies.c. */
static void question_timeout(void *data) {
    KmTty *t=data; bool silent=!t->have_da && !t->have_da2 && !t->have_xda;
    t->have_da=t->have_da2=t->have_xda=t->have_sync=true;
    t->wait_fg=t->wait_bg=t->wait_size=false;
    if(silent) km_tty_features_changed(t);
}
static void ask_colours(KmTty *t) {
    if(t->vt100) {
        km_buf_add_string(t->out,"\033]10;?\033\\\033]11;?\033\\");
        t->wait_fg=t->wait_bg=true;
    }
    t->asked_ms=km_now_ms();
    km_timer_start(&t->question_timer,QUESTION_TIMEOUT_MS,question_timeout,t);
}
void km_tty_ask_colours(KmTty *t, bool now) {
    if(t->started && (now || km_now_ms()-t->asked_ms>QUESTION_INTERVAL_MS)) ask_colours(t);
}
void km_tty_ask_size(KmTty *t) {
    if(!t->started || !t->vt100 || t->wait_size) return;
    km_buf_add_string(t->out,"\033[18t\033[14t");
    t->wait_size=true; km_timer_start(&t->question_timer,QUESTION_TIMEOUT_MS,question_timeout,t);
}
void km_tty_ask_palette(KmTty *t, unsigned index) {
    if(!t->started || !t->vt100 || index>255) return;
    km_buf_printf(t->out,"\033]4;%u;?\033\\",index);
    if(t->wait_palette==UINT32_MAX) t->wait_palette=0;
    ++t->wait_palette;
}
static void clipboard_timeout(void *data) { ((KmTty *)data)->wait_clipboard=false; }
void km_tty_ask_clipboard(KmTty *t) {
    if(!t->started || t->wait_clipboard || !km_tty_has(t,KM_TTYC_MS)) return;
    km_tty_put_strings(t,KM_TTYC_MS,"","?");
    t->wait_clipboard=true;
    km_timer_start(&t->clipboard_timer,QUESTION_TIMEOUT_MS,clipboard_timeout,t);
}

#define MOUSE_OFF "\033[?1000l\033[?1002l\033[?1003l\033[?1006l\033[?1005l"
void km_tty_start(KmTty *t) {
    if(t->started) return;
    t->started=true;
    if(t->options.clear_on_attach) { km_tty_put(t,KM_TTYC_SMCUP); km_tty_put(t,KM_TTYC_CLEAR); }
    else if(t->rows && km_tty_has(t,KM_TTYC_CSR) && (km_tty_has(t,KM_TTYC_INDN) || km_tty_has(t,KM_TTYC_IND))) {
        /* Push what is on the screen into the history of the terminal. */
        km_tty_put_2(t,KM_TTYC_CSR,0,t->rows-1); km_tty_put_2(t,KM_TTYC_CUP,t->rows-1,0);
        if(km_tty_has(t,KM_TTYC_INDN)) km_tty_put_1(t,KM_TTYC_INDN,t->rows+1);
        else for(unsigned i=0;i<t->rows+1;++i) km_tty_put(t,KM_TTYC_IND);
    } else km_tty_put(t,KM_TTYC_CLEAR);
    km_tty_put(t,KM_TTYC_SMKX);
    if(km_tty_acs_needed(t)) km_tty_put(t,KM_TTYC_ENACS);
    km_tty_put(t,KM_TTYC_CNORM);
    if(km_tty_has(t,KM_TTYC_KMOUS)) km_buf_add_string(t->out,MOUSE_OFF);
    if(km_tty_has(t,KM_TTYC_ENBP)) { km_tty_put(t,KM_TTYC_ENBP); t->paste_on=true; }
    km_tty_put(t,KM_TTYC_ENESC);
    t->mode=0; t->focus_on=t->extended_on=false; t->cursor_style=KM_CURSOR_DEFAULT;
    t->cursor_shown=true; t->cursor_blinks=t->cursor_bright=false; t->cursor_colour=KM_COLOUR_NONE; t->progress=KM_PROGRESS_HIDDEN;
    km_free(t->title); km_free(t->path); t->title=t->path=NULL;
    km_tty_invalidate(t);
    if(t->vt100) {
        /* Tell us when the theme changes, and what it is now. */
        km_buf_add_string(t->out,"\033[?2031h\033[?996n");
        if(!km_tty_has_feature(t,"kitty")) km_tty_images_ask(t); /* before a question that all answer */
        if(!t->have_da) km_buf_add_string(t->out,"\033[c");
        if(!t->have_da2) km_buf_add_string(t->out,"\033[>c");
        if(!t->have_xda) km_buf_add_string(t->out,"\033[>q");
        if(!t->have_sync) km_buf_add_string(t->out,"\033[?2026$p");
    } else t->have_da=t->have_da2=t->have_xda=t->have_sync=true;
    ask_colours(t);
}
void km_tty_stop(KmTty *t) {
    if(!t->started) return;
    t->started=false; km_tty_images_stop(t);
    km_timer_stop(&t->question_timer); km_timer_stop(&t->clipboard_timer);
    t->wait_size=t->wait_clipboard=t->wait_fg=t->wait_bg=false; t->wait_palette=UINT32_MAX;
    km_tty_stop_input(t);
    if(t->pen.link) km_tty_put_strings(t,KM_TTYC_HLS,"","");
    if(t->rows && km_tty_has(t,KM_TTYC_CSR)) km_tty_put_2(t,KM_TTYC_CSR,0,t->rows-1);
    if(km_tty_acs_needed(t)) km_tty_put(t,KM_TTYC_RMACS);
    km_tty_put(t,KM_TTYC_SGR0); km_tty_put(t,KM_TTYC_RMKX);
    if(t->options.clear_on_attach) km_tty_put(t,KM_TTYC_CLEAR);
    if(t->cursor_style!=KM_CURSOR_DEFAULT) {
        if(km_tty_has(t,KM_TTYC_SE)) km_tty_put(t,KM_TTYC_SE);
        else if(km_tty_has(t,KM_TTYC_SS)) km_tty_put_1(t,KM_TTYC_SS,0);
    }
    if(t->cursor_colour!=KM_COLOUR_NONE) km_tty_put(t,KM_TTYC_CR);
    if(t->progress!=KM_PROGRESS_HIDDEN && km_tty_has(t,KM_TTYC_SPB)) km_tty_put_2(t,KM_TTYC_SPB,0,0);
    km_tty_put(t,KM_TTYC_CNORM);
    if(km_tty_has(t,KM_TTYC_KMOUS)) km_buf_add_string(t->out,MOUSE_OFF);
    if(t->paste_on) km_tty_put(t,KM_TTYC_DSBP);
    km_tty_put(t,KM_TTYC_DSESC); km_tty_put(t,KM_TTYC_DSFCS); km_tty_put(t,KM_TTYC_DSEKS);
    km_tty_put(t,t->options.clear_on_attach?KM_TTYC_RMCUP:KM_TTYC_CLEAR);
    if(t->vt100) km_buf_add_string(t->out,"\033[?2031l");
    t->paste_on=t->focus_on=t->extended_on=false;
}
void km_tty_features_changed(KmTty *t) {
    if(t->started) {
        if(!t->paste_on && km_tty_has(t,KM_TTYC_ENBP)) { km_tty_put(t,KM_TTYC_ENBP); t->paste_on=true; }
        km_tty_put(t,KM_TTYC_ENESC);
        /* The strings may be different now, so what is on is turned on again. */
        if(t->focus_on) km_tty_put(t,KM_TTYC_ENFCS);
        if(t->extended_on) km_tty_put(t,KM_TTYC_ENEKS);
        t->mode=KM_MODES_MOUSE; /* like no frame, so the next one sends its own */
        km_free(t->title); km_free(t->path); t->title=t->path=NULL;
    }
    t->keys_changed=true;
    km_tty_invalidate(t);
    if(t->host.features) t->host.features(t->data);
}

void km_tty_bell(KmTty *t) { if(t->started) km_tty_put(t,KM_TTYC_BEL); }
void km_tty_raw(KmTty *t, const void *p, size_t n) {
    if(!t->started) return;
    /* Programs behind a passthrough expect plain text, and may move the cursor or change the style. */
    km_tty_reset_pen(t); km_buf_add(t->out,p,n);
    t->cx=t->cy=KM_TTY_UNKNOWN; t->pen_known=false;
}
void km_tty_clipboard(KmTty *t, const char *targets, const void *data, size_t n) {
    static const char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const uint8_t *p=data; KmBuf b={0};
    if(!t->started || !km_tty_has(t,KM_TTYC_MS)) return;
    for(size_t i=0;i<n;i+=3) {
        size_t left=n-i; uint32_t v=(uint32_t)p[i]<<16|(left>1?(uint32_t)p[i+1]<<8:0)|(left>2?p[i+2]:0);
        km_buf_add_byte(&b,(uint8_t)digits[v>>18]); km_buf_add_byte(&b,(uint8_t)digits[v>>12&63]);
        km_buf_add_byte(&b,(uint8_t)(left>1?digits[v>>6&63]:'=')); km_buf_add_byte(&b,(uint8_t)(left>2?digits[v&63]:'='));
    }
    km_tty_put_strings(t,KM_TTYC_MS,targets,km_buf_string(&b));
    km_buf_free(&b);
}

/* Modes and other things around the cells. */

/* A string from a program, inside OSC. Nothing in it may end the sequence. */
static void put_text(KmTty *t, const char *s) {
    for(;*s;++s) {
        uint8_t b=(uint8_t)*s;
        if(b<' ' || b==0177) continue;
        if(b==0xc2 && (uint8_t)s[1]>=0x80 && (uint8_t)s[1]<0xa0) { ++s; continue; }
        if(b>=0x80 && !t->utf8) b='_';
        km_buf_add_byte(t->out,b);
        if(b=='_' && (uint8_t)*s>=0x80) while(((uint8_t)s[1]&0xc0)==0x80) ++s;
    }
}
static void update_text(KmTty *t, char **last, const char *s, KmTtyCode code) {
    if(!s || (*last && !strcmp(*last,s))) return;
    km_free(*last); *last=km_strdup(s);
    if(!km_tty_has(t,code) || !km_tty_has(t,KM_TTYC_FSL)) return;
    km_tty_put(t,code); put_text(t,s); km_tty_put(t,KM_TTYC_FSL);
}
static void update_mouse(KmTty *t, uint32_t mode) {
    /* Only the most of what is asked for. */
    mode&=mode&KM_MODE_MOUSE_ALL?KM_MODE_MOUSE_ALL:mode&KM_MODE_MOUSE_BUTTON?KM_MODE_MOUSE_BUTTON:KM_MODE_MOUSE_STANDARD;
    if(mode==t->mode || !km_tty_has(t,KM_TTYC_KMOUS)) return;
    /* Terminals keep these bits in different ways, so start from nothing. */
    km_buf_add_string(t->out,"\033[?1006l\033[?1000l\033[?1002l\033[?1003l");
    if(mode) km_buf_add_string(t->out,"\033[?1006h\033[?1000h");
    if(mode&(KM_MODE_MOUSE_BUTTON|KM_MODE_MOUSE_ALL)) km_buf_add_string(t->out,"\033[?1002h");
    if(mode&KM_MODE_MOUSE_ALL) km_buf_add_string(t->out,"\033[?1003h");
    t->mode=mode;
}
void km_tty_update_modes(KmTty *t, const KmFrame *f) {
    update_mouse(t,f->mode);
    bool focus=f->mode&KM_MODE_FOCUSON,extended=f->mode&(KM_MODE_KEYS_EXTENDED|KM_MODE_KEYS_EXTENDED_2);
    if(focus!=t->focus_on) { km_tty_put(t,focus?KM_TTYC_ENFCS:KM_TTYC_DSFCS); t->focus_on=focus; }
    if(extended!=t->extended_on) { km_tty_put(t,extended?KM_TTYC_ENEKS:KM_TTYC_DSEKS); t->extended_on=extended; }
    update_text(t,&t->title,f->title,KM_TTYC_TSL); update_text(t,&t->path,f->path,KM_TTYC_SWD);
    if(f->progress!=t->progress || (f->progress!=KM_PROGRESS_HIDDEN && f->progress_value!=t->progress_value)) {
        if(km_tty_has(t,KM_TTYC_SPB)) km_tty_put_2(t,KM_TTYC_SPB,f->progress,f->progress_value);
        t->progress=f->progress; t->progress_value=f->progress_value;
    }
}
static void update_cursor_colour(KmTty *t, int32_t c) {
    if(c!=KM_COLOUR_NONE) c=km_colour_to_rgb(c);
    if(c==t->cursor_colour) return;
    if(c==KM_COLOUR_NONE) km_tty_put(t,KM_TTYC_CR);
    else {
        char text[32]; snprintf(text,sizeof(text),"rgb:%02x/%02x/%02x",(unsigned)c>>16&0xff,(unsigned)c>>8&0xff,(unsigned)c&0xff);
        km_tty_put_strings(t,KM_TTYC_CS,text,NULL);
    }
    t->cursor_colour=c;
}
void km_tty_hide_cursor(KmTty *t) {
    if(t->cursor_shown) km_tty_put(t,KM_TTYC_CIVIS);
    t->cursor_shown=false;
}
/* Whether the cursor has to be changed, and then how. */
bool km_tty_cursor_differs(const KmTty *t, const KmFrame *f) {
    bool bright=f->mode&KM_MODE_CURSOR_VERY_VISIBLE;
    if(!f->cursor_visible) return t->cursor_shown;
    return !t->cursor_shown || f->cursor_blinking!=t->cursor_blinks || bright!=t->cursor_bright || f->cursor_style!=t->cursor_style;
}
void km_tty_update_cursor(KmTty *t, const KmFrame *f) {
    update_cursor_colour(t,f->cursor_colour);
    if(!km_tty_cursor_differs(t,f)) return;
    if(!f->cursor_visible) { km_tty_hide_cursor(t); return; }
    t->cursor_shown=true; t->cursor_blinks=f->cursor_blinking; t->cursor_bright=f->mode&KM_MODE_CURSOR_VERY_VISIBLE;
    km_tty_put(t,KM_TTYC_CNORM);
    if(f->cursor_style==KM_CURSOR_DEFAULT) {
        if(t->cursor_style!=KM_CURSOR_DEFAULT) {
            if(km_tty_has(t,KM_TTYC_SE)) km_tty_put(t,KM_TTYC_SE); else km_tty_put_1(t,KM_TTYC_SS,0);
        }
        if(t->cursor_blinks || t->cursor_bright) km_tty_put(t,KM_TTYC_CVVIS);
    } else if(km_tty_has(t,KM_TTYC_SS)) km_tty_put_1(t,KM_TTYC_SS,(int)f->cursor_style*2-(t->cursor_blinks?1:0));
    else if(t->cursor_blinks) km_tty_put(t,KM_TTYC_CVVIS);
    t->cursor_style=f->cursor_style;
}
