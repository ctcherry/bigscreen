/* The session's end and the loop's calls into the core (src/ui/core_calls.c,
 * UL-15): outside a call the session closes at once; inside one (nested
 * too) it closes once, when the outermost call returns. Whether Windows
 * sends WM_ENDSESSION during a mode switch is on the hardware checklist
 * (W10: sign out during a film). */
#include "../test.h"
#include "ui/core_calls.h"

static void test_outside_the_core_the_session_closes_at_once(void)
{
    bs_core_calls c = {0};
    CHECK(bs_core_calls_end_session(&c));
    /* Nothing is left for later. */
    bs_core_calls_enter(&c);
    CHECK(!bs_core_calls_leave(&c));
}

static void test_inside_the_core_the_close_waits_for_the_call_to_return(void)
{
    bs_core_calls c = {0};
    bs_core_calls_enter(&c);
    CHECK(!bs_core_calls_end_session(&c)); /* mid-switch: not now */
    CHECK(bs_core_calls_leave(&c));        /* the call returned: now */
    /* Once: the next call's return has nothing to do. */
    bs_core_calls_enter(&c);
    CHECK(!bs_core_calls_leave(&c));
}

static void test_nested_calls_wait_for_the_outermost(void)
{
    /* An event handled inside a drain, a key inside the dev actions. */
    bs_core_calls c = {0};
    bs_core_calls_enter(&c);
    bs_core_calls_enter(&c);
    CHECK(!bs_core_calls_end_session(&c));
    CHECK(!bs_core_calls_leave(&c));
    CHECK(bs_core_calls_leave(&c));
}

static void test_ending_twice_inside_one_call_closes_once(void)
{
    bs_core_calls c = {0};
    bs_core_calls_enter(&c);
    CHECK(!bs_core_calls_end_session(&c));
    CHECK(!bs_core_calls_end_session(&c));
    CHECK(bs_core_calls_leave(&c));
    CHECK(bs_core_calls_end_session(&c)); /* outside again: at once */
}

static void test_an_unmatched_leave_does_not_go_below_zero(void)
{
    bs_core_calls c = {0};
    CHECK(!bs_core_calls_leave(&c));
    CHECK(bs_core_calls_end_session(&c));
}

int main(void)
{
    RUN(test_outside_the_core_the_session_closes_at_once);
    RUN(test_inside_the_core_the_close_waits_for_the_call_to_return);
    RUN(test_nested_calls_wait_for_the_outermost);
    RUN(test_ending_twice_inside_one_call_closes_once);
    RUN(test_an_unmatched_leave_does_not_go_below_zero);
    return test_report();
}
