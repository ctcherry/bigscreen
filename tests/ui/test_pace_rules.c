/* Whether SwapBuffers already waited for a vblank (src/ui/pace_rules.c),
 * which decides pacer_win32.c's DwmFlush. Ticks of a made-up clock, 1000
 * per 60 Hz period with a vblank at 5000. Whether DwmFlush holds 60 fps is
 * on the hardware checklist (W13). */
#include "../test.h"
#include "ui/pace_rules.h"

static void test_a_quick_swap_between_vblanks_does_not_span_one(void)
{
    CHECK(!bs_pace_swap_spans_vblank(5100, 5103, 5000, 1000));
    CHECK(!bs_pace_swap_spans_vblank(5990, 5999, 5000, 1000));
}

static void test_a_swap_that_returns_at_the_vblank_spans_it(void)
{
    /* The driver blocked until the vblank: no DwmFlush after it. */
    CHECK(bs_pace_swap_spans_vblank(5100, 6000, 5000, 1000));
    CHECK(bs_pace_swap_spans_vblank(5100, 6002, 5000, 1000));
    CHECK(bs_pace_swap_spans_vblank(5999, 6001, 5000, 1000));
}

static void test_a_swap_starting_on_a_vblank_only_counts_the_next(void)
{
    CHECK(!bs_pace_swap_spans_vblank(6000, 6500, 5000, 1000));
    CHECK(bs_pace_swap_spans_vblank(6000, 7000, 5000, 1000));
}

static void test_any_vblank_of_the_grid_works(void)
{
    /* DWM's last vblank may be stale, or (read late) after the swap. */
    CHECK(bs_pace_swap_spans_vblank(905100, 906001, 5000, 1000));
    CHECK(!bs_pace_swap_spans_vblank(905100, 905900, 5000, 1000));
    CHECK(bs_pace_swap_spans_vblank(5100, 6001, 9000, 1000));
    CHECK(!bs_pace_swap_spans_vblank(5100, 5900, 9000, 1000));
    CHECK(bs_pace_swap_spans_vblank(-1500, -900, 5000, 1000));
}

static void test_no_period_or_no_span_is_no(void)
{
    CHECK(!bs_pace_swap_spans_vblank(5100, 9000, 5000, 0));
    CHECK(!bs_pace_swap_spans_vblank(5100, 9000, 5000, -3));
    CHECK(!bs_pace_swap_spans_vblank(6000, 6000, 5000, 1000));
    CHECK(!bs_pace_swap_spans_vblank(6100, 6000, 5000, 1000));
}

static void test_flush_is_skipped_only_after_two_spans_in_a_row(void)
{
    bool prev = false;
    CHECK(!bs_pace_skip_flush(&prev, true)); /* a quick swap straddling one */
    CHECK(!bs_pace_skip_flush(&prev, false));
    CHECK(!bs_pace_skip_flush(&prev, true));
    CHECK(bs_pace_skip_flush(&prev, true)); /* a driver that waits in the swap */
    CHECK(bs_pace_skip_flush(&prev, true));
    CHECK(!bs_pace_skip_flush(&prev, false));
}

int main(void)
{
    RUN(test_a_quick_swap_between_vblanks_does_not_span_one);
    RUN(test_a_swap_that_returns_at_the_vblank_spans_it);
    RUN(test_a_swap_starting_on_a_vblank_only_counts_the_next);
    RUN(test_any_vblank_of_the_grid_works);
    RUN(test_no_period_or_no_span_is_no);
    RUN(test_flush_is_skipped_only_after_two_spans_in_a_row);
    return test_report();
}
