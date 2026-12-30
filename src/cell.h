/* SPDX-License-Identifier: MIT */
#ifndef KMUX_CELL_H
#define KMUX_CELL_H
#include <stdbool.h>
#include <stdint.h>

/* One character cell, shared by the grid, the compositor and the terminal writer. */

/* Colours: 0-7, 90-97 (bright), or a value with one of the flags below. */
enum { KM_COLOUR_DEFAULT=8, KM_COLOUR_TERMINAL=9, KM_COLOUR_NONE=-1,
       KM_COLOUR_256=0x01000000, KM_COLOUR_RGB=0x02000000,
       KM_COLOUR_THEME=0x04000000 /* themered and so on: depends on the client's theme */ };
#define KM_RGB(r,g,b) (KM_COLOUR_RGB|(int32_t)((uint32_t)(r)<<16|(uint32_t)(g)<<8|(uint32_t)(b)))

enum { KM_ATTR_BRIGHT=1, KM_ATTR_DIM=2, KM_ATTR_UNDERSCORE=4, KM_ATTR_BLINK=8,
       KM_ATTR_REVERSE=0x10, KM_ATTR_HIDDEN=0x20, KM_ATTR_ITALICS=0x40,
       KM_ATTR_CHARSET=0x80, /* the cell holds an ACS letter, not text */
       KM_ATTR_STRIKETHROUGH=0x100, KM_ATTR_UNDERSCORE_2=0x200, KM_ATTR_UNDERSCORE_3=0x400,
       KM_ATTR_UNDERSCORE_4=0x800, KM_ATTR_UNDERSCORE_5=0x1000, KM_ATTR_OVERLINE=0x2000,
       KM_ATTR_NOATTR=0x4000 };
#define KM_ATTR_ALL_UNDERSCORE (KM_ATTR_UNDERSCORE|KM_ATTR_UNDERSCORE_2|KM_ATTR_UNDERSCORE_3|\
                                KM_ATTR_UNDERSCORE_4|KM_ATTR_UNDERSCORE_5)

enum { KM_CELL_PADDING=1,   /* right part of a wide character or tab */
       KM_CELL_SELECTED=2, KM_CELL_NOPALETTE=4,
       KM_CELL_CLEARED=8,   /* never written, or erased */
       KM_CELL_TAB=16,
       KM_CELL_ISOLATE=32, /* frames only: a border that text of both directions must not cross */
       KM_CELL_IMAGE=64 };  /* frames only: a placeholder (U+10EEEE) with its row and column. fg is an index into
                             * the frame's images, plus 1 */

enum { KM_CELL_BYTES=32 };
typedef struct {
    char text[KM_CELL_BYTES]; /* UTF-8, not terminated */
    uint8_t size,width;       /* bytes used, columns (0, 1 or 2; more for a tab) */
    uint8_t flags;
    uint16_t attr;
    int32_t fg,bg,us;         /* us: underline colour */
    uint32_t link;            /* hyperlink in the owner's KmLinks, 0 for none */
} KmCell;
#define KM_CELL_DEFAULT ((KmCell){.text={' '},.size=1,.width=1,.fg=KM_COLOUR_DEFAULT,\
                                  .bg=KM_COLOUR_DEFAULT,.us=KM_COLOUR_DEFAULT})
#endif
