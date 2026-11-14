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

/* Ticket 228: winbox's "held for 1058 ms in the file-probe drain" was
 * Play's early switch, Windows' ChangeDisplaySettingsExW (995 ms), run
 * inside the drain. The switch is charged to itself. */
static void test_a_display_switch_inside_a_drain_is_charged_to_the_switch(void)
{
    bs_loop_slow t = {0};
    bs_loop_slow_line line;
    double drain_t0 = 15000;
    bs_loop_slow_nested(&t, 15020, 995); /* fed as BS_SEC_DISPLAY_SWITCH by the caller */
    CHECK(bs_loop_slow_feed(&t, BS_SEC_DISPLAY_SWITCH, 995, 16015, &line));
    double own = bs_loop_slow_own(&t, drain_t0, drain_t0 + 1058);
    CHECK(own > 62.9 && own < 63.1);
    /* So the drain's 63 ms isn't logged. */
    CHECK(!bs_loop_slow_feed(&t, BS_SEC_DRAIN_FS, own, drain_t0 + 1058, &line));
    char text[256];
    bs_loop_slow_line none = {0};
    bs_loop_slow_format(text, sizeof text, BS_SEC_DISPLAY_SWITCH, 995, &none);
    CHECK_STR(text, "the loop was held for 995 ms in the display switch (Windows changes the mode synchronously)");
}

static void test_a_switch_outside_a_section_is_not_taken_from_it(void)
{
    bs_loop_slow t = {0};
    bs_loop_slow_nested(&t, 1000, 900); /* the put-back at Stop, in SDL events */
    /* A section after it, and one before it, keep their whole time. */
    CHECK(bs_loop_slow_own(&t, 1900, 2150) == 250);
    CHECK(bs_loop_slow_own(&t, 500, 999) == 499);
    /* Two switches inside one section both come off it. */
    bs_loop_slow_nested(&t, 3010, 400);
    bs_loop_slow_nested(&t, 3500, 300);
    CHECK(bs_loop_slow_own(&t, 3000, 3850) == 150);
    /* The oldest are forgotten once the ring is full; the latest still count. */
    for (int i = 0; i < BS_LOOP_SLOW_NESTED_MAX; i++)
        bs_loop_slow_nested(&t, 10000 + i * 10, 5);
    CHECK(bs_loop_slow_own(&t, 9000, 11000) == 2000 - 5 * BS_LOOP_SLOW_NESTED_MAX);
}

static void test_every_other_section_says_window_messages_wait(void)
{
    char text[256];
    bs_loop_slow_line line = {.skipped = 2, .worst_ms = 140};
    bs_loop_slow_format(text, sizeof text, BS_SEC_DRAIN_FS, 1058, &line);
    CHECK_STR(text, "the loop was held for 1058 ms in the file-probe drain (window messages wait meanwhile); 2 more "
                    "over 100 ms since the last such line, the longest 140 ms");
    bs_loop_slow_format(text, sizeof text, BS_SEC_DISPLAY_SWITCH, 900, &line);
    CHECK_STR(text, "the loop was held for 900 ms in the display switch (Windows changes the mode synchronously); 2 "
                    "more over 100 ms since the last such line, the longest 140 ms");
}

int main(void)
{
    RUN(test_a_section_under_100_ms_is_never_logged);
    RUN(test_the_first_slow_run_is_logged_at_once);
    RUN(test_a_second_slow_run_within_10_s_is_counted_not_logged);
    RUN(test_sections_are_limited_separately);
    RUN(test_every_section_has_a_name);
    RUN(test_a_display_switch_inside_a_drain_is_charged_to_the_switch);
    RUN(test_a_switch_outside_a_section_is_not_taken_from_it);
    RUN(test_every_other_section_says_window_messages_wait);
    return test_report();
}
