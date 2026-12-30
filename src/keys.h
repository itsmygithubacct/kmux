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
/* Codes above Unicode are in the order of tmux's key codes: user keys, named keys, mouse
 * keys by event, button and place. list-keys sorts by this number, so the order shows. */
#define KM_KEY_USER_BASE  0x00000000110000ull
#define KM_KEY_BASE       0x00000000111000ull
#define KM_KEY_MOUSE_BASE 0x00000000200000ull
enum { KM_USER_KEYS=1000 }; /* the last user key is User1000 */
/* A byte from the terminal that is not valid UTF-8, 0x80 to 0xff. It has no name and
 * sends nothing, but still counts as a key press. */
#define KM_KEY_BYTE(b) (0xdc00ull|(uint8_t)(b))

enum {
    KM_KEY_NONE=KM_KEY_BASE, KM_KEY_UNKNOWN,
    KM_KEY_FOCUS_IN, KM_KEY_FOCUS_OUT, KM_KEY_ANY, KM_KEY_PASTE_START, KM_KEY_PASTE_END,
    KM_KEY_BACKSPACE,
    KM_KEY_F1, KM_KEY_F2, KM_KEY_F3, KM_KEY_F4, KM_KEY_F5, KM_KEY_F6, KM_KEY_F7, KM_KEY_F8,
    KM_KEY_F9, KM_KEY_F10, KM_KEY_F11, KM_KEY_F12,
    KM_KEY_IC, KM_KEY_DC, KM_KEY_HOME, KM_KEY_END, KM_KEY_NPAGE, KM_KEY_PPAGE, KM_KEY_BTAB,
    KM_KEY_UP, KM_KEY_DOWN, KM_KEY_LEFT, KM_KEY_RIGHT,
    KM_KEY_KP_SLASH, KM_KEY_KP_STAR, KM_KEY_KP_MINUS, KM_KEY_KP_SEVEN, KM_KEY_KP_EIGHT,
    KM_KEY_KP_NINE, KM_KEY_KP_PLUS, KM_KEY_KP_FOUR, KM_KEY_KP_FIVE, KM_KEY_KP_SIX, KM_KEY_KP_ONE,
    KM_KEY_KP_TWO, KM_KEY_KP_THREE, KM_KEY_KP_ENTER, KM_KEY_KP_ZERO, KM_KEY_KP_PERIOD,
    KM_KEY_REPORT_DARK, KM_KEY_REPORT_LIGHT,
    KM_KEY_MOUSE,         /* the raw event, for a pane that wants the mouse */
    KM_KEY_DRAGGING, KM_KEY_DOUBLECLICK
};
/* A mouse key is KM_KEY_MOUSE_CODE(what, where, button), as in MouseDown1Pane. Buttons are
 * 1 to 3 and 6 to 11, and 0 for the wheel and for movement. */
typedef enum { KM_MOUSE_MOVE, KM_MOUSE_DOWN, KM_MOUSE_UP, KM_MOUSE_DRAG, KM_MOUSE_DRAG_END,
               KM_MOUSE_WHEEL_DOWN, KM_MOUSE_WHEEL_UP, KM_MOUSE_SECOND_CLICK, KM_MOUSE_DOUBLE_CLICK,
               KM_MOUSE_TRIPLE_CLICK } KmMouseWhat;
typedef enum { KM_AT_PANE, KM_AT_STATUS, KM_AT_STATUS_LEFT, KM_AT_STATUS_RIGHT, KM_AT_STATUS_DEFAULT,
               KM_AT_BORDER, KM_AT_SCROLLBAR_UP, KM_AT_SCROLLBAR_SLIDER, KM_AT_SCROLLBAR_DOWN,
               KM_AT_EMPTY, KM_AT_CONTROL0, KM_AT_CONTROL9=KM_AT_CONTROL0+9 } KmMouseWhere;
#define KM_KEY_MOUSE_CODE(what,where,button) \
    (KM_KEY_MOUSE_BASE|(KmKey)(what)<<12|(KmKey)(button)<<8|(KmKey)(where))
static inline bool km_key_is_unicode(KmKey k) { k&=KM_KEY_CODE; return k>0x7f && k<KM_KEY_USER_BASE; }
static inline bool km_key_is_user(KmKey k) { k&=KM_KEY_CODE; return k>=KM_KEY_USER_BASE && k<KM_KEY_BASE; }
static inline bool km_key_is_mouse(KmKey k) { k&=KM_KEY_CODE; return k==KM_KEY_MOUSE || k>=KM_KEY_MOUSE_BASE; }
typedef struct {
    bool valid;
    unsigned x,y;             /* cells on the client's terminal */
    unsigned button;          /* raw SGR button bits, including modifiers and motion */
    unsigned last_x,last_y,last_button; /* the event before; button 3 if it was a release */
    bool release;             /* an SGR report that ends in m */
    bool sgr;                 /* otherwise the old format, where button 3 is any release */
    /* What it was on, filled by the client code: number+1 of each, 0 for nothing. The rest turns
     * a place on the terminal into one in the window. */
    uint32_t session,window,pane;
    unsigned offset_x,offset_y; int status_at; /* row of the status line, -1 for none */ unsigned status_lines;
} KmMouse;

KmKey km_key_parse(const char *name);   /* "C-b", "M-Left", "MouseDown1Pane"; KM_KEY_UNKNOWN if bad */
const char *km_key_name(KmKey, bool with_flags); /* static buffer, the names list-keys prints */

/* Bytes a program in a pane receives for a key. mode is the screen's KM_MODE_* set, and says
 * whether extended keys are on. xterm_keys has no effect, as in tmux. */
typedef struct { uint32_t mode; int extended_format; /* 1 xterm, 2 csi-u; 0 means 1 */
                 KmKey backspace; bool xterm_keys; } KmKeyTarget;
/* False if there is no way to send this key; send-keys then types its name instead. Even so it may
 * have added an escape for Meta, as tmux does. */
bool km_key_encode(KmBuf *out, KmKey, const KmKeyTarget *);
/* x and y are relative to the pane. Adds nothing if the mode does not want this event. */
void km_mouse_encode(KmBuf *out, const KmMouse *, unsigned x, unsigned y, uint32_t mode);
#endif
