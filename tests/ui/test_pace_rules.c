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

/* 60 Hz: 16.67 ms. Feeds n intervals of `ms`; true if any reported. */
static bool feed(bs_pace_lie *l, int n, double ms)
{
    bool seen = false;
    for (int i = 0; i < n; i++)
        seen = bs_pace_lie_feed(l, ms, 1000.0 / 60) || seen;
    return seen;
}

static void test_paced_frames_are_no_lie(void)
{
    bs_pace_lie l = {0};
    CHECK(!feed(&l, 200, 16.7));
    CHECK(!feed(&l, 200, 13.0)); /* a little fast (120% of 60 Hz) is no lie */
}

static void test_two_fast_windows_in_a_row_are_reported_once(void)
{
    bs_pace_lie l = {0};
    CHECK(!feed(&l, BS_PACE_LIE_FRAMES, 2.0)); /* one fast window: could be a burst */
    CHECK(feed(&l, BS_PACE_LIE_FRAMES, 2.0));
    CHECK(!feed(&l, 10 * BS_PACE_LIE_FRAMES, 2.0)); /* once */
    CHECK(!feed(&l, BS_PACE_LIE_FRAMES, 16.7));    /* paced again */
    CHECK(!feed(&l, BS_PACE_LIE_FRAMES, 2.0));
    CHECK(feed(&l, BS_PACE_LIE_FRAMES, 2.0)); /* a new run: reported again */
}

static void test_pauses_restart_the_window(void)
{
    bs_pace_lie l = {0};
    for (int i = 0; i < 10; i++) {
        CHECK(!feed(&l, BS_PACE_LIE_FRAMES - 1, 2.0));
        CHECK(!bs_pace_lie_feed(&l, -1, 1000.0 / 60)); /* the loop slept */
    }
    CHECK(!bs_pace_lie_feed(&l, 2.0, 0)); /* refresh unknown */
}

static void test_no_sleep_until_the_lie_is_reported(void)
{
    bs_pace_lie l = {0};
    CHECK(bs_pace_lie_sleep_ms(&l, 2.0, 1000.0 / 60) == 0);
    feed(&l, BS_PACE_LIE_FRAMES, 2.0); /* one fast window: not yet */
    CHECK(bs_pace_lie_sleep_ms(&l, 2.0, 1000.0 / 60) == 0);
}

static void test_sleep_tops_up_to_the_period_while_the_lie_is_on(void)
{
    double p = 1000.0 / 60;
    bs_pace_lie l = {0};
    CHECK(feed(&l, 2 * BS_PACE_LIE_FRAMES, 2.0));
    CHECK(bs_pace_lie_sleep_ms(&l, 2.0, p) > p - 2.0 - 1e-9 && bs_pace_lie_sleep_ms(&l, 2.0, p) < p - 2.0 + 1e-9);
    CHECK(bs_pace_lie_sleep_ms(&l, p + 1, p) == 0); /* already slow */
    CHECK(bs_pace_lie_sleep_ms(&l, -1, p) == 0);    /* not back to back */
    CHECK(bs_pace_lie_sleep_ms(&l, 2.0, 0) == 0);   /* refresh unknown */
    /* still fast while sleeping is on (the loop feeds the unpaced interval) */
    feed(&l, 5 * BS_PACE_LIE_FRAMES, 2.0);
    CHECK(bs_pace_lie_sleep_ms(&l, 2.0, p) > 0);
}

static void test_sleep_stops_after_a_window_of_normal_intervals(void)
{
    double p = 1000.0 / 60;
    bs_pace_lie l = {0};
    feed(&l, 2 * BS_PACE_LIE_FRAMES, 2.0);
    feed(&l, BS_PACE_LIE_FRAMES - 1, p);
    CHECK(bs_pace_lie_sleep_ms(&l, 2.0, p) > 0); /* not a whole window yet */
    feed(&l, 1, p);
    CHECK(bs_pace_lie_sleep_ms(&l, 2.0, p) == 0);
}

int main(void)
{
    RUN(test_no_sleep_until_the_lie_is_reported);
    RUN(test_sleep_tops_up_to_the_period_while_the_lie_is_on);
    RUN(test_sleep_stops_after_a_window_of_normal_intervals);
    RUN(test_paced_frames_are_no_lie);
    RUN(test_two_fast_windows_in_a_row_are_reported_once);
    RUN(test_pauses_restart_the_window);
    RUN(test_a_quick_swap_between_vblanks_does_not_span_one);
    RUN(test_a_swap_that_returns_at_the_vblank_spans_it);
    RUN(test_a_swap_starting_on_a_vblank_only_counts_the_next);
    RUN(test_any_vblank_of_the_grid_works);
    RUN(test_no_period_or_no_span_is_no);
    RUN(test_flush_is_skipped_only_after_two_spans_in_a_row);
    return test_report();
}
