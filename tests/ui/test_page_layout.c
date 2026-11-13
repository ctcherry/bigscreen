/* Layout limits (src/ui/page_layout.c, US-19): the Error page's text
 * budget and the Season tabs' window. */
#include "../test.h"
#include "ui/page_layout.h"

/* error_page.c's numbers: the lead at baseline 250, 74 apart, then 24;
 * the other problems 46 apart, 14 between, size 34; the buttons at 820
 * with a ring reaching 39 above them. */
static const bs_error_text_layout MORE = {
    .line_h = 46, .gap = 14, .descent = 34 * 0.3f, .bottom = 820 - 39, .max_lines = 3};

/* The page's walk, as error_page.c draws it, with each problem taking
 * `lines` lines: the lowest ink, and how many problems are shown. */
static float lowest_ink(int lead_lines, int problems, int lines, int *shown, bool *more_line)
{
    float y = 250 + (float)lead_lines * 74 + 24, ink = 250 + (float)(lead_lines - 1) * 74 + 56 * 0.3f;
    *shown = 0;
    *more_line = false;
    for (int i = 1; i <= problems; i++) {
        if (i > 4 || !bs_error_problem_fits(&MORE, y, i < problems)) {
            *more_line = true;
            ink = y + MORE.descent;
            break;
        }
        ink = y + (float)(lines - 1) * MORE.line_h + MORE.descent;
        y = bs_error_after(&MORE, y, lines);
        (*shown)++;
    }
    return ink;
}

static void test_the_error_text_never_reaches_the_buttons(void)
{
    int shown;
    bool more;
    /* The reviewer's case: a three-line lead and four two-line problems
     * reached y 920 under the buttons. Now some give way to "…and N more". */
    CHECK(lowest_ink(3, 4, 2, &shown, &more) <= MORE.bottom);
    CHECK(more);
    CHECK(shown < 4);
    /* Every lead length and problem count, at every problem length. */
    for (int lead = 1; lead <= 5; lead++)
        for (int n = 0; n <= 8; n++)
            for (int lines = 1; lines <= 3; lines++)
                CHECK(lowest_ink(lead, n, lines, &shown, &more) <= MORE.bottom);
    /* A short page shows everything, as before. */
    CHECK(lowest_ink(1, 4, 1, &shown, &more) <= MORE.bottom);
    CHECK_INT(shown, 4);
    CHECK(!more);
    /* The longest lead still leaves room for one problem when it's alone. */
    lowest_ink(5, 1, 3, &shown, &more);
    CHECK_INT(shown, 1);
}

static void test_season_tabs_are_laid_out_around_the_selected_one(void)
{
    /* Up to 64 Seasons: all of them, from the first. */
    CHECK_INT(bs_tab_window(20, 19, 64, 16, 0), 0);
    CHECK_INT(bs_tab_window(64, 63, 64, 16, 0), 0);
    /* 100 Seasons: the 80th selected is laid out (before: past the 64th,
     * never drawn or ringed). */
    int lo = bs_tab_window(100, 79, 64, 16, 0);
    CHECK(79 >= lo && 79 < lo + 64);
    CHECK(lo + 64 <= 100);
    /* The window stays put while the selection moves inside it... */
    CHECK_INT(bs_tab_window(100, 50, 64, 16, 20), 20);
    CHECK_INT(bs_tab_window(100, 36, 64, 16, 20), 20);
    CHECK_INT(bs_tab_window(100, 67, 64, 16, 20), 20);
    /* ...and moves, centred, when it nears an end. */
    CHECK_INT(bs_tab_window(100, 35, 64, 16, 20), 3);
    CHECK_INT(bs_tab_window(100, 68, 64, 16, 20), 36);
    /* Never past the list's ends; at an end the margin doesn't apply. */
    CHECK_INT(bs_tab_window(100, 2, 64, 16, 0), 0);
    CHECK_INT(bs_tab_window(100, 99, 64, 16, 36), 36);
    CHECK_INT(bs_tab_window(100, 99, 64, 16, 0), 36);
    CHECK_INT(bs_tab_window(100, 0, 64, 16, 36), 0);
    /* A stale window from a longer list is clamped. */
    CHECK_INT(bs_tab_window(70, 69, 64, 16, 36), 6);
}

int main(void)
{
    RUN(test_the_error_text_never_reaches_the_buttons);
    RUN(test_season_tabs_are_laid_out_around_the_selected_one);
    return test_report();
}
