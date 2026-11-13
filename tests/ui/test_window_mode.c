/* Fullscreen or a window (src/ui/window_mode.c, Windows ticket 34): the
 * toggle, on top only while focused, and when fullscreen is checked and
 * put back. What SDL and Windows then do is checked under Wine and on
 * winbox. */
#include "../test.h"
#include "ui/window_mode.h"

static bs_window_mode focused_fullscreen(void)
{
    bs_window_mode m;
    bs_window_mode_init(&m, true);
    CHECK_INT(bs_window_mode_focus(&m, true), BS_WM_TOPMOST);
    return m;
}

static void test_on_top_only_while_focused_and_fullscreen(void)
{
    bs_window_mode m = focused_fullscreen();
    CHECK(m.topmost);
    /* Alt+Tab: off the top, below the window that took the focus. */
    CHECK_INT(bs_window_mode_focus(&m, false), BS_WM_NOT_TOPMOST);
    CHECK(!m.topmost);
    CHECK_INT(bs_window_mode_focus(&m, false), 0);
    CHECK_INT(bs_window_mode_focus(&m, true), BS_WM_TOPMOST);

    bs_window_mode w;
    bs_window_mode_init(&w, false);
    CHECK_INT(bs_window_mode_focus(&w, true), 0); /* a window is never on top */
}

static void test_toggle_leaves_and_enters(void)
{
    bs_window_mode m = focused_fullscreen();
    CHECK_INT(bs_window_mode_toggle(&m, false), BS_WM_NOT_TOPMOST | BS_WM_LEAVE | BS_WM_RAISE);
    CHECK(!m.fullscreen);
    CHECK_INT(bs_window_mode_toggle(&m, false), BS_WM_TOPMOST | BS_WM_ENTER | BS_WM_RAISE);
    CHECK(m.fullscreen && m.topmost);
}

static void test_toggle_is_ignored_while_text_is_typed(void)
{
    bs_window_mode m = focused_fullscreen();
    CHECK_INT(bs_window_mode_toggle(&m, true), 0);
    CHECK(m.fullscreen && m.topmost);
}

static void test_toggle_unfocused_enters_without_top(void)
{
    bs_window_mode m;
    bs_window_mode_init(&m, false);
    CHECK_INT(bs_window_mode_toggle(&m, false), BS_WM_ENTER | BS_WM_RAISE);
    CHECK_INT(bs_window_mode_focus(&m, true), BS_WM_TOPMOST); /* once the raise lands */
}

static void test_an_unasked_leave_is_put_back(void)
{
    bs_window_mode m = focused_fullscreen();
    unsigned ops = bs_window_mode_left(&m, false, 1000);
    CHECK(ops & BS_WM_ENTER);
    CHECK(m.fullscreen);
    /* Another one much later: put back again. */
    CHECK(bs_window_mode_left(&m, false, 10000) & BS_WM_ENTER);
}

static void test_a_leave_left_again_at_once_is_followed(void)
{
    bs_window_mode m = focused_fullscreen();
    CHECK(bs_window_mode_left(&m, false, 1000) & BS_WM_ENTER);
    /* The window manager takes it out again: no fight. */
    CHECK_INT(bs_window_mode_left(&m, false, 1000 + BS_WINDOW_MODE_FIGHT_MS / 2), BS_WM_NOT_TOPMOST);
    CHECK(!m.fullscreen);
}

static void test_our_own_leave_is_not_put_back(void)
{
    bs_window_mode m = focused_fullscreen();
    bs_window_mode_toggle(&m, false);
    CHECK_INT(bs_window_mode_left(&m, false, 1000), 0); /* SDL's event for our leave */
    /* Toggled back before the event came: SDL is fullscreen again. */
    bs_window_mode_toggle(&m, false);
    CHECK_INT(bs_window_mode_left(&m, true, 1100), 0);
}

static void test_an_unasked_enter_is_followed(void)
{
    bs_window_mode m;
    bs_window_mode_init(&m, false);
    bs_window_mode_focus(&m, true);
    CHECK_INT(bs_window_mode_entered(&m), BS_WM_TOPMOST);
    CHECK(m.fullscreen);
    CHECK_INT(bs_window_mode_entered(&m), 0); /* ours */
}

static void test_a_switch_is_checked_now_later_and_after_the_relock(void)
{
    bs_window_mode m = focused_fullscreen();
    CHECK(bs_window_mode_next_check(&m) < 0);
    bs_window_mode_display_changed(&m, 5000);
    CHECK(bs_window_mode_next_check(&m) == 5000);
    CHECK(bs_window_mode_check_due(&m, 5000));
    CHECK(!bs_window_mode_check_due(&m, 5000));
    CHECK(bs_window_mode_next_check(&m) == 5000 + BS_WINDOW_MODE_RECHECK_MS);
    CHECK(bs_window_mode_check_due(&m, 5000 + BS_WINDOW_MODE_RECHECK_MS));
    CHECK(bs_window_mode_next_check(&m) == 5000 + BS_WINDOW_MODE_LATE_CHECK_MS);
    CHECK(BS_WINDOW_MODE_LATE_CHECK_MS > 5500); /* past the default film re-lock hold */
    CHECK(bs_window_mode_check_due(&m, 20000));
    CHECK(bs_window_mode_next_check(&m) < 0);
}

/* relock_delay_* may be set up to 30 s: the late check follows the longest
 * configured hold, not the default's 5.5 s. */
static void test_the_late_check_waits_past_the_configured_relock(void)
{
    bs_window_mode m = focused_fullscreen();
    bs_window_mode_set_relock(&m, 30000); /* relock_delay_60 = "30s" (bs_display_longest_relock_ms) */
    bs_window_mode_display_changed(&m, 5000);
    CHECK(bs_window_mode_check_due(&m, 5000));
    CHECK(bs_window_mode_check_due(&m, 5000 + BS_WINDOW_MODE_RECHECK_MS));
    CHECK(!bs_window_mode_check_due(&m, 5000 + 30000)); /* still re-locking */
    CHECK(bs_window_mode_next_check(&m) == 5000 + 30000 + BS_WINDOW_MODE_LATE_MARGIN_MS);
    CHECK(bs_window_mode_check_due(&m, 5000 + 30000 + BS_WINDOW_MODE_LATE_MARGIN_MS));

    bs_window_mode_set_relock(&m, 0); /* unknown: the default */
    bs_window_mode_display_changed(&m, 0);
    bs_window_mode_check_due(&m, 0);
    bs_window_mode_check_due(&m, BS_WINDOW_MODE_RECHECK_MS);
    CHECK(bs_window_mode_next_check(&m) == BS_WINDOW_MODE_LATE_CHECK_MS);
}

static void test_a_lost_fullscreen_is_put_back_on_top(void)
{
    bs_window_mode m = focused_fullscreen();
    CHECK_INT(bs_window_mode_checked(&m, true), 0);
    CHECK_INT(bs_window_mode_checked(&m, false), BS_WM_TOPMOST | BS_WM_ENTER);
    bs_window_mode_focus(&m, false);
    CHECK_INT(bs_window_mode_checked(&m, false), BS_WM_ENTER); /* not on top while unfocused */
}

static void test_no_checks_for_a_window(void)
{
    bs_window_mode m;
    bs_window_mode_init(&m, false);
    bs_window_mode_display_changed(&m, 100);
    CHECK(bs_window_mode_next_check(&m) < 0);
    CHECK_INT(bs_window_mode_checked(&m, false), 0);
    /* A toggle drops the checks a fullscreen window had. */
    bs_window_mode f = focused_fullscreen();
    bs_window_mode_display_changed(&f, 100);
    bs_window_mode_toggle(&f, false);
    CHECK(bs_window_mode_next_check(&f) < 0);
}

static void test_windowed_place(void)
{
    bs_window_mode m = focused_fullscreen();
    bs_window_rect usable = {0, 0, 1920, 1040};
    bs_window_rect r = bs_window_mode_windowed_rect(&m, usable);
    CHECK_INT(r.w, 1280);
    CHECK_INT(r.h, 693);
    CHECK_INT(r.x, 320);
    CHECK_INT(r.y, 173);
    bs_window_mode_placed(&m, (bs_window_rect){10, 20, 800, 600}); /* fullscreen: not a window's place */
    CHECK(!m.have_rect);
    bs_window_mode_toggle(&m, false);
    bs_window_mode_placed(&m, (bs_window_rect){10, 20, 800, 600});
    bs_window_mode_toggle(&m, false);
    r = bs_window_mode_windowed_rect(&m, usable);
    CHECK_INT(r.x, 10);
    CHECK_INT(r.w, 800);
}

int main(void)
{
    RUN(test_on_top_only_while_focused_and_fullscreen);
    RUN(test_toggle_leaves_and_enters);
    RUN(test_toggle_is_ignored_while_text_is_typed);
    RUN(test_toggle_unfocused_enters_without_top);
    RUN(test_an_unasked_leave_is_put_back);
    RUN(test_a_leave_left_again_at_once_is_followed);
    RUN(test_our_own_leave_is_not_put_back);
    RUN(test_an_unasked_enter_is_followed);
    RUN(test_a_switch_is_checked_now_later_and_after_the_relock);
    RUN(test_the_late_check_waits_past_the_configured_relock);
    RUN(test_a_lost_fullscreen_is_put_back_on_top);
    RUN(test_no_checks_for_a_window);
    RUN(test_windowed_place);
    return test_report();
}
