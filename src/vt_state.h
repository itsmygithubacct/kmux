/* SPDX-License-Identifier: MIT */
#ifndef KMUX_VT_STATE_H
#define KMUX_VT_STATE_H
#include "loop.h"
#include "vt.h"
/* The inside of a parser. Only for the vt*.c files. */

typedef enum { VT_GROUND, VT_ESC, VT_ESC_INTERMEDIATE, VT_CSI, VT_CSI_PARAMETER, VT_CSI_INTERMEDIATE,
               VT_CSI_IGNORE, VT_DCS, VT_DCS_PARAMETER, VT_DCS_INTERMEDIATE, VT_DCS_STRING, VT_DCS_ESCAPE,
               VT_DCS_IGNORE, VT_OSC, VT_APC, VT_RENAME, VT_IGNORE_STRING } VtState;
enum { VT_INTERMEDIATES=3, VT_PARAMETER_BYTES=63, VT_PARAMETERS=24 };
typedef struct { enum { VT_MISSING, VT_NUMBER, VT_TEXT } type; int number; const char *text; } VtParameter;
/* The style of new cells and the character sets. */
typedef struct { KmCell cell; bool shifted,g0_lines,g1_lines; } VtStyle;

typedef struct VtRequest { /* an answer that waits, or a reply that waits behind one */
    struct VtRequest *next;
    enum { VT_REPLY, VT_ASK_PALETTE, VT_ASK_CLIPBOARD } type;
    uint64_t time; unsigned index; bool bel; char *text;
} VtRequest;

struct KmVt {
    KmScreen *screen; KmPalette *palette; KmVtHost host; void *data; KmVtOptions options;
    VtStyle style,saved; unsigned saved_cx,saved_cy; uint32_t saved_mode;

    VtState state;
    bool discard;            /* the sequence is too long to be meant seriously */
    char intermediate[VT_INTERMEDIATES+1]; unsigned intermediates;
    char parameter[VT_PARAMETER_BYTES+1]; unsigned parameter_bytes;
    char split[VT_PARAMETER_BYTES+1]; VtParameter parameters[VT_PARAMETERS]; unsigned count;
    char *string; size_t length,space; /* always terminated */
    bool bel;                /* the string ended with BEL, so answers do as well */
    KmBuf pending;
    KmTimer string_timer,sync_timer,request_timer;

    char partial[4]; unsigned partial_bytes,partial_size; /* UTF-8 */
    KmCell last; bool has_last; /* for REP */
    size_t more;             /* printable bytes after a sequence that is being done */

    VtRequest *requests,**requests_end; unsigned request_count;
};

void vt_event(KmVt *, KmVtEvent, int value);
bool vt_split(KmVt *);                         /* parameter to parameters */
int vt_get(const KmVt *, unsigned i, int least, int missing); /* -1 for text */

/* vt_strings.c */
void vt_osc(KmVt *);
void vt_dcs(KmVt *);
void vt_apc(KmVt *);
void vt_rename(KmVt *);

/* vt_reply.c */
void vt_reply(KmVt *, const char *, ...) KM_PRINTF(2,3); /* in order with waiting answers */
void vt_drop_requests(KmVt *);
#endif
