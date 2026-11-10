/*
 * Where glyphs go in the text atlas (text.c), with no GL: shelves (rows)
 * the full width of the atlas, each for glyphs of one height class, filled
 * left to right. When a glyph fits nowhere, the shelf of a fitting height
 * used longest ago is emptied and reused (research #3), instead of the
 * whole atlas being cleared; a shelf used in the current frame is never
 * emptied, since quads already queued sample it. Only when every fitting
 * shelf is in use this frame does placing fail (text.c then clears it all).
 */
#ifndef BS_UI_ATLAS_ALLOC_H
#define BS_UI_ATLAS_ALLOC_H

#include <stdbool.h>

#define BS_ATLAS_MAX_SHELVES 256

typedef struct bs_atlas_shelf {
    int y, h; /* rows [y, y + h) */
    int x;    /* where the next glyph goes */
    long used; /* the frame a glyph on it was last drawn in */
} bs_atlas_shelf;

typedef struct bs_atlas_alloc {
    int size; /* square, in pixels */
    int gap;  /* blank pixels between glyphs (bilinear filtering) */
    bs_atlas_shelf shelves[BS_ATLAS_MAX_SHELVES];
    int count;
    int next_y; /* where the next new shelf starts */
} bs_atlas_alloc;

typedef struct bs_atlas_place {
    int x, y, shelf;
    int emptied; /* the shelf emptied to make room (its glyphs must go), or -1 */
} bs_atlas_place;

void bs_atlas_alloc_init(bs_atlas_alloc *a, int size, int gap);
/* A w x h glyph drawn in frame `frame`: where it goes. False when there is
 * no room without emptying a shelf used in this frame. */
bool bs_atlas_alloc_place(bs_atlas_alloc *a, int w, int h, long frame, bs_atlas_place *out);
/* A glyph on `shelf` was drawn in `frame`. */
void bs_atlas_alloc_touch(bs_atlas_alloc *a, int shelf, long frame);
/* The height class a glyph of height h gets a shelf of. */
int bs_atlas_alloc_class(int h);

#endif
