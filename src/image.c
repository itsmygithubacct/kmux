/* SPDX-License-Identifier: MIT */
#include "image.h"
#include "sixel.h"
#include <string.h>

KmBlob *km_blob_new(const void *bytes, size_t n) {
    KmBlob *b=km_alloc(sizeof(*b)+n); b->references=1; b->size=n; if(n) memcpy(b->bytes,bytes,n);
    return b;
}
KmBlob *km_blob_ref(KmBlob *b) { if(b) ++b->references; return b; }
void km_blob_unref(KmBlob *b) { if(b && !--b->references) km_free(b); }

uint64_t km_image_next_serial(void) { static uint64_t last; return ++last; }
KmImage *km_image_new(unsigned width, unsigned height) {
    KmImage *i=km_alloc(sizeof(*i)); i->references=1; i->serial=i->order=km_image_next_serial(); i->width=width; i->height=height;
    i->frames=1; i->gaps=km_alloc(sizeof(*i->gaps)); return i;
}
KmImage *km_image_ref(KmImage *i) { ++i->references; return i; }
void km_image_unref(KmImage *i) {
    if(!i || --i->references) return;
    for(size_t n=0;n<i->step_count;++n) km_blob_unref(i->steps[n].data);
    km_free(i->steps); km_free(i->gaps); km_sixel_free(i->sixel); km_free(i);
}
