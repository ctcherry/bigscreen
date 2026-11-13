/*
 * Where glyphs go in the text atlas (text.c), with no GL: shelves (rows)
 * the full width of the atlas, each for glyphs of one height class, filled
 * left to right, top to bottom. When a glyph fits nowhere, the rows used
 * longest ago are emptied and reused (research #3) instead of the whole
 * atlas being cleared: one shelf of a fitting height (a taller one is cut
 * to the glyph's class, the rows below it a shelf of their own), or else a
 * run of shelves next to each other, merged. Rows drawn in the current frame are
 * never emptied, since quads already queued sample them. Only when every
 * way to fit the glyph is in use this frame does placing fail (text.c then
 * clears it all).
 */
#ifndef BS_UI_ATLAS_ALLOC_H
#define BS_UI_ATLAS_ALLOC_H

#include <stdbool.h>

#define BS_ATLAS_MAX_SHELVES 256

typedef struct bs_atlas_shelf {
    int y, h;  /* rows [y, y + h), then `gap` blank rows */
    int x;     /* where the next glyph goes */
    long used; /* the frame a glyph on it was last drawn in */
} bs_atlas_shelf;

typedef struct bs_atlas_alloc {
    int size; /* square, in pixels */
    int gap;  /* blank pixels between glyphs (bilinear filtering) */
    bs_atlas_shelf shelves[BS_ATLAS_MAX_SHELVES]; /* by y */
    int count;
    int next_y; /* where the next new shelf starts */
} bs_atlas_alloc;

typedef struct bs_atlas_place {
    int x, y;
    /* Rows [empty_y0, empty_y1) were emptied to make room: the glyphs there
     * go, and the rows should be zeroed. Equal: nothing was. */
    int empty_y0, empty_y1;
} bs_atlas_place;

void bs_atlas_alloc_init(bs_atlas_alloc *a, int size, int gap);
/* A w x h glyph drawn in frame `frame`: where it goes. False when there is
 * no room without emptying rows used in this frame. `may_empty` false:
 * only free room (ahead of need). */
bool bs_atlas_alloc_place(bs_atlas_alloc *a, int w, int h, long frame, bool may_empty, bs_atlas_place *out);
/* The glyph at row y was drawn in `frame`. */
void bs_atlas_alloc_touch(bs_atlas_alloc *a, int y, long frame);
/* The height class a glyph of height h gets a shelf of. */
int bs_atlas_alloc_class(int h);

#endif
