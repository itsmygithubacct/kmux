/* SPDX-License-Identifier: MIT */
#include "screen.h"
#include "screen_draw.h"
#include "image_screen.h"
#include "utf8.h"
#include <limits.h>
#include <string.h>

enum { TITLES_MAX=10, NOT_SAVED=UINT_MAX };

/* ---- tabs ---- */

void km_screen_reset_tabs(KmScreen *s) {
    km_free(s->tabs); s->tabs=km_alloc((s->cols/64+1)*sizeof(*s->tabs));
    for(unsigned x=8;x<s->cols;x+=8) km_screen_set_tab(s,x,true);
}
void km_screen_set_tab(KmScreen *s, unsigned x, bool on) {
    if(x>=s->cols) return;
    uint64_t bit=(uint64_t)1<<x%64;
    if(on) s->tabs[x/64]|=bit; else s->tabs[x/64]&=~bit;
}
bool km_screen_has_tab(const KmScreen *s, unsigned x) { return x<s->cols && (s->tabs[x/64]>>x%64&1); }

/* ---- a screen ---- */

KmScreen *km_screen_new(unsigned cols, unsigned rows, unsigned history_limit) {
    KmScreen *s=km_alloc(sizeof(*s));
    s->grid=km_grid_new(cols,rows,history_limit); s->cols=km_grid_cols(s->grid); s->rows=km_grid_rows(s->grid);
    s->title=km_strdup(""); s->path=km_strdup(""); s->cursor_colour=KM_COLOUR_NONE; s->links=km_links_new();
    km_screen_reset(s);
    return s;
}
void km_screen_free(KmScreen *s) {
    if(!s) return;
    km_images_free(s->images); km_images_free(s->saved_images);
    km_grid_free(s->grid); km_grid_free(s->saved_grid); km_links_free(s->links); km_strings_free(&s->title_stack);
    km_free(s->title); km_free(s->path); km_free(s->tabs); km_free(s);
}
void km_screen_reset(KmScreen *s) {
    s->cx=s->cy=s->top=0; s->bottom=s->rows-1;
    s->mode=KM_MODE_CURSOR|KM_MODE_WRAP|(s->mode&KM_MODE_CRLF);
    km_screen_leave_alternate(s,NULL,false); s->saved_cx=s->saved_cy=NOT_SAVED; km_images_free(s->images); s->images=NULL;
    km_screen_reset_tabs(s);
    km_grid_clear(s->grid,0,km_grid_history(s->grid),s->cols,s->rows,KM_COLOUR_DEFAULT);
    km_strings_free(&s->title_stack); s->progress=KM_PROGRESS_HIDDEN; s->progress_value=0;
    km_links_reset(s->links); ++s->revision;
}
static void resize(KmScreen *s, unsigned cols, unsigned rows, bool reflow) {
    if(cols<1) cols=1;
    if(rows<1) rows=1;
    if(cols>KM_GRID_MAX) cols=KM_GRID_MAX;
    if(rows>KM_GRID_MAX) rows=KM_GRID_MAX;
    unsigned cx=s->cx,at=km_grid_history(s->grid)+s->cy;
    bool wider=cols!=s->cols; unsigned lost=0;
    km_images_to_lines(s->images,s->grid);
    if(rows!=s->rows) {
        lost=km_grid_resize_rows(s->grid,rows,s->cy,true); at-=lost;
        s->rows=rows; s->top=0; s->bottom=rows-1;
    }
    if(wider) {
        if(reflow) km_images_reflow(s->images,s->grid,cols,&cx,&at); else km_grid_set_cols(s->grid,cols);
        s->cols=cols; km_screen_reset_tabs(s);
    }
    km_images_from_lines(s->images,s->grid,lost);
    /* If the cursor's line went into history the cursor goes to the corner. */
    unsigned history=km_grid_history(s->grid);
    if(at>=history) { s->cx=cx; s->cy=at-history; } else s->cx=s->cy=0;
    ++s->revision;
}
void km_screen_resize(KmScreen *s, unsigned cols, unsigned rows, bool reflow) {
    km_images_touch_all(s); resize(s,cols,rows,reflow);
}

/* ---- the alternate screen ---- */

bool km_screen_enter_alternate(KmScreen *s, const KmCell *cell, bool cursor) {
    if(s->saved_grid) return false;
    unsigned history=km_grid_history(s->grid);
    s->saved_grid=km_grid_new(s->cols,s->rows,0); km_grid_copy_lines(s->saved_grid,0,s->grid,history,s->rows);
    if(cursor) { s->saved_cx=s->cx; s->saved_cy=s->cy; }
    s->saved_cell=*cell;
    km_grid_clear(s->grid,0,history,s->cols,s->rows,KM_COLOUR_DEFAULT);
    s->saved_images=s->images; s->images=NULL;
    s->saved_history=km_grid_keeps_history(s->grid); km_grid_keep_history(s->grid,false);
    ++s->revision; return true;
}
bool km_screen_leave_alternate(KmScreen *s, KmCell *cell, bool cursor) {
    unsigned cols=s->cols,rows=s->rows; KmGrid *saved=s->saved_grid;
    /* The copy goes back at the size it was made, and then follows any resize since. */
    if(saved) km_screen_resize(s,km_grid_cols(saved),km_grid_rows(saved),false);
    /* Programs restore the cursor without having been in the alternate screen, too. */
    if(cursor && s->saved_cx!=NOT_SAVED && s->saved_cy!=NOT_SAVED) {
        s->cx=s->saved_cx; s->cy=s->saved_cy; if(cell) *cell=s->saved_cell;
    }
    if(saved) {
        km_grid_copy_lines(s->grid,km_grid_history(s->grid),saved,0,km_grid_rows(saved));
        if(s->saved_history) km_grid_keep_history(s->grid,true);
        s->saved_grid=NULL; km_grid_free(saved);
        km_images_free(s->images); s->images=s->saved_images; s->saved_images=NULL;
        resize(s,cols,rows,true); /* Sixel images stay where they were, whatever the size is now */
    }
    if(s->cx>s->cols-1) s->cx=s->cols-1;
    if(s->cy>s->rows-1) s->cy=s->rows-1;
    ++s->revision; return saved!=NULL;
}

/* ---- titles ---- */

/* A title from a program goes through formats later, where #( would run a command. */
static char *clean(const char *text) {
    if(!km_utf8_valid(text)) return NULL;
    char *copy=km_strdup(text);
    for(char *p=copy;*p;++p) if(p[0]=='#' && p[1]=='(') *p='_';
    char *safe=km_utf8_sanitise(copy); km_free(copy); return safe;
}
bool km_screen_set_title(KmScreen *s, const char *text) {
    char *title=clean(text); if(!title) return false;
    km_free(s->title); s->title=title; ++s->revision; return true;
}
bool km_screen_set_path(KmScreen *s, const char *text) {
    char *path=clean(text); if(!path) return false;
    km_free(s->path); s->path=path; ++s->revision; return true;
}
void km_screen_push_title(KmScreen *s) {
    KmStrings *stack=&s->title_stack;
    if(stack->count>=TITLES_MAX) {
        km_free(stack->items[0]); memmove(stack->items,stack->items+1,stack->count*sizeof(*stack->items)); --stack->count;
    }
    km_strings_add(stack,s->title);
}
bool km_screen_pop_title(KmScreen *s) {
    KmStrings *stack=&s->title_stack; if(!stack->count) return false;
    km_free(s->title); s->title=stack->items[--stack->count]; stack->items[stack->count]=NULL;
    ++s->revision; return true;
}
void km_screen_set_progress(KmScreen *s, KmProgress state, int value) {
    s->progress=state; if(value>=0 && state!=KM_PROGRESS_INDETERMINATE) s->progress_value=(unsigned)value;
    ++s->revision;
}
void km_screen_set_cursor_style(KmScreen *s, int style) {
    static const KmCursorStyle shapes[]={KM_CURSOR_DEFAULT,KM_CURSOR_BLOCK,KM_CURSOR_BLOCK,KM_CURSOR_UNDERLINE,
                                         KM_CURSOR_UNDERLINE,KM_CURSOR_BAR,KM_CURSOR_BAR};
    if(style<0 || style>=(int)KM_COUNT(shapes)) return;
    s->cursor_style=shapes[style];
    if(style&1) s->mode|=KM_MODE_CURSOR_BLINKING; else if(style) s->mode&=~(uint32_t)KM_MODE_CURSOR_BLINKING;
    ++s->revision;
}

/* ---- drawing without a program ---- */

void km_screen_move(KmScreen *s, int cx, int cy) { km_draw_move(s,cx,cy,false); }
void km_screen_put_cell(KmScreen *s, const KmCell *c) { km_draw_cell(s,c); }
void km_screen_put_text(KmScreen *s, const KmCell *style, const char *text, int max_width) {
    size_t left=strlen(text),used; unsigned width=0,most=max_width>0?(unsigned)max_width:UINT_MAX; KmCell c=*style;
    for(;left;text+=used,left-=used) {
        uint8_t byte=(uint8_t)*text; KmCell now; uint32_t code; used=km_utf8_length(byte);
        if(used) {
            if(left<used) return;
            if(km_utf8_decode(text,used,&code)!=(int)used) continue;
            km_utf8_next_codepoint(text,used,&now);
            c.size=now.size; c.width=now.width; memcpy(c.text,now.text,now.size);
            if(c.width>most-width) {
                c.text[0]=' '; c.size=c.width=1;
                for(;width<most;++width) km_draw_cell(s,&c);
                return;
            }
        } else {
            used=1;
            if(width==most) return;
            if(byte==1) c.attr^=KM_ATTR_CHARSET; /* tmux's own mark for line drawing */
            if(byte=='\n') { km_draw_line_feed(s,false,KM_COLOUR_DEFAULT); km_draw_set_cursor(s,0,-1); }
            if(byte!='\t' && (byte<' ' || byte>=0x7F)) continue;
            c.text[0]=(char)byte; c.size=c.width=1;
        }
        width+=c.width; km_draw_cell(s,&c);
    }
}
void km_screen_clear(KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows, int32_t bg) {
    if(x>=s->cols || y>=s->rows) return;
    km_grid_clear(s->grid,x,km_grid_history(s->grid)+y,cols,rows>s->rows-y?s->rows-y:rows,bg); ++s->revision;
}
void km_screen_scroll(KmScreen *s, unsigned lines, int32_t bg) { if(lines) km_draw_scroll_up(s,lines,bg); }
