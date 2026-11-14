/* The loop's decision, once a pass (src/ui/loop_rules.c, ADR 0004): draw,
 * prewarm, pump or sleep, and until when. Whether --bench's idle wakeups
 * and missed vsyncs stay where they were is checked on the TVs. */
#include "../test.h"
#include "ui/loop_rules.h"

/* Nothing to do, at 1000 ms. */
static bs_loop_inputs quiet(void)
{
    return (bs_loop_inputs){.now_ms = 1000, .animations_end_ms = -1, .core_ms = -1, .dev_ms = -1,
                            .bench_ms = -1, .devices_ms = -1, .window_check_ms = -1};
}

static void test_nothing_to_do_sleeps_until_an_event(void)
{
    bs_loop_inputs in = quiet();
    bs_loop_decision d = bs_loop_decide(&in);
    CHECK_INT(d.step, BS_LOOP_SLEEP);
    CHECK(d.wake_ms == -1);
    CHECK(!bs_loop_draws(&in));
}

static void test_a_dirty_window_that_can_be_seen_draws(void)
{
    bs_loop_inputs in = quiet();
    in.dirty = true;
    CHECK_INT(bs_loop_decide(&in).step, BS_LOOP_DRAW);
    CHECK(bs_loop_draws(&in));
}

static void test_an_animation_draws_until_its_end(void)
{
    bs_loop_inputs in = quiet();
    in.animations_end_ms = 1000; /* ends now: nothing left to draw */
    CHECK_INT(bs_loop_decide(&in).step, BS_LOOP_SLEEP);
    in.animations_end_ms = 1000.5;
    CHECK_INT(bs_loop_decide(&in).step, BS_LOOP_DRAW);
}

static void test_playing_video_draws_every_pass(void)
{
    bs_loop_inputs in = quiet();
    in.every_vsync = true;
    CHECK_INT(bs_loop_decide(&in).step, BS_LOOP_DRAW);
}

static void test_hidden_display_gone_or_stalled_never_draws(void)
{
    for (int i = 0; i < 3; i++) {
        bs_loop_inputs in = quiet();
        in.dirty = in.every_vsync = true;
        in.animations_end_ms = 2000;
        if (i == 0)
            in.hidden = true;
        else if (i == 1)
            in.display_hidden = true;
        else
            in.stalled = true;
        CHECK(!bs_loop_draws(&in));
        CHECK_INT(bs_loop_decide(&in).step, BS_LOOP_SLEEP);
    }
}

static void test_a_stalled_output_wakes_every_250_ms_or_sooner(void)
{
    bs_loop_inputs in = quiet();
    in.dirty = true;
    in.stalled = true;
    bs_loop_decision d = bs_loop_decide(&in);
    CHECK_INT(d.step, BS_LOOP_SLEEP);
    CHECK(d.wake_ms == 1000 + BS_PACE_STALLED_POLL_MS);
    in.core_ms = 1100; /* a sooner deadline wins */
    CHECK(bs_loop_decide(&in).wake_ms == 1100);
    in.core_ms = 1300;
    CHECK(bs_loop_decide(&in).wake_ms == 1250);
}

static void test_each_deadline_source_can_be_the_earliest(void)
{
    for (int i = 0; i < 5; i++) {
        bs_loop_inputs in = quiet();
        double *src[] = {&in.core_ms, &in.dev_ms, &in.bench_ms, &in.devices_ms, &in.window_check_ms};
        in.core_ms = in.dev_ms = in.bench_ms = in.devices_ms = in.window_check_ms = 5000;
        *src[i] = 2000;
        bs_loop_decision d = bs_loop_decide(&in);
        CHECK_INT(d.step, BS_LOOP_SLEEP);
        CHECK_AT(d.wake_ms == 2000, __FILE__, __LINE__, "source %d: wake %.0f", i, d.wake_ms);
        /* Alone too, with the others at none. */
        in = quiet();
        double *alone[] = {&in.core_ms, &in.dev_ms, &in.bench_ms, &in.devices_ms, &in.window_check_ms};
        *alone[i] = 3000;
        CHECK(bs_loop_decide(&in).wake_ms == 3000);
    }
}

static void test_a_deadline_in_the_past_is_returned_as_it_is(void)
{
    bs_loop_inputs in = quiet();
    in.core_ms = 900; /* the loop then doesn't block */
    CHECK(bs_loop_decide(&in).wake_ms == 900);
}

static void test_prewarm_comes_after_a_frame_and_before_the_pump(void)
{
    bs_loop_inputs in = quiet();
    in.prewarm = true;
    in.uploads_pending = true;
    CHECK_INT(bs_loop_decide(&in).step, BS_LOOP_PREWARM);
    in.dirty = true;
    CHECK_INT(bs_loop_decide(&in).step, BS_LOOP_DRAW);
}

/* Ticket 226: libmpv is opened ahead of the first Play, never before the
 * first frame, then once the start-up has settled, or 5 s after the first
 * frame whatever is going on. */
static void test_libmpv_opens_after_the_start_up_settles_or_5_s_in(void)
{
    CHECK(!bs_loop_mpv_preload_due(0, true, false, false, 100000)); /* no frame yet */
    CHECK(bs_loop_mpv_preload_due(1000, true, false, false, 1200));
    CHECK(!bs_loop_mpv_preload_due(1000, false, false, false, 1200)); /* no Home with cards yet */
    CHECK(!bs_loop_mpv_preload_due(1000, true, true, false, 1200));   /* drawing */
    CHECK(!bs_loop_mpv_preload_due(1000, true, false, true, 1200));   /* art to upload */
    CHECK(!bs_loop_mpv_preload_due(1000, false, true, true, 1000 + BS_LOOP_MPV_PRELOAD_LATEST_MS - 1));
    CHECK(bs_loop_mpv_preload_due(1000, false, true, true, 1000 + BS_LOOP_MPV_PRELOAD_LATEST_MS));
}

static void test_uploads_pump_only_where_a_frame_could_follow(void)
{
    bs_loop_inputs in = quiet();
    in.uploads_pending = true;
    in.devices_ms = 4000;
    bs_loop_decision d = bs_loop_decide(&in);
    CHECK_INT(d.step, BS_LOOP_PUMP);
    CHECK(d.wake_ms == 4000);
    for (int i = 0; i < 3; i++) {
        bs_loop_inputs h = in;
        if (i == 0)
            h.hidden = true;
        else if (i == 1)
            h.display_hidden = true;
        else
            h.stalled = true;
        CHECK_INT(bs_loop_decide(&h).step, BS_LOOP_SLEEP);
    }
}

static void test_after_a_pump_art_on_screen_draws(void)
{
    bs_loop_decision before = {BS_LOOP_PUMP, 4000};
    CHECK_INT(bs_loop_after_pump(before, 1001, true, true).step, BS_LOOP_DRAW);
    CHECK_INT(bs_loop_after_pump(before, 1001, true, false).step, BS_LOOP_DRAW);
}

static void test_after_a_pump_with_more_to_do_wakes_in_8_ms(void)
{
    bs_loop_decision a = bs_loop_after_pump((bs_loop_decision){BS_LOOP_PUMP, 4000}, 1001, false, true);
    CHECK_INT(a.step, BS_LOOP_SLEEP);
    CHECK(a.wake_ms == 1001 + BS_UPLOAD_PUMP_MS);
    /* A sooner deadline stays; none at all becomes the pump's. */
    CHECK(bs_loop_after_pump((bs_loop_decision){BS_LOOP_PUMP, 1003}, 1001, false, true).wake_ms == 1003);
    CHECK(bs_loop_after_pump((bs_loop_decision){BS_LOOP_PUMP, -1}, 1001, false, true).wake_ms == 1009);
}

static void test_after_a_pump_with_nothing_more_keeps_the_deadline(void)
{
    bs_loop_decision a = bs_loop_after_pump((bs_loop_decision){BS_LOOP_PUMP, 4000}, 1001, false, false);
    CHECK_INT(a.step, BS_LOOP_SLEEP);
    CHECK(a.wake_ms == 4000);
    CHECK(bs_loop_after_pump((bs_loop_decision){BS_LOOP_PUMP, -1}, 1001, false, false).wake_ms == -1);
}

/* UL-11: on Wayland the loop waits for the frame callback before a frame;
 * a press or a due tick meanwhile goes into that frame, not the next. */
static void test_a_wait_under_a_millisecond_needs_no_second_look(void)
{
    CHECK(!bs_loop_resample_after_wait(0));
    CHECK(!bs_loop_resample_after_wait(0.2));
    CHECK(!bs_loop_resample_after_wait(0.99));
}

static void test_a_real_wait_does(void)
{
    CHECK(bs_loop_resample_after_wait(1.0));
    CHECK(bs_loop_resample_after_wait(3));
    CHECK(bs_loop_resample_after_wait(41.7)); /* a refresh at 23.976 Hz */
}

/* Ticket 168: between the frame callback and the frame only input is
 * read again; a due tick waits for the next pass (it made swaps miss
 * KWin's latch on linuxbox). */
static void test_a_press_after_the_wait_lands_in_this_frame(void)
{
    bs_loop_post_wait p = bs_loop_after_wait(5, false);
    CHECK(p.poll);
    /* The press moved the revision: the frame follows it. */
    CHECK(bs_loop_update_after_wait(p.poll, true, 41, 42));
    CHECK(bs_loop_update_after_wait(p.poll, false, 41, 41)); /* Try again: another core */
    CHECK(!bs_loop_after_wait(0.2, false).poll);             /* no real wait: nothing to look at */
}

static void test_a_due_repeat_tick_after_the_wait_waits_for_the_next_pass(void)
{
    CHECK(!bs_loop_after_wait(5, true).tick);
    CHECK(!bs_loop_after_wait(41.7, true).tick);
    CHECK(bs_loop_after_wait(5, true).poll); /* input is still read */
}

static void test_nothing_new_after_the_wait_means_no_update(void)
{
    bs_loop_post_wait p = bs_loop_after_wait(5, true);
    CHECK(!bs_loop_update_after_wait(p.poll, true, 42, 42));
    CHECK(!bs_loop_update_after_wait(false, true, 41, 42)); /* not polled: nothing read after the wait */
}

/* Decision 9: what the core is told. */
static void test_stalled_or_hidden_is_not_presenting(void)
{
    bs_loop_inputs in = quiet();
    CHECK(bs_loop_presenting(&in));
    in.stalled = true;
    CHECK(!bs_loop_presenting(&in));
    in.stalled = false;
    in.hidden = true;
    CHECK(!bs_loop_presenting(&in));
    in.stalled = true;
    CHECK(!bs_loop_presenting(&in));
}

static void test_a_lost_display_alone_is_not_reported(void)
{
    /* The core's own Display loss hides the window; telling it would
     * report its own decision back to it. */
    bs_loop_inputs in = quiet();
    in.display_hidden = true;
    CHECK(bs_loop_presenting(&in));
}

static void test_the_core_is_told_once_per_change(void)
{
    bs_loop_told t = {0};
    CHECK(bs_loop_presenting_tell(&t, 1, true) == BS_LOOP_TELL_NOTHING); /* starts out presenting */
    CHECK(bs_loop_presenting_tell(&t, 1, false) == BS_LOOP_TELL_NOT_PRESENTING);
    CHECK(bs_loop_presenting_tell(&t, 1, false) == BS_LOOP_TELL_NOTHING);
    CHECK(bs_loop_presenting_tell(&t, 1, true) == BS_LOOP_TELL_PRESENTING);
    CHECK(bs_loop_presenting_tell(&t, 1, true) == BS_LOOP_TELL_NOTHING);
}

static void test_a_new_core_starts_out_presenting(void)
{
    /* Try again while hidden: the new core is told, the old one's state
     * is not carried over. */
    bs_loop_told t = {0};
    CHECK(bs_loop_presenting_tell(&t, 1, false) == BS_LOOP_TELL_NOT_PRESENTING); /* hidden from the first pass */
    CHECK(bs_loop_presenting_tell(&t, 2, false) == BS_LOOP_TELL_NOT_PRESENTING);
    CHECK(bs_loop_presenting_tell(&t, 3, true) == BS_LOOP_TELL_NOTHING);
}

int main(void)
{
    RUN(test_nothing_to_do_sleeps_until_an_event);
    RUN(test_a_dirty_window_that_can_be_seen_draws);
    RUN(test_an_animation_draws_until_its_end);
    RUN(test_playing_video_draws_every_pass);
    RUN(test_hidden_display_gone_or_stalled_never_draws);
    RUN(test_a_stalled_output_wakes_every_250_ms_or_sooner);
    RUN(test_each_deadline_source_can_be_the_earliest);
    RUN(test_a_deadline_in_the_past_is_returned_as_it_is);
    RUN(test_prewarm_comes_after_a_frame_and_before_the_pump);
    RUN(test_libmpv_opens_after_the_start_up_settles_or_5_s_in);
    RUN(test_uploads_pump_only_where_a_frame_could_follow);
    RUN(test_after_a_pump_art_on_screen_draws);
    RUN(test_after_a_pump_with_more_to_do_wakes_in_8_ms);
    RUN(test_after_a_pump_with_nothing_more_keeps_the_deadline);
    RUN(test_a_wait_under_a_millisecond_needs_no_second_look);
    RUN(test_a_real_wait_does);
    RUN(test_a_press_after_the_wait_lands_in_this_frame);
    RUN(test_a_due_repeat_tick_after_the_wait_waits_for_the_next_pass);
    RUN(test_nothing_new_after_the_wait_means_no_update);
    RUN(test_stalled_or_hidden_is_not_presenting);
    RUN(test_a_lost_display_alone_is_not_reported);
    RUN(test_the_core_is_told_once_per_change);
    RUN(test_a_new_core_starts_out_presenting);
    return test_report();
}
