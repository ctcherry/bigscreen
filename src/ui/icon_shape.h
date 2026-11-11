/*
 * Vector icons as coverage (ticket 35), with no GL: the rail's icons, the
 * Watched ticks and the can't-play mark, each a few strokes of one width
 * with round joins and caps.
 *
 * An icon is laid out at a given scale (pixels per icon unit: the view's
 * scale times the size it is drawn at) with its strokes snapped to whole
 * pixels: the width rounded to whole pixels, and every point placed so a
 * stroke's edges fall on pixel boundaries, so horizontal and vertical
 * strokes come out with no grey edge. The coverage of a pixel is that of
 * the whole stroked path (the union of its strokes, from the distance to
 * the nearest one), so where strokes join or cross it never adds up: one
 * shape, drawn once (icons.c) at any colour and alpha.
 *
 * Coordinates are pixels from the icon's centre, which sits on a pixel
 * corner; y down.
 */
#ifndef BS_UI_ICON_SHAPE_H
#define BS_UI_ICON_SHAPE_H

typedef enum bs_icon {
    BS_ICON_HOME,
    BS_ICON_MOVIES,
    BS_ICON_SERIES,
    BS_ICON_SEARCH,
    BS_ICON_TICK,       /* a card's Watched tick, about 18 units across */
    BS_ICON_TICK_LARGE, /* the Series page's, about 33 across */
    BS_ICON_CANT_PLAY,  /* a circle with a slash, for a disc 32 units across */
    BS_ICON_COUNT
} bs_icon;

/* A segment from a to b, or with r > 0 a circle of radius r about a. */
typedef struct bs_icon_prim {
    float ax, ay, bx, by, r;
} bs_icon_prim;

#define BS_ICON_MAX_PRIMS 24

typedef struct bs_icon_geom {
    bs_icon_prim prims[BS_ICON_MAX_PRIMS];
    int count;
    float width; /* the stroke, whole pixels */
} bs_icon_geom;

/* A stroke `width_px` wide, in whole pixels (at least 1). */
float bs_icon_snap_width(float width_px);
/* Where a stroke `width` (whole pixels) wide through p (pixels from the
 * centre) goes, so its edges are whole: odd widths on a pixel's middle,
 * even ones on its edge; the nearest such place, a tie going away from
 * the centre. Symmetric about 0 (but for an odd width at 0 itself, which
 * goes to +0.5). */
float bs_icon_snap_pos(float p, float width);

/* The icon laid out at `scale` pixels per unit, snapped. */
void bs_icon_layout(bs_icon icon, float scale, bs_icon_geom *g);
/* The coverage, 0..1, of the pixel whose centre is (x, y). */
float bs_icon_coverage(const bs_icon_geom *g, float x, float y);
/* The pixels any coverage falls in: x in [*x0, *x1), y in [*y0, *y1). */
void bs_icon_bounds(const bs_icon_geom *g, int *x0, int *y0, int *x1, int *y1);
/* Fills a w x h bitmap (row stride w) whose top-left pixel is (x0, y0). */
void bs_icon_raster(const bs_icon_geom *g, int x0, int y0, int w, int h, unsigned char *px);

#endif
