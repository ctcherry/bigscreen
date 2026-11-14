/* Whether the window can be seen (src/ui/visibility.c): SDL's events, the
 * OS's minimised state and the console's display power. Whether Windows
 * sends them as expected is on the hardware checklist (W13's hidden phase,
 * W14). */
#include "../test.h"
#include "ui/visibility.h"

#include <string.h>

static void test_seen_at_start(void)
{
    bs_visibility v = {0};
    CHECK(!bs_visibility_hidden(&v));
}

static void test_the_last_event_wins(void)
{
    bs_visibility v = {0};
    bs_visibility_event(&v, false); /* MINIMIZED */
    CHECK(bs_visibility_hidden(&v));
    bs_visibility_event(&v, true); /* RESTORED */
    CHECK(!bs_visibility_hidden(&v));
}

static void test_exposed_while_minimised_stays_hidden(void)
{
    /* Windows: MINIMIZED, then a WM_PAINT (EXPOSED) for the minimised
     * window. The OS still says minimised, so nothing is drawn. */
    bs_visibility v = {0};
    bs_visibility_event(&v, false);
    v.minimized = true;
    bs_visibility_event(&v, true);
    CHECK(bs_visibility_hidden(&v));
    v.minimized = false; /* restored */
    CHECK(!bs_visibility_hidden(&v));
}

static void test_display_off_hides_a_shown_window(void)
{
    bs_visibility v = {0};
    v.display_off = true;
    CHECK(bs_visibility_hidden(&v));
    bs_visibility_event(&v, true); /* an EXPOSED while it is off */
    CHECK(bs_visibility_hidden(&v));
    v.display_off = false;
    CHECK(!bs_visibility_hidden(&v));
}

static void test_display_on_again_keeps_an_event_hide(void)
{
    bs_visibility v = {0};
    bs_visibility_event(&v, false);
    v.display_off = true;
    v.display_off = false;
    CHECK(bs_visibility_hidden(&v));
}

static void test_console_display_states(void)
{
    CHECK(bs_visibility_display_state_off(0));
    CHECK(!bs_visibility_display_state_off(1));
    CHECK(!bs_visibility_display_state_off(2)); /* dimmed: still shown */
    CHECK(!bs_visibility_display_state_off(7));
}

static void test_why_names_the_display_then_minimised_then_hidden(void)
{
    bs_visibility v = {0};
    bs_visibility_event(&v, false);
    CHECK(!strcmp(bs_visibility_why(&v), "the window is hidden"));
    v.minimized = true;
    CHECK(!strcmp(bs_visibility_why(&v), "the window is minimised"));
    v.display_off = true;
    CHECK(!strcmp(bs_visibility_why(&v), "the display is off"));
    v.minimized = false;
    bs_visibility_event(&v, true);
    CHECK(!strcmp(bs_visibility_why(&v), "the display is off"));
}

int main(void)
{
    RUN(test_seen_at_start);
    RUN(test_the_last_event_wins);
    RUN(test_exposed_while_minimised_stays_hidden);
    RUN(test_display_off_hides_a_shown_window);
    RUN(test_display_on_again_keeps_an_event_hide);
    RUN(test_console_display_states);
    RUN(test_why_names_the_display_then_minimised_then_hidden);
    return test_report();
}
