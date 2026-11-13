/* What Home does with a row (src/ui/home_rows.c, US-8), at Home's own
 * numbers (screens/home.c): headings from 390, 30 from a heading to its
 * cards, 72 from a card's foot to the next heading. */
#include "../test.h"
#include "ui/home_rows.h"

#define ROW_TITLE_Y 390.0f
#define CARD_TO_TITLE 72.0f
#define LEFT BS_CONTENT_LEFT

static bs_row_layout landscape(float top) { return (bs_row_layout){LEFT, top, 420, 236, 22}; }
static bs_row_layout posters(float top) { return (bs_row_layout){LEFT, top, 200, 300, 22}; }

/* Row n's card top under n landscape rows above it, the focused row first. */
static float card_top(int n) { return ROW_TITLE_Y + (float)n * (BS_TITLE_TO_CARD + 236 + CARD_TO_TITLE) + BS_TITLE_TO_CARD; }

static void test_the_third_row_under_two_landscape_rows_shows_its_heading_only(void)
{
    /* Its heading's baseline is on screen (1066), its cards start below it. */
    float heading = card_top(2) - BS_TITLE_TO_CARD;
    CHECK(heading - 40 < BS_CANVAS_H);
    CHECK(card_top(2) >= BS_CANVAS_H);
    bs_row_layout row = landscape(card_top(2));
    bs_home_row_plan p = bs_home_row_plan_for(&row, 0, 20);
    CHECK(!p.draw_cards);
    /* Its first cards are still named, to be prefetched: the five in view
     * across once the row comes up. */
    CHECK_INT(p.first, 0);
    CHECK_INT(p.last, 4);
    row = posters(card_top(2));
    p = bs_home_row_plan_for(&row, 0, 20);
    CHECK(!p.draw_cards);
    CHECK_INT(p.first, 0);
    CHECK_INT(p.last, 8);
}

static void test_rows_reaching_the_canvas_draw_their_cards(void)
{
    for (int n = 0; n < 2; n++) {
        bs_row_layout row = landscape(card_top(n));
        bs_home_row_plan p = bs_home_row_plan_for(&row, 0, 20);
        CHECK(p.draw_cards);
        CHECK_INT(p.first, 0);
        CHECK_INT(p.last, 4);
    }
    /* A single canvas row of the cards on screen is enough. */
    bs_row_layout row = landscape(BS_CANVAS_H - 1);
    CHECK(bs_home_row_plan_for(&row, 0, 20).draw_cards);
    row = landscape(BS_CANVAS_H);
    CHECK(!bs_home_row_plan_for(&row, 0, 20).draw_cards);
}

static void test_the_cards_in_view_follow_the_slide_and_the_count(void)
{
    bs_row_layout row = landscape(card_top(2));
    /* Slid three cards on: the first two are under the rail's edge. */
    bs_home_row_plan p = bs_home_row_plan_for(&row, 3 * (420 + 22), 20);
    CHECK(p.first >= 2);
    CHECK(p.last >= p.first + 4);
    /* Fewer cards than the view holds. */
    p = bs_home_row_plan_for(&row, 0, 2);
    CHECK_INT(p.first, 0);
    CHECK_INT(p.last, 1);
    p = bs_home_row_plan_for(&row, 0, 0);
    CHECK_INT(p.first, -1);
    CHECK_INT(p.last, -1);
}

int main(void)
{
    RUN(test_the_third_row_under_two_landscape_rows_shows_its_heading_only);
    RUN(test_rows_reaching_the_canvas_draw_their_cards);
    RUN(test_the_cards_in_view_follow_the_slide_and_the_count);
    return test_report();
}
