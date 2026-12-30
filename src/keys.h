/* SPDX-License-Identifier: MIT */
#ifndef KMUX_KEYS_H
#define KMUX_KEYS_H
#include "base.h"

/* A key is a Unicode character, a KM_KEY_* code or a mouse event, plus modifiers. */
typedef uint64_t KmKey;
#define KM_KEY_META     0x00100000000000ull
#define KM_KEY_CTRL     0x00200000000000ull
#define KM_KEY_SHIFT    0x00400000000000ull
#define KM_KEY_MODIFIERS (KM_KEY_META|KM_KEY_CTRL|KM_KEY_SHIFT)
/* About the key, not part of it. */
#define KM_KEY_LITERAL  0x01000000000000ull
#define KM_KEY_KEYPAD   0x02000000000000ull
#define KM_KEY_CURSOR   0x04000000000000ull
#define KM_KEY_IMPLIED_META 0x08000000000000ull
#define KM_KEY_VI       0x20000000000000ull
#define KM_KEY_SENT     0x40000000000000ull
#define KM_KEY_FLAGS    0xff000000000000ull
#define KM_KEY_CODE     0x000fffffffffffull
#define KM_KEY_NONE     0x000ff000000000ull
#define KM_KEY_UNKNOWN  0x000fe000000000ull
#define KM_KEY_BASE     0x00000000110000ull /* above Unicode */
#define KM_KEY_MOUSE_BASE 0x00000000200000ull
#define KM_KEY_USER_BASE  0x00000000300000ull
enum { KM_USER_KEYS=1000 };

enum {
    KM_KEY_FOCUS_IN=KM_KEY_BASE, KM_KEY_FOCUS_OUT, KM_KEY_ANY, KM_KEY_PASTE_START, KM_KEY_PASTE_END,
    KM_KEY_MOUSE,         /* the raw event, for a pane that wants the mouse */
    KM_KEY_DRAGGING, KM_KEY_DOUBLECLICK, KM_KEY_REPORT_DARK, KM_KEY_REPORT_LIGHT,
    KM_KEY_BACKSPACE,
    KM_KEY_F1, KM_KEY_F2, KM_KEY_F3, KM_KEY_F4, KM_KEY_F5, KM_KEY_F6, KM_KEY_F7, KM_KEY_F8,
    KM_KEY_F9, KM_KEY_F10, KM_KEY_F11, KM_KEY_F12,
    KM_KEY_IC, KM_KEY_DC, KM_KEY_HOME, KM_KEY_END, KM_KEY_NPAGE, KM_KEY_PPAGE, KM_KEY_BTAB,
    KM_KEY_UP, KM_KEY_DOWN, KM_KEY_LEFT, KM_KEY_RIGHT,
    KM_KEY_KP_SLASH, KM_KEY_KP_STAR, KM_KEY_KP_MINUS, KM_KEY_KP_SEVEN, KM_KEY_KP_EIGHT,
    KM_KEY_KP_NINE, KM_KEY_KP_PLUS, KM_KEY_KP_FOUR, KM_KEY_KP_FIVE, KM_KEY_KP_SIX, KM_KEY_KP_ONE,
    KM_KEY_KP_TWO, KM_KEY_KP_THREE, KM_KEY_KP_ENTER, KM_KEY_KP_ZERO, KM_KEY_KP_PERIOD
};
/* A mouse key is KM_KEY_MOUSE_CODE(what, where, button), as in MouseDown1Pane. */
typedef enum { KM_MOUSE_MOVE, KM_MOUSE_DOWN, KM_MOUSE_UP, KM_MOUSE_DRAG, KM_MOUSE_DRAG_END,
               KM_MOUSE_WHEEL_UP, KM_MOUSE_WHEEL_DOWN, KM_MOUSE_SECOND_CLICK, KM_MOUSE_DOUBLE_CLICK,
               KM_MOUSE_TRIPLE_CLICK } KmMouseWhat;
typedef enum { KM_AT_PANE, KM_AT_STATUS, KM_AT_STATUS_LEFT, KM_AT_STATUS_RIGHT, KM_AT_STATUS_DEFAULT,
               KM_AT_BORDER, KM_AT_SCROLLBAR_UP, KM_AT_SCROLLBAR_SLIDER, KM_AT_SCROLLBAR_DOWN,
               KM_AT_CONTROL0, KM_AT_CONTROL9=KM_AT_CONTROL0+9 } KmMouseWhere;
#define KM_KEY_MOUSE_CODE(what,where,button) \
    (KM_KEY_MOUSE_BASE|(KmKey)(what)<<12|(KmKey)(where)<<4|(KmKey)(button))
typedef struct {
    bool valid;
    unsigned x,y;             /* cells on the client's terminal */
    unsigned button;          /* raw SGR button bits, including modifiers and motion */
    unsigned last_x,last_y,last_button;
    bool release,sgr;
    /* What it was on, filled by the client code: number+1 of each, 0 for nothing. The rest turns
     * a place on the terminal into one in the window. */
    uint32_t session,window,pane;
    unsigned offset_x,offset_y; int status_at; /* row of the status line, -1 for none */ unsigned status_lines;
} KmMouse;

KmKey km_key_parse(const char *name);   /* "C-b", "M-Left", "MouseDown1Pane"; KM_KEY_UNKNOWN if bad */
const char *km_key_name(KmKey, bool with_flags); /* static buffer, the names list-keys prints */

/* Bytes a program in a pane receives for a key. mode is the screen's KM_MODE_* set. */
typedef struct { uint32_t mode; int extended_format; /* 0 off, 1 xterm, 2 csi-u */
                 KmKey backspace; bool xterm_keys; } KmKeyTarget;
void km_key_encode(KmBuf *out, KmKey, const KmKeyTarget *);
/* x and y are relative to the pane. Adds nothing if the mode does not want this event. */
void km_mouse_encode(KmBuf *out, const KmMouse *, unsigned x, unsigned y, uint32_t mode);
#endif
