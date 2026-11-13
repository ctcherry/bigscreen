/* The rail's bar and focus ring (src/ui/rail_layout.c, ticket 69): on the
 * focused current row the bar sits inside the ring's straight left side,
 * clear of its stroke; every other state keeps the bar it had. */
#include <math.h>

#include "../test.h"
#include "ui/rail_layout.h"

#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 1e-4)
#define SAME_RECT(a, b) (NEAR((a).x, (b).x) && NEAR((a).y, (b).y) && NEAR((a).w, (b).w) && NEAR((a).h, (b).h))

/* The units the bar must keep from the ring's inner edge (its stroke lies
 * just outside the ring's rect, gfx.h). Before ticket 69 this was 2. */
#define MIN_CLEAR 8.0f

static const float home_cy = 120, movies_cy = 224, series_cy = 328, notices_cy = 976;

/* The bar as it was before ticket 69, in every state. */
static bs_rect old_bar(float cy) { return (bs_rect){30, cy - 32, 5, 64}; }

static void test_the_constants_keep_the_rails_old_places(void)
{
    CHECK(NEAR(BS_RAIL_BAR_X, 30));
    CHECK(NEAR(BS_RAIL_ROW_X, 28));
    CHECK(NEAR(BS_RAIL_ROW_X + BS_RAIL_ROW_W, 304)); /* the hit area and drawer stay as they were */
    CHECK(NEAR(BS_RAIL_RING_X, 20));                 /* 8 further left than the old ring */
    CHECK(NEAR(BS_RAIL_RING_X + BS_RAIL_RING_W, 304));
}

static void test_on_the_focused_current_row_the_bar_sits_inside_the_rings_straight_side(void)
{
    const float rows[] = {home_cy, movies_cy, series_cy, notices_cy};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        bs_rail_marks m = bs_rail_marks_at(rows[i], rows[i], true, 1);
        CHECK(m.ring_shown);
        CHECK(NEAR(m.bar.h, BS_RAIL_BAR_SHORT_H));
        CHECK(NEAR(m.bar.y + m.bar.h / 2, rows[i])); /* still centred on its row */
        float straight_top = m.ring.y + BS_RAIL_RING_RADIUS;
        float straight_bottom = m.ring.y + m.ring.h - BS_RAIL_RING_RADIUS;
        CHECK(m.bar.y >= straight_top);
        CHECK(m.bar.y + m.bar.h <= straight_bottom);
        CHECK(m.bar.x - m.ring.x >= MIN_CLEAR); /* clear of the ring's inner stroke */
        CHECK(m.bar.x + m.bar.w < m.ring.x + m.ring.w);
    }
}

static void test_focused_but_not_current_keeps_the_old_bar(void)
{
    /* Home is current, Series focused; the ring is the wider one. */
    bs_rail_marks m = bs_rail_marks_at(home_cy, series_cy, true, 1);
    CHECK(SAME_RECT(m.bar, old_bar(home_cy)));
    CHECK(m.ring_shown);
    CHECK(SAME_RECT(m.ring, ((bs_rect){20, series_cy - 38, 284, 76})));
    /* One row away is far enough too. */
    m = bs_rail_marks_at(home_cy, movies_cy, true, 1);
    CHECK(SAME_RECT(m.bar, old_bar(home_cy)));
}

static void test_current_but_not_focused_keeps_the_old_bar(void)
{
    /* Series is current, focus on Home. */
    bs_rail_marks m = bs_rail_marks_at(series_cy, home_cy, true, 1);
    CHECK(SAME_RECT(m.bar, old_bar(series_cy)));
    /* The drawer open with no focus on the rail: no ring, the old bar. */
    m = bs_rail_marks_at(series_cy, series_cy, false, 1);
    CHECK(!m.ring_shown);
    CHECK(SAME_RECT(m.bar, old_bar(series_cy)));
}

static void test_the_closed_rail_is_unchanged(void)
{
    const float rows[] = {home_cy, movies_cy, series_cy, notices_cy};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        bs_rail_marks m = bs_rail_marks_at(rows[i], rows[i], true, 0);
        CHECK(!m.ring_shown);
        /* Exactly the old floats, so the closed rail draws the same pixels. */
        bs_rect o = old_bar(rows[i]);
        CHECK(m.bar.x == o.x && m.bar.y == o.y && m.bar.w == o.w && m.bar.h == o.h);
        m = bs_rail_marks_at(rows[i], rows[i], false, 0);
        CHECK(!m.ring_shown);
        CHECK(m.bar.x == o.x && m.bar.y == o.y && m.bar.w == o.w && m.bar.h == o.h);
    }
}

static void test_the_bar_follows_the_tweens_smoothly(void)
{
    /* Half open on the current row: halfway between the two heights. */
    bs_rail_marks m = bs_rail_marks_at(movies_cy, movies_cy, true, 0.5f);
    CHECK(NEAR(m.bar.h, (BS_RAIL_BAR_H + BS_RAIL_BAR_SHORT_H) / 2));
    /* The ring halfway between rows: the bar halfway too, and never
     * outside its two heights as the ring slides past. */
    m = bs_rail_marks_at(movies_cy, movies_cy + BS_RAIL_PITCH / 2, true, 1);
    CHECK(NEAR(m.bar.h, (BS_RAIL_BAR_H + BS_RAIL_BAR_SHORT_H) / 2));
    float last = BS_RAIL_BAR_H;
    for (int i = 0; i <= 20; i++) {
        float ring_cy = home_cy + BS_RAIL_PITCH * (float)i / 20; /* Home .. Movies, Movies current */
        float h = bs_rail_marks_at(movies_cy, ring_cy, true, 1).bar.h;
        CHECK(h <= last + 1e-4f);
        CHECK(h >= BS_RAIL_BAR_SHORT_H - 1e-4f && h <= BS_RAIL_BAR_H + 1e-4f);
        last = h;
    }
}

int main(void)
{
    RUN(test_the_constants_keep_the_rails_old_places);
    RUN(test_on_the_focused_current_row_the_bar_sits_inside_the_rings_straight_side);
    RUN(test_focused_but_not_current_keeps_the_old_bar);
    RUN(test_current_but_not_focused_keeps_the_old_bar);
    RUN(test_the_closed_rail_is_unchanged);
    RUN(test_the_bar_follows_the_tweens_smoothly);
    return test_report();
}
