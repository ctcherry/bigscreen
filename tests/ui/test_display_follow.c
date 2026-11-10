/* Where the window is while the Display is lost (src/ui/display_follow.c,
 * ticket 18): hidden while the core counts the Display gone, unless the OS
 * put the window on a live display after one was removed. The SDL events
 * themselves (and whether Windows moves the window at all) are on the
 * hardware checklist (W15, W16). */
#include "../test.h"
#include "ui/display_follow.h"

static void test_drawn_while_the_display_is_there(void)
{
    bs_display_follow f = {0};
    CHECK(!bs_display_follow_hidden(&f, false));
}

static void test_hidden_while_the_display_is_gone(void)
{
    bs_display_follow f = {0};
    bs_display_follow_removed(&f);
    CHECK(bs_display_follow_hidden(&f, true));
}

static void test_drawn_again_when_the_os_puts_the_window_on_a_live_display(void)
{
    /* The removal, the move (before or after the grace runs out), then
     * the core's gone: still drawn, on the other display. */
    bs_display_follow f = {0};
    bs_display_follow_removed(&f);
    bs_display_follow_moved(&f, true);
    CHECK(!bs_display_follow_hidden(&f, true));
}

static void test_a_move_to_no_display_stays_hidden(void)
{
    bs_display_follow f = {0};
    bs_display_follow_removed(&f);
    bs_display_follow_moved(&f, false);
    CHECK(bs_display_follow_hidden(&f, true));
}

static void test_a_move_with_no_removal_does_not_count(void)
{
    /* The window placed at start-up, or moved by the user, says nothing
     * about a later loss. */
    bs_display_follow f = {0};
    bs_display_follow_moved(&f, true);
    bs_display_follow_removed(&f);
    CHECK(bs_display_follow_hidden(&f, true));
}

static void test_a_display_added_forgets_the_placement(void)
{
    /* A blip: removed, moved, added (the core ignored it). A later real
     * loss with no move hides the window. */
    bs_display_follow f = {0};
    bs_display_follow_removed(&f);
    bs_display_follow_moved(&f, true);
    bs_display_follow_added(&f);
    CHECK(!bs_display_follow_hidden(&f, false));
    bs_display_follow_removed(&f);
    CHECK(bs_display_follow_hidden(&f, true));
}

static void test_moved_back_is_still_live(void)
{
    /* The OS moves the window again: the last move counts. */
    bs_display_follow f = {0};
    bs_display_follow_removed(&f);
    bs_display_follow_moved(&f, true);
    bs_display_follow_moved(&f, false);
    CHECK(bs_display_follow_hidden(&f, true));
}

int main(void)
{
    RUN(test_drawn_while_the_display_is_there);
    RUN(test_hidden_while_the_display_is_gone);
    RUN(test_drawn_again_when_the_os_puts_the_window_on_a_live_display);
    RUN(test_a_move_to_no_display_stays_hidden);
    RUN(test_a_move_with_no_removal_does_not_count);
    RUN(test_a_display_added_forgets_the_placement);
    RUN(test_moved_back_is_still_live);
    return test_report();
}
