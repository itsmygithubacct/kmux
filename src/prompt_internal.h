/* SPDX-License-Identifier: MIT */
#ifndef KMUX_PROMPT_INTERNAL_H
#define KMUX_PROMPT_INTERNAL_H
#include "prompt.h"

/* One code point as it is typed, or a control character, which is shown as ^X. */
typedef struct { char bytes[4]; uint8_t size,width; } KmPromptChar;
typedef struct { KmPromptChar *items; size_t count,capacity; } KmPromptText;
static inline bool km_prompt_is_control(const KmPromptChar *c) { return c->size==1 && ((uint8_t)c->bytes[0]<0x20 || c->bytes[0]==0x7f); }

typedef struct { int shape; int32_t colour; KmCell cell; char *style; } KmPromptLook; /* shape as in DECSCUSR */
struct KmPrompt {
    char *label,*format,*separators; KmScope scope;
    KmPromptText text; size_t at;        /* the cursor is before this character */
    char *last;                          /* INCREMENTAL: input, for C-r and C-s in an empty prompt */
    KmPromptText killed; bool has_killed; /* by C-w */
    KmPromptLook looks[2];               /* [1] in the command mode of vi */
    KmPromptType type; unsigned flags; bool vi,command_mode,quote_next;
    size_t history;                      /* lines back, 0 for none */
    KmStrings matches;                   /* shown after the text when Tab found several */
    KmPromptInput *entered; void (*freed)(void *); void *data;
    bool closed,freeing; unsigned busy;  /* busy: in the callback, so km_prompt_free() has to wait */
};

/* prompt_text.c */
void km_prompt_text_set(KmPromptText *, const char *);
void km_prompt_text_splice(KmPromptText *, size_t at, size_t removed, const KmPromptChar *, size_t count);
char *km_prompt_text_string(const KmPromptText *, size_t from, size_t to);
unsigned km_prompt_text_width(const KmPromptText *, size_t to);
size_t km_prompt_word_next(const KmPromptText *, size_t at, bool vi, const char *separators);
size_t km_prompt_word_end(const KmPromptText *, size_t at, const char *separators);
size_t km_prompt_word_back(const KmPromptText *, size_t at, const char *separators);
/* prompt_complete.c. Both change the text and return true, or do nothing. */
bool km_prompt_complete(KmPrompt *);
bool km_prompt_replace_word(KmPrompt *, const char *word);
char *km_prompt_matches_text(const KmPrompt *); /* as shown, NULL if there are none to show now */
/* prompt_draw.c */
typedef struct { unsigned x,width,label,input,input_width,offset,cursor; } KmPromptPlace;
/* text and style may be NULL. The caller frees text. */
void km_prompt_place(KmPrompt *, unsigned area, unsigned width, KmPromptPlace *, char **text, KmStyle *style);
#endif
