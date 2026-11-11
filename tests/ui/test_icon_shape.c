/* The vector icons' layout and coverage (src/ui/icon_shape.c, ticket 35):
 * strokes snapped to whole pixels, so axis-aligned edges have no grey; and
 * one coverage for the whole path, so where strokes join or cross it is
 * the most any stroke gives, never their sum. */
#include "../test.h"
#include "ui/icon_shape.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>

static const float scales[] = {1.0f, 2.0f, 2.5f, 1.5f, 3.0f};
#define SCALES (int)(sizeof scales / sizeof scales[0])

static bool whole(float v) { return v == floorf(v); }

static void test_widths_are_whole_pixels(void)
{
    CHECK(bs_icon_snap_width(3.2f) == 3); /* the rail's stroke at 1080p */
    CHECK(bs_icon_snap_width(6.4f) == 6); /* 2160p */
    CHECK(bs_icon_snap_width(8.0f) == 8); /* the laptop's 2.5 */
    CHECK(bs_icon_snap_width(0.3f) == 1);
    CHECK(bs_icon_snap_width(2.5f) == 3);
}

static void test_positions_put_edges_on_pixel_boundaries(void)
{
    for (float w = 1; w <= 9; w++)
        for (float p = -40; p <= 40; p += 0.125f) {
            float s = bs_icon_snap_pos(p, w);
            CHECK(whole(s - w / 2));
            CHECK(whole(s + w / 2));
            CHECK(fabsf(s - p) <= 0.5f);
            if (p != 0 || fmodf(w, 2) == 0)
                CHECK(bs_icon_snap_pos(-p, w) == -s); /* the icons stay symmetric */
        }
    CHECK(bs_icon_snap_pos(15, 3) == 15.5f); /* odd: a pixel's middle */
    CHECK(bs_icon_snap_pos(30, 6) == 30);    /* even: a pixel's edge */
    CHECK(bs_icon_snap_pos(37.5f, 8) == 38);
    CHECK(bs_icon_snap_pos(1, 3) == 1.5f); /* a tie: away from the centre */
    CHECK(bs_icon_snap_pos(-1, 3) == -1.5f);
    CHECK(bs_icon_snap_pos(0, 3) == 0.5f);
}

static void test_layout_is_snapped(void)
{
    for (int k = 0; k < SCALES; k++)
        for (int icon = 0; icon < BS_ICON_COUNT; icon++) {
            bs_icon_geom g;
            bs_icon_layout((bs_icon)icon, scales[k], &g);
            CHECK(g.count > 0);
            CHECK(whole(g.width) && g.width >= 1);
            for (int i = 0; i < g.count; i++) {
                const bs_icon_prim *p = &g.prims[i];
                CHECK(whole(p->ax - g.width / 2) && whole(p->ay - g.width / 2));
                if (p->r > 0)
                    CHECK(whole(p->r)); /* a circle's sides on boundaries too */
                else
                    CHECK(whole(p->bx - g.width / 2) && whole(p->by - g.width / 2));
            }
        }
}

/* The coverage of one stroke of g alone. */
static float one(const bs_icon_geom *g, int i, float x, float y)
{
    bs_icon_geom single = {.count = 1, .width = g->width};
    single.prims[0] = g->prims[i];
    return bs_icon_coverage(&single, x, y);
}

static void test_joints_are_covered_once(void)
{
    long overlaps = 0;
    for (int k = 0; k < SCALES; k++)
        for (int icon = 0; icon < BS_ICON_COUNT; icon++) {
            bs_icon_geom g;
            bs_icon_layout((bs_icon)icon, scales[k], &g);
            int x0, y0, x1, y1;
            bs_icon_bounds(&g, &x0, &y0, &x1, &y1);
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++) {
                    float cx = (float)x + 0.5f, cy = (float)y + 0.5f;
                    float c = bs_icon_coverage(&g, cx, cy), most = 0, sum = 0;
                    for (int i = 0; i < g.count; i++) {
                        float ci = one(&g, i, cx, cy);
                        most = ci > most ? ci : most;
                        sum += ci;
                    }
                    CHECK(c >= 0 && c <= 1);
                    CHECK(fabsf(c - most) < 1e-6f); /* the union: the most, not the sum */
                    if (sum > 1.01f)
                        overlaps++;
                }
        }
    CHECK(overlaps > 1000); /* there are joints to get wrong (separate strokes doubled up there) */
}

static void test_straight_strokes_have_no_grey_edges(void)
{
    /* The film icon is all horizontal and vertical strokes: away from the
     * round corners and caps every pixel is fully in or fully out. */
    for (int k = 0; k < SCALES; k++) {
        bs_icon_geom g;
        bs_icon_layout(BS_ICON_MOVIES, scales[k], &g);
        float edge = 15 * scales[k] - g.width; /* inside the frame's corners */
        int x0, y0, x1, y1, grey = 0;
        bs_icon_bounds(&g, &x0, &y0, &x1, &y1);
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                float cx = (float)x + 0.5f, cy = (float)y + 0.5f;
                if (fabsf(cx) > edge && fabsf(cy) > edge)
                    continue;
                float c = bs_icon_coverage(&g, cx, cy);
                if (c != 0 && c != 1)
                    grey++;
            }
        CHECK_INT(grey, 0);
    }
}

static void test_raster_matches_coverage_and_bounds_hold_it(void)
{
    bs_icon_geom g;
    bs_icon_layout(BS_ICON_SEARCH, 2.0f, &g);
    int x0, y0, x1, y1;
    bs_icon_bounds(&g, &x0, &y0, &x1, &y1);
    int w = x1 - x0, h = y1 - y0;
    CHECK(w > 0 && h > 0);
    unsigned char *px = calloc((size_t)w * (size_t)h, 1);
    bs_icon_raster(&g, x0, y0, w, h, px);
    int full = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float c = bs_icon_coverage(&g, (float)(x0 + x) + 0.5f, (float)(y0 + y) + 0.5f);
            CHECK_INT(px[y * w + x], lroundf(c * 255));
            full += px[y * w + x] == 255;
        }
    CHECK(full > 0);
    free(px);
    /* Nothing outside the bounds. */
    for (int x = x0 - 3; x < x1 + 3; x++) {
        CHECK(bs_icon_coverage(&g, (float)x + 0.5f, (float)y0 - 0.5f) == 0);
        CHECK(bs_icon_coverage(&g, (float)x + 0.5f, (float)y1 + 0.5f) == 0);
    }
    for (int y = y0 - 3; y < y1 + 3; y++) {
        CHECK(bs_icon_coverage(&g, (float)x0 - 0.5f, (float)y + 0.5f) == 0);
        CHECK(bs_icon_coverage(&g, (float)x1 + 0.5f, (float)y + 0.5f) == 0);
    }
}

static void test_sizes_follow_the_scale(void)
{
    /* The rail's film icon: 30 units across plus the stroke. */
    for (int k = 0; k < SCALES; k++) {
        bs_icon_geom g;
        bs_icon_layout(BS_ICON_MOVIES, scales[k], &g);
        float lo = INFINITY, hi = -INFINITY;
        for (int i = 0; i < g.count; i++) {
            lo = fminf(lo, fminf(g.prims[i].ax, g.prims[i].bx));
            hi = fmaxf(hi, fmaxf(g.prims[i].ax, g.prims[i].bx));
        }
        CHECK(fabsf((hi - lo) - 30 * scales[k]) <= 1);
        CHECK(hi == -lo);
    }
}

int main(void)
{
    RUN(test_widths_are_whole_pixels);
    RUN(test_positions_put_edges_on_pixel_boundaries);
    RUN(test_layout_is_snapped);
    RUN(test_joints_are_covered_once);
    RUN(test_straight_strokes_have_no_grey_edges);
    RUN(test_raster_matches_coverage_and_bounds_hold_it);
    RUN(test_sizes_follow_the_scale);
    return test_report();
}
