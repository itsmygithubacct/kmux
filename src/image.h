/* SPDX-License-Identifier: MIT */
#ifndef KMUX_IMAGE_H
#define KMUX_IMAGE_H
#include "base.h"
/* Pictures in panes, from Sixel or the Kitty graphics protocol. docs/images.md describes the model. This header is
 * what screens, the compositor and the terminal writer share; image_screen.h and graphics.h belong to the panes. */

/* Bytes that never change while they are shared, so that a terminal can go on sending what the program has replaced already. */
typedef struct { unsigned references; size_t size; uint8_t bytes[]; } KmBlob;
KmBlob *km_blob_new(const void *, size_t);
KmBlob *km_blob_ref(KmBlob *);
void km_blob_unref(KmBlob *);

typedef enum { KM_PIXELS_RGB=24, KM_PIXELS_RGBA=32, KM_PIXELS_PNG=100 } KmPixels; /* as in the protocol */

/* An image is what was done to make it, in order: its first data, then animation frames and changes of them. A
 * terminal that has seen all up to one serial number only needs what is later. */
typedef enum { KM_STEP_ROOT, KM_STEP_FRAME, KM_STEP_COMPOSE, KM_STEP_REMOVE } KmImageStepKind;
typedef struct {
    KmImageStepKind kind; bool fresh; /* fresh: it makes a new frame, the last one */
    uint64_t created,serial;        /* serial grows when data is replaced; who has seen created must change it */
    KmBlob *data; KmPixels format; bool compressed; size_t size; /* of a PNG when it is not compressed */
    unsigned x,y,width,height;      /* of the data in the frame, in pixels; for COMPOSE of both rectangles */
    unsigned frame,base;            /* counted from 1. base: 0 is the background colour; for COMPOSE the source */
    unsigned from_x,from_y;         /* COMPOSE: in the source */
    uint32_t background; bool replace; /* else blend */
    int32_t gap;                    /* 0 for not given */
} KmImageStep;

struct KmSixel;
typedef struct KmImage {
    unsigned references; uint64_t serial; /* no two images of the server share one */
    uint64_t order;                 /* at the same height the higher one is on top; new data for an image keeps it */
    bool gone;                      /* its screen has dropped it: it is never placed again, and the data is freed */
    uint32_t id,number;             /* what the program calls it, 0 for nothing */
    unsigned width,height;          /* pixels */
    unsigned placed;                /* how often it is on its screen */
    KmImageStep *steps; size_t step_count,bytes;
    int32_t *gaps; unsigned frames; /* gaps of all frames, the first one too */
    unsigned current,state,loops;   /* of the animation: c, s and v of a=a; 0 for not given */
    uint64_t controlled;            /* serial of the last change of these and of gaps */
    struct KmSixel *sixel;          /* instead of steps */
} KmImage;
KmImage *km_image_new(unsigned width, unsigned height);
KmImage *km_image_ref(KmImage *);
void km_image_unref(KmImage *);
uint64_t km_image_next_serial(void);

/* How an image lies on the cells of its pane. */
typedef struct {
    unsigned cols,rows;             /* cells it covers */
    unsigned x,y,width,height;      /* the part of the image, in pixels */
    unsigned left,top;              /* pixels between the corner of the first cell and the picture */
    unsigned asked_cols,asked_rows; /* it is scaled to these; 0 is not given. Both 0: natural size */
    unsigned cell_width,cell_height;/* of the pane at that time */
    int32_t z;                      /* below 0 is under the text */
} KmImagePlace;

/* One rectangle of cells of a client that shows part of a placed image. The compositor makes them: a placement that
 * a floating pane or a menu covers in the middle becomes several. In drawing order, lowest first. */
typedef struct {
    KmImage *image;                 /* borrowed, as everything in a frame */
    uint64_t place;                 /* which placement; with from_x and from_y the same in the next frame */
    KmImagePlace how;
    unsigned x,y,cols,rows;         /* of the client */
    unsigned from_x,from_y;         /* the first cell of the placement that is seen */
    bool holders;                   /* shown by placeholder characters (KM_CELL_IMAGE), so without a position */
    unsigned pane;                  /* which one it is from, as they are stacked now */
} KmFrameImage;

/* The placeholder character, and the marks after it that stand for the numbers of row and column. */
enum { KM_HOLDER=0x10EEEE, KM_HOLDER_MARKS=297 };
uint32_t km_holder_mark(unsigned number);
int km_holder_number(uint32_t mark);            /* -1 if it is none */
#endif
