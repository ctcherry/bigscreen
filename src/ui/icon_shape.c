/* Vector icons laid out, snapped and rasterised as coverage; see icon_shape.h. */
#include "ui/icon_shape.h"

#include <math.h>

float bs_icon_snap_width(float width_px)
{
    float w = roundf(width_px);
    return w < 1 ? 1 : w;
}

float bs_icon_snap_pos(float p, float width)
{
    /* The nearest place with whole edges, a tie going away from the
     * centre; mirrored for p < 0, so an icon stays symmetric. */
    if (p < 0)
        return -bs_icon_snap_pos(-p, width);
    return floorf(p - width / 2 + 0.5f) + width / 2;
}

/* ---- The icons, in units (a box about 36 square for the rail's) ---------- */

typedef struct pt {
    float x, y;
} pt;

typedef struct builder {
    bs_icon_geom *g;
    float scale;
} builder;

static float snap(const builder *b, float units) { return bs_icon_snap_pos(units * b->scale, b->g->width); }

static void poly(builder *b, const pt *pts, int n)
{
    for (int i = 0; i + 1 < n && b->g->count < BS_ICON_MAX_PRIMS; i++)
        b->g->prims[b->g->count++] = (bs_icon_prim){snap(b, pts[i].x), snap(b, pts[i].y), snap(b, pts[i + 1].x),
                                                    snap(b, pts[i + 1].y), 0};
}

static void line(builder *b, float x0, float y0, float x1, float y1)
{
    const pt pts[] = {{x0, y0}, {x1, y1}};
    poly(b, pts, 2);
}

/* The centre snapped like a stroke's, the radius to whole pixels, so the
 * circle's left, right, top and bottom edges are on pixel boundaries. */
static void circle(builder *b, float cx, float cy, float r)
{
    if (b->g->count >= BS_ICON_MAX_PRIMS)
        return;
    float rp = roundf(r * b->scale);
    float x = snap(b, cx), y = snap(b, cy);
    b->g->prims[b->g->count++] = (bs_icon_prim){x, y, x, y, rp < 1 ? 1 : rp};
}

static float stroke_of(bs_icon icon)
{
    switch (icon) {
    case BS_ICON_TICK:
        return 3.4f;
    case BS_ICON_TICK_LARGE:
        return 4.5f;
    case BS_ICON_CANT_PLAY:
        return 32 * 0.12f;
    default:
        return 3.2f; /* the rail's */
    }
}

static void build(builder *b, bs_icon icon)
{
    switch (icon) {
    case BS_ICON_HOME: {
        const pt roof[] = {{-16, -1}, {0, -15}, {16, -1}};
        const pt walls[] = {{-11, -3}, {-11, 15}, {-3.5f, 15}, {-3.5f, 5}, {3.5f, 5}, {3.5f, 15}, {11, 15}, {11, -3}};
        poly(b, roof, 3);
        poly(b, walls, 8);
        break;
    }
    case BS_ICON_MOVIES: {
        const pt frame[] = {{-15, -15}, {15, -15}, {15, 15}, {-15, 15}, {-15, -15}};
        poly(b, frame, 5);
        line(b, -8, -15, -8, 15);
        line(b, 8, -15, 8, 15);
        for (int i = -1; i <= 1; i++) {
            float y = 8.0f * (float)i;
            line(b, -15, y, -8, y);
            line(b, 8, y, 15, y);
        }
        break;
    }
    case BS_ICON_SERIES: {
        const pt body[] = {{-17, -7}, {17, -7}, {17, 15}, {-17, 15}, {-17, -7}};
        const pt antenna[] = {{-8, -16}, {0, -8}, {8, -16}};
        poly(b, body, 5);
        poly(b, antenna, 3);
        break;
    }
    case BS_ICON_SEARCH:
        circle(b, -3, -3, 11);
        line(b, 5.5f, 5.5f, 15, 15);
        break;
    case BS_ICON_TICK: {
        const pt tick[] = {{-9, 1}, {-3, 7}, {9, -6}};
        poly(b, tick, 3);
        break;
    }
    case BS_ICON_TICK_LARGE: {
        const pt tick[] = {{-16, 1}, {-5, 12}, {17, -13}};
        poly(b, tick, 3);
        break;
    }
    case BS_ICON_CANT_PLAY: {
        /* As the ring and slash drawn before: the ring just outside a
         * 32-wide disc, the slash's round ends inside it. */
        float w = stroke_of(icon), k = 16 * 0.70710678f - w / 2;
        circle(b, 0, 0, 16 + w / 2);
        line(b, -k, -k, k, k);
        break;
    }
    default:
        break;
    }
}

void bs_icon_layout(bs_icon icon, float scale, bs_icon_geom *g)
{
    g->count = 0;
    g->width = bs_icon_snap_width(stroke_of(icon) * scale);
    builder b = {g, scale};
    build(&b, icon);
}

/* ---- Coverage ----------------------------------------------------------------- */

static float prim_distance(const bs_icon_prim *p, float x, float y)
{
    float dx = x - p->ax, dy = y - p->ay;
    if (p->r > 0)
        return fabsf(sqrtf(dx * dx + dy * dy) - p->r);
    float ex = p->bx - p->ax, ey = p->by - p->ay;
    float len2 = ex * ex + ey * ey;
    float t = len2 > 0 ? (dx * ex + dy * ey) / len2 : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    float qx = dx - ex * t, qy = dy - ey * t;
    return sqrtf(qx * qx + qy * qy);
}

float bs_icon_coverage(const bs_icon_geom *g, float x, float y)
{
    /* The distance to the union is the least distance to any stroke, so
     * overlapping strokes cover a pixel once. The same 1 px ramp as the
     * batch drawer's shapes: exact for an edge along a pixel row. */
    float d = INFINITY;
    for (int i = 0; i < g->count; i++) {
        float di = prim_distance(&g->prims[i], x, y);
        if (di < d)
            d = di;
    }
    float c = 0.5f - (d - g->width / 2);
    return c < 0 ? 0 : c > 1 ? 1 : c;
}

void bs_icon_bounds(const bs_icon_geom *g, int *x0, int *y0, int *x1, int *y1)
{
    float m = g->width / 2 + 1;
    float lx = INFINITY, ly = INFINITY, hx = -INFINITY, hy = -INFINITY;
    for (int i = 0; i < g->count; i++) {
        const bs_icon_prim *p = &g->prims[i];
        float r = p->r > 0 ? p->r : 0;
        float px0 = fminf(p->ax, p->bx) - r, px1 = fmaxf(p->ax, p->bx) + r;
        float py0 = fminf(p->ay, p->by) - r, py1 = fmaxf(p->ay, p->by) + r;
        lx = fminf(lx, px0), hx = fmaxf(hx, px1), ly = fminf(ly, py0), hy = fmaxf(hy, py1);
    }
    if (!g->count) {
        *x0 = *y0 = *x1 = *y1 = 0;
        return;
    }
    *x0 = (int)floorf(lx - m);
    *y0 = (int)floorf(ly - m);
    *x1 = (int)ceilf(hx + m);
    *y1 = (int)ceilf(hy + m);
}

void bs_icon_raster(const bs_icon_geom *g, int x0, int y0, int w, int h, unsigned char *px)
{
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            float c = bs_icon_coverage(g, (float)(x0 + i) + 0.5f, (float)(y0 + j) + 0.5f);
            px[(long)j * w + i] = (unsigned char)lroundf(c * 255.0f);
        }
}
