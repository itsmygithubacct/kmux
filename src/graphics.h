/* SPDX-License-Identifier: MIT */
#ifndef KMUX_GRAPHICS_H
#define KMUX_GRAPHICS_H
#include "image_screen.h"
/* The images of one screen, from the inside, and the Kitty graphics protocol. For image_*.c, graphics*.c,
 * compose_images.c and their tests. */

/* A Sixel image on the visible area. */
typedef struct { KmImages *of; KmImage *image; uint64_t place; unsigned x,y,cols,rows; } KmSixelPlace;
/* Shows part of a Sixel image, and keeps the bottom if it is too high. bg is of the lines that scroll in. */
void km_images_put_sixel(KmScreen *, const char *bytes, size_t, unsigned cell_width, unsigned cell_height, int32_t bg);
char *km_images_sixel_text(unsigned cols, unsigned rows); /* what a terminal without images shows, \n after each line */

/* A placement of the Kitty protocol. */
typedef struct {
    KmImage *image; uint32_t id; uint64_t place;
    KmImagePlace how;
    /* line-added (of the grid, wrapping around) is its first row in the visible area, negative in the history. So
     * nothing changes when it scrolls there. While lines are moved (km_images_to_lines) it is the row in the grid. */
    uint32_t line; unsigned x;
    unsigned cut_top,cut_bottom;    /* rows that scrolled out of a region, for good */
    bool holders;                   /* U=1: a pattern for placeholders, without a position */
    uint64_t parent; int32_t dx,dy; /* relative to another placement, in cells; 0 for none */
    bool dead;                      /* while some are removed */
} KmPlacement;

typedef struct {                    /* an image that arrives in parts */
    bool on; char action; uint32_t image_id,number,place_id; unsigned quiet; KmImageStep step; KmPlacement put; bool still /* C=1 */;
    uint32_t parent_image,parent_place; size_t expected; bool failed; KmBuf data; unsigned held; uint8_t rest[4]; /* base64 */
} KmUpload;

struct KmImages {
    KmScreen *screen;               /* whose they are; NULL for a copy, where placements have the row in the grid */
    KmList sixels;                  /* KmSixelPlace, oldest first */
    KmList images;                  /* KmImage of the Kitty protocol, oldest first */
    KmPlacement *placements; size_t placement_count,placement_capacity; /* oldest first */
    size_t bytes,frame_bytes;       /* of the images: first data, and animation */
    KmUpload upload; uint32_t next_id;
};
KmImages *km_images_of(KmScreen *); /* makes them if there are none */

/* Limits in bytes, from the options. Images without a place go first, then the oldest. */
extern size_t km_graphics_limit,km_graphics_total_limit;
size_t km_graphics_total(void);

/* A command: what is after ESC _ G. Moves the cursor of the screen, which must have images from km_images_of() or none.
 * The answer is added to out, without anything if the program does not want one. */
typedef struct { unsigned cell_width,cell_height; int32_t bg; } KmGraphicsPane;
void km_graphics_command(KmScreen *, const KmGraphicsPane *, const char *, size_t, KmBuf *out);

/* Where the first cell of a placement is, in the visible area. False if it has no position. */
bool km_placement_position(const KmImages *, const KmPlacement *, int64_t *x, int64_t *y);

/* graphics_store.c */
enum { KM_IMAGES_MAX=4096, KM_PLACEMENTS_MAX=4096, KM_PARENTS_MAX=8 };
void km_images_drop_sixels(KmImages *);        /* image_sixel.c */
KmImage *km_images_find(const KmImages *, uint32_t id, uint32_t number); /* the newest with the number */
KmPlacement *km_images_find_place(const KmImages *, const KmImage *, uint32_t id); /* any if id is 0 */
KmPlacement *km_images_place(const KmImages *, uint64_t place);
/* Drops old images until so many bytes fit. For animation frames only those of other panes. */
bool km_images_make_room(KmImages *, size_t bytes, bool frames, const KmImage *keep);
void km_images_count(KmImages *, KmImage *, size_t bytes, bool frames, bool more); /* bytes that came or went */
void km_images_add(KmImages *, KmImage *);     /* takes it */
void km_images_drop(KmImages *, KmImage *);    /* with its placements */
KmPlacement *km_images_add_place(KmImages *, const KmPlacement *); /* takes no reference: it makes its own */
/* Removes placements and those relative to them. Images that lose the last one go too if they have no name, or
 * all with free_images. */
void km_images_drop_places(KmImages *, bool (*chosen)(const KmImages *, const KmPlacement *, const void *), const void *, bool free_images);
void km_images_forget_history(KmImages *);     /* placements above the oldest line */
KmImageStep *km_image_add_step(KmImage *);

/* graphics_data.c */
enum { KM_IMAGE_SIDE=10000 };                  /* most pixels in one direction, as Kitty */
size_t km_base64_add(KmBuf *, KmUpload *, const char *, size_t); /* bytes read; stops at what is not base64 */
bool km_png_size(const uint8_t *, size_t, unsigned *width, unsigned *height);
/* t=f, t or s. Every failure is the same for the program. */
bool km_graphics_read_file(char medium, const char *name, size_t offset, size_t size, size_t most, KmBuf *out);

/* graphics_frames.c */
typedef struct KmGraphicsKeys KmGraphicsKeys;
/* Merges changes of frames into the data they change, where that is possible, so that a video cannot grow. */
void km_image_compact(KmImages *, KmImage *);

/* graphics_pane.c: what the parser of a pane gets, as KmVtHost.graphics. */
struct KmPane;
void km_pane_graphics(struct KmPane *, char kind, const void *bytes, size_t);
#endif
