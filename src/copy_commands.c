/* SPDX-License-Identifier: ISC */
/* The commands of copy mode, for send-keys -X, following window-copy.c of tmux 3.8a.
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
#include "copy_internal.h"
#include "jobs.h"
#include "utf8.h"
#include <string.h>
#include <strings.h>

/* One command. leave is set by those that can end the mode. */
typedef struct { Copy *copy; const KmScope *scope; const KmArgs *args,*outer; /* its own, and those of send-keys */ const KmMouse *mouse; int how; bool leave; } Call;
static const char *value(const Call *k, unsigned i) { return km_args_string(k->args,i); }
static const char *separators(const Call *k) { return km_options_string(k->scope->session?k->scope->session->options:km_server.session_options,"word-separators"); }

/* ---- repeating. Counts can be up to 4294967295, so it ends when nothing changes any more, or after some seconds.
 * A search can stay where it is and only find new marks, and go on the next time. The second time it is the end. */
typedef struct { Copy before; uint64_t until; unsigned left,same; } Repeat;
static bool unchanged(const Copy *a, const Copy *b) {
    return a->cx==b->cx && a->cy==b->cy && a->oy==b->oy && a->last_cx==b->last_cx && a->last_length==b->last_length && a->follows==b->follows &&
           a->lines==b->lines && a->start.x==b->start.x && a->start.line==b->start.line && a->end.x==b->end.x && a->end.line==b->end.line;
}
static bool again(Copy *c, Repeat *r) {
    if(!r->until) { r->until=km_now_ms()+COPY_TIME_LIMIT_MS; r->left=c->repeat; }
    else {
        r->same=unchanged(&r->before,c)?r->same+1:0;
        if(r->same==2 || (!(r->left&63) && km_now_ms()>r->until)) return false;
    }
    r->before=*c;
    return r->left && r->left--;
}
#define REPEAT(c) for(Repeat r_={.until=0};again((c),&r_);)

/* ---- moving */
enum { UP, DOWN, LEFT, RIGHT, HALF_UP, HALF_DOWN, PAGE_UP, PAGE_DOWN, HALF_DOWN_LEAVE, PAGE_DOWN_LEAVE, PARAGRAPH_UP, PARAGRAPH_DOWN,
       NEXT_WORD, NEXT_WORD_END, PREVIOUS_WORD, NEXT_SPACE, NEXT_SPACE_END, PREVIOUS_SPACE, BRACKET_BACK, BRACKET_FORWARD };
static void move(Call *k) {
    Copy *c=k->copy; const char *words=k->how==NEXT_WORD || k->how==NEXT_WORD_END || k->how==PREVIOUS_WORD?separators(k):"";
    REPEAT(c) switch(k->how) {
    case UP: copy_up(c,false); break;
    case DOWN: copy_down(c,false); break;
    case LEFT: copy_left(c); break;
    case RIGHT: copy_right(c,c->selected && c->rectangle); break;
    case HALF_UP: case PAGE_UP: copy_page_up(c,k->how==HALF_UP); break;
    case HALF_DOWN: case PAGE_DOWN: case HALF_DOWN_LEAVE: case PAGE_DOWN_LEAVE:
        k->leave=copy_page_down(c,k->how==HALF_DOWN || k->how==HALF_DOWN_LEAVE,k->how==HALF_DOWN_LEAVE || k->how==PAGE_DOWN_LEAVE || c->leave_at_end);
        if(k->leave) return;
        break;
    case PARAGRAPH_UP: copy_paragraph_up(c); break;
    case PARAGRAPH_DOWN: copy_paragraph_down(c); break;
    case NEXT_WORD: case NEXT_SPACE: copy_next_word(c,words); break;
    case NEXT_WORD_END: case NEXT_SPACE_END: copy_next_word_end(c,words,false); break;
    case PREVIOUS_WORD: case PREVIOUS_SPACE: copy_previous_word(c,words,true); break;
    case BRACKET_BACK: copy_bracket_back(c); break;
    case BRACKET_FORWARD: if(!copy_bracket_forward(c)) return; break;
    }
}
static void down_or_leave(Call *k) {
    unsigned cy=k->copy->cy; k->how=DOWN; move(k);
    k->leave=cy==k->copy->cy && !k->copy->oy;
}
static void start_of_line(Call *k) { copy_start_of_line(k->copy); }
static void end_of_line(Call *k) { copy_end_of_line(k->copy); }
static void indentation(Call *k) { copy_indentation(k->copy); }
enum { TOP, MIDDLE, BOTTOM };
static unsigned row(const Copy *c, int where) { unsigned last=c->screen->rows-1; return where==TOP?0:where==MIDDLE?last/2:last; }
static void to_row(Call *k) { Copy *c=k->copy; c->cx=0; c->cy=row(c,k->how); copy_select_update(c,false); }
static void centre(Call *k) {
    Copy *c=k->copy; copy_set_cursor(c,k->how?c->cx:c->pane->cols/2,k->how?c->pane->rows/2:c->cy); copy_select_update(c,false);
}
static void to_end(Call *k) {
    Copy *c=k->copy; unsigned line=copy_line(c),before=c->oy;
    if(k->how==TOP) {
        if(c->lines==LINES_DOWN && line==c->start.line) copy_other_end(c);
        c->cx=c->cy=0; c->oy=copy_history(c);
    } else {
        if(c->lines==LINES_UP && line==c->end.line) copy_other_end(c);
        c->cy=c->screen->rows-1; c->oy=0; c->cx=copy_limit(c,copy_line(c),false);
    }
    copy_marks_scrolled(c); copy_select_update(c,false);
    if(c->oy!=before) km_pane_show_bar(c->pane);
}
static void to_line(Call *k) { if(*value(k,0)) copy_go_line(k->copy,value(k,0)); }
static void set_mark(Call *k) { Copy *c=k->copy; c->mark=(Place){c->cx,copy_line(c)}; c->show_mark=true; }
static void to_mark(Call *k) { copy_to_mark(k->copy); }
static void prompt(Call *k) { copy_prompt(k->copy,k->how==DOWN,km_args_has(k->args,'o')); }

static void jump_repeatedly(Copy *c, Jump jump) { REPEAT(c) copy_do_jump(c,jump); }
static void jump(Call *k) {
    const char *to=value(k,0); Copy *c=k->copy; if(!*to) return;
    km_utf8_next(to,strlen(to),&c->jump_to); c->jump=(Jump)k->how; jump_repeatedly(c,c->jump);
}
static void jump_again(Call *k) {
    static const Jump other[]={[JUMP_TO]=JUMP_BACK_TO,[JUMP_BACK_TO]=JUMP_TO,[JUMP_BEFORE]=JUMP_BACK_AFTER,[JUMP_BACK_AFTER]=JUMP_BEFORE};
    if(k->copy->jump!=JUMP_NONE) jump_repeatedly(k->copy,k->how?other[k->copy->jump]:k->copy->jump);
}

/* ---- scrolling */
/* With a selection that the mouse is not making now, only the view moves. */
static bool only_view(Call *k, bool down) {
    Copy *c=k->copy; const KmClient *client=k->scope->client;
    if(!c->selected || (client && client->dragging)) return false;
    c->follows=FOLLOWS_NOTHING; c->lines=LINES_NONE;
    if(down) copy_scroll_up(c,c->repeat); else copy_scroll_down(c,c->repeat);
    return true;
}
static void scroll_up(Call *k) { Copy *c=k->copy; if(c->oy!=copy_history(c) && !only_view(k,false)) REPEAT(c) copy_up(c,true); }
static void scroll_down(Call *k) {
    Copy *c=k->copy; bool leave=k->how || c->leave_at_end;
    if(!c->oy && !k->how) { k->leave=leave && !c->selected; return; }
    if(only_view(k,true)) return;
    REPEAT(c) copy_down(c,true);
    k->leave=!c->oy && (k->how || (leave && !c->selected));
}
/* Moves the line of the cursor to a row of the view, if there is enough text for that. */
static void scroll_line(Call *k) {
    Copy *c=k->copy; unsigned to=row(c,k->how),from=c->cy;
    if(from>to && c->oy>=from-to) { copy_scroll_up(c,from-to); c->cy=to; }
    else if(from<to && copy_top(c)>=to-from) { copy_scroll_down(c,to-from); c->cy=to; }
    copy_select_update_view(c);
}
/* The same, as far as possible; first the middle, then the top, then the bottom. */
static void recentre(Call *k) {
    Copy *c=k->copy; unsigned line=copy_line(c);
    if(c->recentre_line!=line) { c->recentre=RECENTRE_MIDDLE; c->recentre_line=line; }
    unsigned to=row(c,c->recentre==RECENTRE_MIDDLE?MIDDLE:c->recentre==RECENTRE_TOP?TOP:BOTTOM);
    c->recentre=c->recentre==RECENTRE_MIDDLE?RECENTRE_TOP:c->recentre==RECENTRE_TOP?RECENTRE_BOTTOM:RECENTRE_MIDDLE;
    if(c->cy<to) copy_scroll_down(c,to-c->cy); else copy_scroll_up(c,c->cy-to);
    c->cy=line-copy_top(c); copy_select_update_view(c);
}
static void scroll_to_mouse(Call *k) {
    if(k->mouse) km_copy_scroll_to_mouse(k->copy->pane,k->scope->client,k->mouse,km_args_has(k->args,'e'));
}

/* ---- selecting */
static void begin_selection(Call *k) {
    Copy *c=k->copy; if(k->mouse) { km_copy_start_drag(k->scope->client,k->mouse); return; }
    c->lines=LINES_NONE; c->by=SELECT_CHAR; copy_select_start(c);
}
static void stop_selection(Call *k) { Copy *c=k->copy; c->follows=FOLLOWS_NOTHING; c->lines=LINES_NONE; c->by=SELECT_CHAR; }
static void clear_selection(Call *k) { copy_select_clear(k->copy); }
static void other_end(Call *k) { k->copy->by=SELECT_CHAR; if(k->copy->repeat&1) copy_other_end(k->copy); }
static void rectangle(Call *k) { copy_set_rectangle(k->copy,k->how<0?!k->copy->rectangle:k->how); }
static void select_line(Call *k) {
    Copy *c=k->copy; copy_select_line(c); if(c->repeat<2) return;
    --c->repeat; REPEAT(c) { copy_down(c,false); copy_end_of_line(c); }
}
static void select_word(Call *k) { copy_select_word(k->copy,separators(k)); }
static void selection_mode(Call *k) {
    static const struct { const char *name,*letter; SelectBy by; } names[]={{"char","c",SELECT_CHAR},{"word","w",SELECT_WORD},{"line","l",SELECT_LINE}};
    const char *name=value(k,0); if(!name) name="char";
    for(size_t i=0;i<KM_COUNT(names);++i) if(!strcasecmp(name,names[i].name) || !strcasecmp(name,names[i].letter)) copy_select_mode(k->copy,names[i].by,separators(k));
}

/* ---- copying */
enum { KEEP, CLEAR, LEAVE, PIPE=4 };         /* what happens to the selection; and to a program first */
static void run_nothing(void *data, KmBuf *rest, int status) { (void)data; (void)rest; (void)status; }
static void copy_out(Call *k, bool pipe, bool buffer) {
    static const KmJobCallbacks callbacks={.done=run_nothing};
    const char *program=pipe?value(k,0):NULL,*prefix=buffer?value(k,pipe):NULL; KmSession *session=k->scope->session; KmBuf text={0};
    char *name=prefix?km_format_text(k->scope,prefix):NULL,*command=program && *program?km_format_text(k->scope,program):NULL;
    bool any=copy_selection(k->copy,&text);
    if(pipe) {
        const char *run=command && *command?command:km_options_string(km_server.options,"copy-command");
        KmJob *job=run && *run?km_job_run(run,NULL,session,NULL,KM_JOB_NO_WAIT,&callbacks,NULL):NULL;
        if(job && any) km_job_write(job,km_buf_data(&text),km_buf_length(&text));
    }
    if(any && buffer) copy_to_buffer(k->copy,name,&text,!km_args_has(k->args,'P'),!km_args_has(k->args,'C'));
    km_buf_free(&text); km_free(name); km_free(command);
}
static void after_copy(Call *k) { int then=k->how&3; if(then!=KEEP) copy_select_clear(k->copy); k->leave=then==LEAVE; }
static void copy_selected(Call *k) { copy_out(k,k->how&PIPE,true); after_copy(k); }
static void pipe_selected(Call *k) { copy_out(k,true,false); after_copy(k); }
static void append(Call *k) { copy_append(k->copy); after_copy(k); }
/* From the cursor, or the start of its line, to the end of the line. The cursor stays. */
static void copy_to_end(Call *k) {
    Copy *c=k->copy; unsigned cx=c->cx,cy=c->cy,oy=c->oy;
    copy_select_start(c);
    if(c->repeat>1) { --c->repeat; REPEAT(c) copy_down(c,false); }
    copy_end_of_line(c); copy_out(k,k->how&PIPE,true);
    if((k->how&3)==LEAVE) { k->leave=true; return; }
    copy_select_clear(c); c->cx=cx; c->cy=cy; c->oy=oy;
}
static void copy_whole_line(Call *k) {
    Copy *c=k->copy; unsigned cx=c->cx,cy=c->cy,oy=c->oy;
    c->by=SELECT_CHAR; copy_start_of_line(c); copy_to_end(k);
    if(!k->leave) { c->cx=cx; c->cy=cy; c->oy=oy; }
}

/* ---- searching */
static void set_search(Copy *c, const char *text) { char *copy=km_strdup(text); km_free(c->search); c->search=copy; }
static bool search_repeatedly(Copy *c, bool down, bool regex) {
    bool found=false; REPEAT(c) { found=copy_search(c,down,regex); if(!found) break; }
    return found;
}
enum { REGEX=2 };                            /* with UP or DOWN */
static void search(Call *k) {
    const char *text=value(k,0); Copy *c=k->copy; bool down=k->how&DOWN,regex=k->how&REGEX;
    if(!text || !*text) return;
    if(km_args_has(k->outer,'F')) {
        KmScope scope=km_scope(NULL,NULL,NULL,c->pane); char *expanded=km_format_text(&scope,text);
        if(*expanded) set_search(c,expanded);
        bool nothing=!*expanded; km_free(expanded); if(nothing) return;
    } else set_search(c,text);
    c->search_type=down?SEARCH_DOWN:SEARCH_UP; c->search_regex=regex; c->timed_out=false;
    search_repeatedly(c,down,regex);
}
static void search_again(Call *k) {
    Copy *c=k->copy; if(c->search_type!=SEARCH_NONE) search_repeatedly(c,(c->search_type==SEARCH_DOWN)!=k->how,c->search_regex);
}
/* The first character says where to: + and - are the keys to go on in the prompt, = is any other change. A
 * different text is looked for from where the search began. */
static void search_incremental(Call *k) {
    const char *text=value(k,0); Copy *c=k->copy; c->timed_out=false;
    char where=*text; if(where) ++text;
    if(!c->has_search_start) { c->has_search_start=true; c->search_x=c->cx; c->search_y=c->cy; c->search_oy=c->oy; }
    else if(c->search && strcmp(text,c->search)) {
        c->cy=c->search_y; c->oy=c->search_oy; copy_marks_scrolled(c);
        c->cx=copy_limit(c,copy_line(c),false); /* not the column where it began, as in tmux */
    }
    if(!*text) { copy_marks_clear(c); return; }
    if(where!='=' && where!='+' && where!='-') return;
    bool down=where=='='?k->how==DOWN:where=='+';
    c->search_type=down?SEARCH_DOWN:SEARCH_UP; c->search_regex=false; set_search(c,text);
    if(!copy_search(c,down,false)) copy_marks_clear(c);
}

/* ---- settings */
static bool turned(int how, bool now) { return how<0?!now:how; } /* 0 off, 1 on, -1 the other */
static void exit_at_end(Call *k) { k->copy->leave_at_end=turned(k->how,k->copy->leave_at_end); }
static void refreshing(Call *k) { copy_set_refresh(k->copy,turned(k->how,k->copy->refreshing)); }
static void refresh_now(Call *k) { if(copy_can_refresh(k->copy)) copy_refresh(k->copy); }
static void position(Call *k) { k->copy->hide_position=!k->copy->hide_position; }
static void numbers(Call *k) { copy_set_numbers(k->copy,turned(k->how,copy_numbers(k->copy)!=NUMBERS_OFF),true); }
static void cancel(Call *k) { k->leave=true; }

/* ---- the table */
enum { NEVER, ALWAYS, EMACS, READ=4 };       /* when marks go away; and allowed for read-only clients */
static const struct { const char *name,*flags; int least,most,rules; void (*run)(Call *); int how; } commands[]={
    {"append-selection","",0,0,ALWAYS,append,CLEAR},
    {"append-selection-and-cancel","",0,0,ALWAYS,append,LEAVE},
    {"back-to-indentation","",0,0,ALWAYS|READ,indentation,0},
    {"begin-selection","",0,0,ALWAYS,begin_selection,0},
    {"bottom-line","",0,0,EMACS|READ,to_row,BOTTOM},
    {"cancel","",0,0,ALWAYS|READ,cancel,0},
    {"clear-selection","",0,0,ALWAYS,clear_selection,0},
    {"copy-end-of-line","CP",0,1,ALWAYS,copy_to_end,CLEAR},
    {"copy-end-of-line-and-cancel","CP",0,1,ALWAYS,copy_to_end,LEAVE},
    {"copy-pipe-end-of-line","CP",0,2,ALWAYS,copy_to_end,PIPE|CLEAR},
    {"copy-pipe-end-of-line-and-cancel","CP",0,2,ALWAYS,copy_to_end,PIPE|LEAVE},
    {"copy-line","CP",0,1,ALWAYS,copy_whole_line,CLEAR},
    {"copy-line-and-cancel","CP",0,1,ALWAYS,copy_whole_line,LEAVE},
    {"copy-pipe-line","CP",0,2,ALWAYS,copy_whole_line,PIPE|CLEAR},
    {"copy-pipe-line-and-cancel","CP",0,2,ALWAYS,copy_whole_line,PIPE|LEAVE},
    {"copy-pipe-no-clear","CP",0,2,NEVER,copy_selected,PIPE|KEEP},
    {"copy-pipe","CP",0,2,ALWAYS,copy_selected,PIPE|CLEAR},
    {"copy-pipe-and-cancel","CP",0,2,ALWAYS,copy_selected,PIPE|LEAVE},
    {"copy-selection-no-clear","CP",0,1,NEVER,copy_selected,KEEP},
    {"copy-selection","CP",0,1,ALWAYS,copy_selected,CLEAR},
    {"copy-selection-and-cancel","CP",0,1,ALWAYS,copy_selected,LEAVE},
    {"cursor-down","",0,0,EMACS|READ,move,DOWN},
    {"cursor-down-and-cancel","",0,0,ALWAYS|READ,down_or_leave,0},
    {"cursor-left","",0,0,EMACS|READ,move,LEFT},
    {"cursor-right","",0,0,EMACS|READ,move,RIGHT},
    {"cursor-up","",0,0,EMACS|READ,move,UP},
    {"cursor-centre-vertical","",0,0,EMACS|READ,centre,1},
    {"cursor-centre-horizontal","",0,0,EMACS|READ,centre,0},
    {"end-of-line","",0,0,EMACS|READ,end_of_line,0},
    {"goto-line","",1,1,EMACS|READ,to_line,0},
    {"halfpage-down","",0,0,EMACS|READ,move,HALF_DOWN},
    {"halfpage-down-and-cancel","",0,0,ALWAYS|READ,move,HALF_DOWN_LEAVE},
    {"halfpage-up","",0,0,EMACS|READ,move,HALF_UP},
    {"history-bottom","",0,0,EMACS|READ,to_end,BOTTOM},
    {"history-top","",0,0,EMACS|READ,to_end,TOP},
    {"jump-again","",0,0,EMACS,jump_again,0},
    {"jump-backward","",1,1,EMACS,jump,JUMP_BACK_TO},
    {"jump-forward","",1,1,EMACS,jump,JUMP_TO},
    {"jump-reverse","",0,0,EMACS,jump_again,1},
    {"jump-to-backward","",1,1,EMACS,jump,JUMP_BACK_AFTER},
    {"jump-to-forward","",1,1,EMACS,jump,JUMP_BEFORE},
    {"jump-to-mark","",0,0,ALWAYS|READ,to_mark,0},
    {"line-numbers-on","",0,0,NEVER|READ,numbers,1},
    {"line-numbers-off","",0,0,NEVER|READ,numbers,0},
    {"line-numbers-toggle","",0,0,NEVER|READ,numbers,-1},
    {"next-prompt","o",0,0,ALWAYS|READ,prompt,DOWN},
    {"previous-prompt","o",0,0,ALWAYS|READ,prompt,UP},
    {"middle-line","",0,0,EMACS|READ,to_row,MIDDLE},
    {"next-matching-bracket","",0,0,ALWAYS|READ,move,BRACKET_FORWARD},
    {"next-paragraph","",0,0,EMACS|READ,move,PARAGRAPH_DOWN},
    {"next-space","",0,0,EMACS|READ,move,NEXT_SPACE},
    {"next-space-end","",0,0,EMACS|READ,move,NEXT_SPACE_END},
    {"next-word","",0,0,EMACS|READ,move,NEXT_WORD},
    {"next-word-end","",0,0,EMACS|READ,move,NEXT_WORD_END},
    {"other-end","",0,0,EMACS,other_end,0},
    {"page-down","",0,0,EMACS|READ,move,PAGE_DOWN},
    {"page-down-and-cancel","",0,0,ALWAYS|READ,move,PAGE_DOWN_LEAVE},
    {"page-up","",0,0,EMACS|READ,move,PAGE_UP},
    {"pipe-no-clear","",0,1,NEVER,pipe_selected,KEEP},
    {"pipe","",0,1,ALWAYS,pipe_selected,CLEAR},
    {"pipe-and-cancel","",0,1,ALWAYS,pipe_selected,LEAVE},
    {"previous-matching-bracket","",0,0,ALWAYS|READ,move,BRACKET_BACK},
    {"previous-paragraph","",0,0,EMACS|READ,move,PARAGRAPH_UP},
    {"previous-space","",0,0,EMACS|READ,move,PREVIOUS_SPACE},
    {"previous-word","",0,0,EMACS|READ,move,PREVIOUS_WORD},
    {"recentre-top-bottom","",0,0,ALWAYS|READ,recentre,0},
    {"rectangle-on","",0,0,ALWAYS,rectangle,1},
    {"rectangle-off","",0,0,ALWAYS,rectangle,0},
    {"rectangle-toggle","",0,0,ALWAYS,rectangle,-1},
    {"refresh-on","",0,0,NEVER|READ,refreshing,1},
    {"refresh-off","",0,0,NEVER|READ,refreshing,0},
    {"refresh-now","",0,0,NEVER|READ,refresh_now,0},
    {"refresh-toggle","",0,0,NEVER|READ,refreshing,-1},
    {"scroll-bottom","",0,0,ALWAYS|READ,scroll_line,BOTTOM},
    {"scroll-down","",0,0,EMACS|READ,scroll_down,0},
    {"scroll-down-and-cancel","",0,0,ALWAYS|READ,scroll_down,1},
    {"scroll-exit-on","",0,0,ALWAYS,exit_at_end,1},
    {"scroll-exit-off","",0,0,ALWAYS,exit_at_end,0},
    {"scroll-exit-toggle","",0,0,ALWAYS,exit_at_end,-1},
    {"scroll-middle","",0,0,ALWAYS|READ,scroll_line,MIDDLE},
    {"scroll-to-mouse","e",0,0,EMACS|READ,scroll_to_mouse,0},
    {"scroll-top","",0,0,ALWAYS|READ,scroll_line,TOP},
    {"scroll-up","",0,0,EMACS|READ,scroll_up,0},
    {"search-again","",0,0,ALWAYS,search_again,0},
    {"search-backward","",0,1,ALWAYS,search,UP|REGEX},
    {"search-backward-text","",0,1,ALWAYS,search,UP},
    {"search-backward-incremental","",1,1,ALWAYS,search_incremental,UP},
    {"search-forward","",0,1,ALWAYS,search,DOWN|REGEX},
    {"search-forward-text","",0,1,ALWAYS,search,DOWN},
    {"search-forward-incremental","",1,1,ALWAYS,search_incremental,DOWN},
    {"search-reverse","",0,0,ALWAYS,search_again,1},
    {"select-line","",0,0,ALWAYS,select_line,0},
    {"select-word","",0,0,ALWAYS,select_word,0},
    {"selection-mode","",0,1,ALWAYS,selection_mode,0},
    {"set-mark","",0,0,ALWAYS|READ,set_mark,0},
    {"start-of-line","",0,0,EMACS|READ,start_of_line,0},
    {"stop-selection","",0,0,ALWAYS,stop_selection,0},
    {"toggle-position","",0,0,NEVER|READ,position,0},
    {"top-line","",0,0,EMACS|READ,to_row,TOP},
};

/* Arguments that are wrong make tmux do nothing, without an error. */
static KmArgs *own_arguments(size_t command, const KmArgs *from) {
    KmArgSpec spec={commands[command].flags,commands[command].least,commands[command].most,NULL}; unsigned n=km_args_count(from); char *error=NULL;
    KmArg *values=km_alloc(n*sizeof(*values));
    for(unsigned i=0;i<n;++i) values[i].string=km_strdup(km_args_string(from,i));
    KmArgs *args=km_args_parse(&spec,values,n,&error);
    km_free(values); km_free(error);
    return args;
}
void copy_command(KmPane *p, const KmScope *scope, KmArgs *from, const KmMouse *mouse) {
    Copy *c=p->mode_data; const char *name=km_args_string(from,0); Call call={.copy=c,.scope=scope,.outer=from,.mouse=mouse}; int clear=NEVER; size_t i=0;
    if(!name) return;
    if(mouse) { unsigned button=mouse->button&~(4u|8u|16u|32u); if(button!=64 && button!=65) copy_mouse_move(mouse); }
    while(i<KM_COUNT(commands) && strcmp(commands[i].name,name)) ++i;
    if(i<KM_COUNT(commands)) {
        if(scope->client && scope->client->flags&KM_CLIENT_READONLY && !(commands[i].rules&READ)) { km_client_message(scope->client,-1,"client is read-only"); return; }
        KmArgs *args=own_arguments(i,from);
        if(args) {
            clear=commands[i].rules&~READ; call.args=args; call.how=commands[i].how;
            commands[i].run(&call); km_args_free(args);
            if(p->mode_data!=c) return; /* scroll-to-mouse has ended the mode */
        }
    }
    if(strncmp(name,"search-",7) && c->marks_state!=MARKS_NONE && (clear==ALWAYS || (clear==EMACS && !copy_vi_keys(c)))) {
        copy_marks_clear(c); c->has_search_start=false;
    }
    c->repeat=1;
    if(call.leave) km_mode_close(p); else copy_draw(c);
}
