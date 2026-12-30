/* SPDX-License-Identifier: ISC
 *
 * Follows prompt.c of tmux 3.8a.
 * Copyright (c) 2026 Nicholas Marriott <nicholas.marriott@gmail.com>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF MIND, USE, DATA OR PROFITS, WHETHER
 * IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING
 * OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */
#include "prompt_internal.h"
#include "queue.h"
#include "utf8.h"
#include <string.h>

/* Where the parts of a prompt are, and drawing them. */

static const char *flags_text(const KmPrompt *p, KmBuf *out) {
    static const struct { unsigned flag; const char *name; } names[]={
        {KM_PROMPT_SINGLE,"SINGLE"},{KM_PROMPT_NUMERIC,"NUMERIC"},{KM_PROMPT_INCREMENTAL,"INCREMENTAL"},
        {KM_PROMPT_NO_FORMAT,"NOFORMAT"},{KM_PROMPT_KEY,"KEY"},{KM_PROMPT_ACCEPT,"ACCEPT"},{0,"QUOTENEXT"},
        {KM_PROMPT_BACKSPACE_EXIT,"BSPACE_EXIT"},{KM_PROMPT_NO_FREEZE,"NOFREEZE"},{0,"COMMANDMODE"},
        {KM_PROMPT_IN_PANE,"ISPANE"},{KM_PROMPT_IN_MODE,"ISMODE"},{KM_PROMPT_EDIT_ARROWS,"EDITARROWS"}};
    for(size_t i=0;i<KM_COUNT(names);++i) {
        bool on=names[i].flag?p->flags&names[i].flag:*names[i].name=='Q'?p->quote_next:p->command_mode;
        if(on) km_buf_printf(out,"%s%s",km_buf_length(out)?",":"",names[i].name);
    }
    return km_buf_string(out);
}
/* The label inside message-format, and the style, which may depend on what is typed. */
static char *expand(KmPrompt *p, KmStyle *style) {
    KmScope none={0}; KmFormat *f=km_format_new(km_target_valid(&p->scope)?&p->scope:&none); KmBuf flags={0};
    char *input=km_prompt_text_string(&p->text,0,p->text.count); km_format_add(f,"prompt_input","%s",input); km_free(input);
    km_format_add(f,"prompt_flags","%s",flags_text(p,&flags)); km_buf_free(&flags);
    km_format_add(f,"prompt_type","%s",km_prompt_type_name(p->type));
    km_format_add(f,"command_prompt","%d",p->command_mode);
    if(style) {
        const KmPromptLook *look=&p->looks[p->command_mode]; const KmCell base=KM_CELL_DEFAULT;
        char *text=km_format_expand_time(f,look->style);
        km_style_from_cell(style,&look->cell); km_style_parse(style,&base,text); km_free(text);
    }
    char *label=km_format_expand_time(f,p->label); km_format_add(f,"message","%s",label); km_free(label);
    char *text=km_format_expand_time(f,p->format); km_format_free(f);
    return text;
}
void km_prompt_place(KmPrompt *p, unsigned area, unsigned width, KmPromptPlace *at, char **text, KmStyle *style) {
    KmStyle own; char *label=expand(p,style?style:(style=&own)); *at=(KmPromptPlace){.x=area,.input=area,.cursor=area};
    unsigned cursor=km_prompt_text_width(&p->text,p->at),typed=km_prompt_text_width(&p->text,p->text.count)+p->quote_next;
    at->label=km_styled_width(label); if(at->label>width) at->label=width;
    if(text) *text=label; else km_free(label);
    unsigned room=width-at->label;
    if(room) {
        /* The end of a long text, so that the cursor is in the last column. */
        if(cursor>=room) { at->offset=cursor-room+1; at->input_width=room; } else at->input_width=typed<room?typed:room;
    } else cursor=0;
    cursor+=at->label-at->offset; at->width=at->label+at->input_width;
    char *matches=km_prompt_matches_text(p);
    if(matches && cursor<width) {
        unsigned n=km_utf8_string_width(matches); if(n>width-cursor) n=width-cursor;
        if(cursor+n>at->width) at->width=cursor+n;
    }
    km_free(matches);
    if(style->align==KM_ALIGN_CENTRE || style->align==KM_ALIGN_ABSOLUTE_CENTRE) at->x+=(width-at->width)/2;
    else if(style->align==KM_ALIGN_RIGHT) at->x+=width-at->width;
    at->input=at->x+at->label; at->cursor=at->x+cursor;
}

typedef struct { KmScreen *screen; const KmPromptPlace *at; KmCell cell; unsigned width; } Pen; /* width: passed so far */
/* False at the right edge. */
static bool draw_char(Pen *pen, const KmPromptChar *c) {
    unsigned from=pen->at->offset,end=from+pen->at->input_width,before=pen->width;
    if(before>=end) return false;
    pen->width+=c->width;
    if(before<from) return true;
    if(pen->width>end) return false;
    KmCell *cell=&pen->cell;
    if(km_prompt_is_control(c)) { cell->text[0]='^'; cell->text[1]=c->bytes[0]==0x7f?'?':(char)(c->bytes[0]|0x40); cell->size=cell->width=2; }
    else { memcpy(cell->text,c->bytes,c->size); cell->size=c->size; cell->width=c->width; }
    km_screen_put_cell(pen->screen,cell);
    return true;
}
/* A ^ at the cursor while the next key is quoted. */
static bool draw_quote(const KmPrompt *p, Pen *pen, unsigned cursor) {
    static const KmPromptChar mark={{'^'},1,1};
    if(!p->quote_next || cursor<pen->at->offset || pen->screen->cx!=pen->at->input+cursor-pen->at->offset) return true;
    return draw_char(pen,&mark);
}
static void draw_matches(const KmPrompt *p, KmScreen *s, const KmPromptPlace *at, unsigned y, KmCell cell) {
    char *text=km_prompt_matches_text(p); if(!text) return;
    unsigned end=at->x+at->width;
    if(at->cursor<end) {
        cell.attr|=KM_ATTR_UNDERSCORE; km_screen_move(s,(int)at->cursor,(int)y);
        char *shown=km_utf8_trim(text,end-at->cursor); km_screen_put_text(s,&cell,shown,(int)(end-at->cursor)); km_free(shown);
    }
    km_free(text);
}
void km_prompt_draw(KmPrompt *p, KmScreen *s, unsigned area, unsigned width, unsigned y) {
    if(area>=s->cols || y>=s->rows) return;
    if(width>s->cols-area) width=s->cols-area;
    KmPromptPlace at; char *label; KmStyle style; km_prompt_place(p,area,width,&at,&label,&style);
    const KmPromptLook *look=&p->looks[p->command_mode];
    s->cursor_colour=look->colour; km_screen_set_cursor_style(s,look->shape);
    if(style.fill!=KM_COLOUR_DEFAULT) km_screen_clear(s,area,y,width,1,style.fill);
    if(at.width) {
        km_screen_move(s,(int)at.x,(int)y);
        if(at.label) km_styled_draw(s,&style.cell,at.label,label,NULL,false);
        if(at.input_width) {
            km_screen_move(s,(int)at.input,(int)y);
            Pen pen={.screen=s,.at=&at,.cell=style.cell}; unsigned cursor=km_prompt_text_width(&p->text,p->at); bool more=true;
            for(size_t i=0;more && i<p->text.count;++i) more=draw_quote(p,&pen,cursor) && draw_char(&pen,&p->text.items[i]);
            draw_quote(p,&pen,cursor);
        }
        draw_matches(p,s,&at,y,style.cell);
    }
    km_free(label); km_screen_move(s,(int)at.cursor,(int)y);
}
