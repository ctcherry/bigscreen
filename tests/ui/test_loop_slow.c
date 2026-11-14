/* Which section of a loop pass held the loop (src/ui/loop_slow.c, D-loop
 * decision 1): a section of 100 ms or more is logged by name, each at most
 * once every 10 s, the slow runs in between counted. The numbers on the
 * TVs are collected from their logs. */
#include "../test.h"
#include "ui/loop_slow.h"

static void test_a_section_under_100_ms_is_never_logged(void)
{
    bs_loop_slow t = {0};
    bs_loop_slow_line line = {0};
    CHECK(!bs_loop_slow_feed(&t, BS_SEC_SWAP, 99.9, 1000, &line));
    CHECK(!bs_loop_slow_feed(&t, BS_SEC_SWAP, 0, 2000, &line));
    /* Nor counted: the next slow run is logged at once, with nothing skipped. */
    CHECK(bs_loop_slow_feed(&t, BS_SEC_SWAP, 100, 3000, &line));
    CHECK_INT(line.skipped, 0);
}

static void test_the_first_slow_run_is_logged_at_once(void)
{
    bs_loop_slow t = {0};
    bs_loop_slow_line line = {.skipped = 7, .worst_ms = 7};
    CHECK(bs_loop_slow_feed(&t, BS_SEC_DRAIN_FS, 250, 5000, &line));
    CHECK_INT(line.skipped, 0);
    CHECK(line.worst_ms == 0);
}

static void test_a_second_slow_run_within_10_s_is_counted_not_logged(void)
{
    bs_loop_slow t = {0};
    bs_loop_slow_line line;
    CHECK(bs_loop_slow_feed(&t, BS_SEC_TICK, 150, 1000, &line));
    CHECK(!bs_loop_slow_feed(&t, BS_SEC_TICK, 400, 2000, &line));
    CHECK(!bs_loop_slow_feed(&t, BS_SEC_TICK, 120, 10999, &line));
    /* 10 s after the line: the next slow run carries the two skipped. */
    CHECK(bs_loop_slow_feed(&t, BS_SEC_TICK, 101, 11000, &line));
    CHECK_INT(line.skipped, 2);
    CHECK(line.worst_ms == 400);
    /* Then they start over. */
    CHECK(bs_loop_slow_feed(&t, BS_SEC_TICK, 101, 21000, &line));
    CHECK_INT(line.skipped, 0);
    CHECK(line.worst_ms == 0);
}

static void test_sections_are_limited_separately(void)
{
    bs_loop_slow t = {0};
    bs_loop_slow_line line;
    CHECK(bs_loop_slow_feed(&t, BS_SEC_SWAP, 500, 1000, &line));
    /* A slow swap doesn't silence a slow drain. */
    CHECK(bs_loop_slow_feed(&t, BS_SEC_DRAIN_PLAYER, 300, 1100, &line));
    CHECK(!bs_loop_slow_feed(&t, BS_SEC_SWAP, 500, 1200, &line));
    CHECK(!bs_loop_slow_feed(&t, BS_SEC_DRAIN_PLAYER, 300, 1300, &line));
}

static void test_every_section_has_a_name(void)
{
    for (int s = 0; s < BS_SEC_COUNT; s++) {
        const char *name = bs_loop_section_name((bs_loop_section)s);
        CHECK(name && name[0]);
        for (int o = 0; o < s; o++)
            CHECK(strcmp(name, bs_loop_section_name((bs_loop_section)o)) != 0);
    }
}

int main(void)
{
    RUN(test_a_section_under_100_ms_is_never_logged);
    RUN(test_the_first_slow_run_is_logged_at_once);
    RUN(test_a_second_slow_run_within_10_s_is_counted_not_logged);
    RUN(test_sections_are_limited_separately);
    RUN(test_every_section_has_a_name);
    return test_report();
}
