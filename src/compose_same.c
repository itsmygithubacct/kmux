/* SPDX-License-Identifier: MIT */
#include "compose_internal.h"
#include <string.h>

/* Whether a scene looks the same as the one before but for the lines on its screens and the cursor. What is added to
 * KmScene and changes the picture has to be compared here. */
typedef struct { unsigned cols,rows; } Size;
struct SceneCopy {
    KmScene scene; int32_t theme[KM_THEME_COLOURS]; bool themed;
    KmScenePane *panes; KmSceneScreen *screens; /* lines, menus and over, one after the other */
    Size *sizes;                                /* of the screen and the prompt of each pane, then of screens */
    uint64_t *palettes;
};

static size_t screen_count(const KmScene *s) { return s->line_count+s->menu_count+s->over_count; }
static const KmSceneScreen *screen_at(const KmScene *s, size_t i) {
    if(i<s->line_count) return &s->lines[i];
    i-=s->line_count; return i<s->menu_count?&s->menus[i]:&s->over[i-s->menu_count];
}
static Size size_of(const KmScreen *s) { return s?(Size){s->cols,s->rows}:(Size){0}; }
static uint64_t palette_of(const KmScenePane *p) { return p->palette?p->palette->revision:0; }

SceneCopy *scene_copy(const KmScene *s) {
    SceneCopy *c=km_alloc(sizeof(*c)); size_t screens=screen_count(s);
    c->scene=*s; c->themed=s->theme!=NULL; if(s->theme) memcpy(c->theme,s->theme,sizeof(c->theme));
    c->panes=km_alloc((s->pane_count+1)*sizeof(*c->panes)); c->palettes=km_alloc((s->pane_count+1)*sizeof(*c->palettes));
    c->screens=km_alloc((screens+1)*sizeof(*c->screens)); c->sizes=km_alloc((s->pane_count*2+screens+1)*sizeof(*c->sizes));
    for(size_t i=0;i<s->pane_count;++i) {
        c->panes[i]=s->panes[i]; c->palettes[i]=palette_of(&s->panes[i]);
        c->sizes[2*i]=size_of(s->panes[i].screen); c->sizes[2*i+1]=size_of(s->panes[i].prompt);
    }
    for(size_t i=0;i<screens;++i) { c->screens[i]=*screen_at(s,i); c->sizes[2*s->pane_count+i]=size_of(c->screens[i].screen); }
    return c;
}
void scene_copy_free(SceneCopy *c) {
    if(!c) return;
    km_free(c->panes); km_free(c->palettes); km_free(c->screens); km_free(c->sizes); km_free(c);
}

static bool same_size(Size a, Size b) { return a.cols==b.cols && a.rows==b.rows; }
static bool same_cell(const KmCell *a, const KmCell *b) {
    return a->size==b->size && a->width==b->width && a->flags==b->flags && a->attr==b->attr && a->fg==b->fg && a->bg==b->bg &&
        a->us==b->us && !memcmp(a->text,b->text,a->size<=KM_CELL_BYTES?a->size:KM_CELL_BYTES);
}
static bool same_pane(const KmScenePane *a, const KmScenePane *b) {
    /* Where a bar's slider is does not matter here: it counts as the content of the bar. */
    return a->x==b->x && a->y==b->y && a->cols==b->cols && a->rows==b->rows && a->floating==b->floating && a->index==b->index &&
        a->fg==b->fg && a->bg==b->bg && a->dim==b->dim && a->lines==b->lines && a->status==b->status && !a->prompt==!b->prompt &&
        !a->palette==!b->palette && a->bar.width==b->bar.width && a->bar.pad==b->bar.pad && a->bar.left==b->bar.left &&
        a->bar.overlay==b->bar.overlay && same_cell(&a->border,&b->border) && same_cell(&a->bar.style,&b->bar.style);
}
bool scene_same(const SceneCopy *c, const KmScene *b) {
    const KmScene *a=&c->scene;
    if(a->cols!=b->cols || a->rows!=b->rows || a->erases!=b->erases || a->status_lines!=b->status_lines || a->status_top!=b->status_top ||
       a->line_count!=b->line_count || a->menu_count!=b->menu_count || a->over_count!=b->over_count || a->pane_count!=b->pane_count ||
       a->window_cols!=b->window_cols || a->window_rows!=b->window_rows || a->view_x!=b->view_x || a->view_y!=b->view_y ||
       a->active!=b->active || a->marked!=b->marked || a->indicators!=b->indicators || a->halves!=b->halves ||
       (a->halves && a->halves_split!=b->halves_split) || !a->pane_status!=!b->pane_status || a->plain_bold!=b->plain_bold ||
       a->default_fg!=b->default_fg || a->default_bg!=b->default_bg || c->themed!=(b->theme!=NULL)) return false;
    if(b->theme && memcmp(c->theme,b->theme,sizeof(c->theme))) return false;
    if(!same_cell(&a->border,&b->border) || !same_cell(&a->inside,&b->inside) || !same_cell(&a->outside,&b->outside)) return false;
    for(size_t i=0;i<b->pane_count;++i) {
        const KmScenePane *p=&b->panes[i];
        if(!same_pane(&c->panes[i],p) || c->palettes[i]!=palette_of(p) || !same_size(c->sizes[2*i],size_of(p->screen)) ||
           !same_size(c->sizes[2*i+1],size_of(p->prompt))) return false;
    }
    for(size_t i=0;i<screen_count(b);++i) {
        const KmSceneScreen *now=screen_at(b,i),*then=&c->screens[i];
        if(now->x!=then->x || now->y!=then->y || !same_size(c->sizes[2*b->pane_count+i],size_of(now->screen))) return false;
    }
    return true;
}
