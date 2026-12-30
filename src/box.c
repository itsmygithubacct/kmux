/* SPDX-License-Identifier: ISC */
/* Which characters a border is made of follows screen-write.c and tty-acs.c of tmux 3.8a:
 *
 * Copyright (c) 2007 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include "box.h"
#include <string.h>

/* Corners, the lines between them, and where a separator meets the edge. */
typedef enum { ACROSS, DOWN, TOP_LEFT, TOP_RIGHT, BOTTOM_LEFT, BOTTOM_RIGHT, FROM_LEFT, FROM_RIGHT, PIECES } Piece;
static void set(KmCell *cell, int lines, Piece piece) {
    static const char *const pieces[][PIECES]={
        [KM_BOX_SINGLE]={"q","x","l","k","m","j","t","u"}, /* letters of the line drawing set */
        [KM_BOX_DOUBLE]={"═","║","╔","╗","╚","╝","╠","╣"},[KM_BOX_HEAVY]={"━","┃","┏","┓","┗","┛","┣","┫"},
        [KM_BOX_SIMPLE]={"-","|","+","+","+","+","+","+"},[KM_BOX_ROUNDED]={"─","│","╭","╮","╰","╯","├","┤"},
        [KM_BOX_PADDED]={" "," "," "," "," "," "," "," "}};
    if(lines<0) lines=KM_BOX_SINGLE;
    if(lines>=KM_BOX_NONE) return;
    const char *text=pieces[lines][piece]; memset(cell->text,0,sizeof(cell->text));
    cell->size=(uint8_t)strlen(text); memcpy(cell->text,text,cell->size); cell->width=1;
    if(lines==KM_BOX_SINGLE) cell->attr|=KM_ATTR_CHARSET; else cell->attr&=(uint16_t)~KM_ATTR_CHARSET;
}
static void put(KmScreen *s, unsigned x, unsigned y, KmCell *cell, int lines, Piece piece) {
    if(x>=s->cols || y>=s->rows) return;
    set(cell,lines,piece); km_screen_move(s,(int)x,(int)y); km_screen_put_cell(s,cell);
}
static KmCell line_cell(const KmCell *style) {
    KmCell cell=*style,blank=KM_CELL_DEFAULT; memcpy(cell.text,blank.text,sizeof(cell.text)); cell.size=cell.width=1;
    cell.attr|=KM_ATTR_CHARSET; return cell;
}
void km_box_draw(KmScreen *s, unsigned x, unsigned y, unsigned cols, unsigned rows, int lines, const KmCell *style, const char *title) {
    if(cols<2 || rows<2 || !s->cols || !s->rows) return;
    KmCell cell=line_cell(style); cell.flags|=KM_CELL_NOPALETTE; unsigned right=x+cols-1,bottom=y+rows-1;
    put(s,x,y,&cell,lines,TOP_LEFT); put(s,right,y,&cell,lines,TOP_RIGHT); put(s,x,bottom,&cell,lines,BOTTOM_LEFT); put(s,right,bottom,&cell,lines,BOTTOM_RIGHT);
    for(unsigned i=x+1;i<right && i<s->cols;++i) { put(s,i,y,&cell,lines,ACROSS); put(s,i,bottom,&cell,lines,ACROSS); }
    for(unsigned i=y+1;i<bottom && i<s->rows;++i) { put(s,x,i,&cell,lines,DOWN); put(s,right,i,&cell,lines,DOWN); }
    if(!title || cols<=4 || y>=s->rows || x+2>=s->cols) return;
    cell.attr&=(uint16_t)~KM_ATTR_CHARSET; km_screen_move(s,(int)x+2,(int)y); km_styled_draw(s,&cell,cols-4,title,NULL,false);
}
void km_box_separator(KmScreen *s, unsigned x, unsigned y, unsigned cols, int lines, const KmCell *style) {
    if(cols<2) return;
    KmCell cell=line_cell(style);
    put(s,x,y,&cell,lines,FROM_LEFT); put(s,x+cols-1,y,&cell,lines,FROM_RIGHT);
    for(unsigned i=x+1;i<x+cols-1 && i<s->cols;++i) put(s,i,y,&cell,lines,ACROSS);
}
KmCell km_box_style(KmOptions *options, const char *option, const KmScope *scope, const char *own) {
    KmStyle style; km_options_style(options,option,scope,&style); KmCell cell=style.cell;
    if(!own) return cell;
    const KmCell plain=KM_CELL_DEFAULT; km_style_from_cell(&style,&plain);
    if(km_style_parse(&style,&cell,own)) { cell.fg=style.cell.fg; cell.bg=style.cell.bg; }
    return cell;
}
