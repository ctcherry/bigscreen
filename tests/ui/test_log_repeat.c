/* Collapsing repeated mpv log lines (src/ui/log_repeat.c, ticket 51). */
#include "../test.h"
#include "ui/log_repeat.h"

#define S 1000000000LL /* one second in ns */
#define WARN 1
#define DV "[ffmpeg/video] hevc: Multiple Dolby Vision RPUs found in one AU"

static void test_the_first_is_logged_and_the_rest_counted_until_another_line(void)
{
    bs_log_repeat r = {0};
    bs_log_repeat_report rep;
    CHECK(bs_log_repeat_feed(&r, WARN, DV, 0, &rep));
    CHECK_INT(rep.count, 0);
    for (int i = 1; i < 86; i++) {
        CHECK(!bs_log_repeat_feed(&r, WARN, DV, i * (S / 24), &rep));
        CHECK_INT(rep.count, 0);
    }
    CHECK(bs_log_repeat_feed(&r, WARN, "[cplayer] something else", 4 * S, &rep));
    CHECK_INT(rep.count, 85); /* logged before the new line */
    CHECK_INT(rep.level, WARN);
    CHECK_STR(rep.line, DV);
}

static void test_a_run_that_stops_gets_its_count_once_quiet(void)
{
    bs_log_repeat r = {0};
    bs_log_repeat_report rep;
    CHECK(bs_log_repeat_feed(&r, WARN, DV, 0, &rep));
    CHECK(!bs_log_repeat_feed(&r, WARN, DV, S / 2, &rep));
    CHECK(!bs_log_repeat_feed(&r, WARN, DV, S, &rep));
    CHECK(!bs_log_repeat_tick(&r, S + BS_LOG_REPEAT_QUIET_NS - 1, &rep));
    CHECK(bs_log_repeat_tick(&r, S + BS_LOG_REPEAT_QUIET_NS, &rep));
    CHECK_INT(rep.count, 2);
    CHECK_STR(rep.line, DV);
    CHECK(!bs_log_repeat_tick(&r, 10 * S, &rep)); /* once */
    /* The same line later starts a new run: logged in full again. */
    CHECK(bs_log_repeat_feed(&r, WARN, DV, 20 * S, &rep));
    CHECK_INT(rep.count, 0);
}

static void test_a_lone_line_again_after_a_quiet_spell_is_logged(void)
{
    bs_log_repeat r = {0};
    bs_log_repeat_report rep;
    CHECK(bs_log_repeat_feed(&r, WARN, DV, 0, &rep));
    CHECK(!bs_log_repeat_tick(&r, 5 * S, &rep)); /* nothing counted */
    CHECK(bs_log_repeat_feed(&r, WARN, DV, 5 * S, &rep));
    CHECK_INT(rep.count, 0);
}

static void test_a_run_that_goes_on_is_counted_every_so_often(void)
{
    bs_log_repeat r = {0};
    bs_log_repeat_report rep;
    CHECK(bs_log_repeat_feed(&r, WARN, DV, 0, &rep));
    size_t reported = 0, reports = 0;
    int64_t t = 0;
    for (int i = 1; i <= 24 * 70; i++) { /* every frame for 70 s */
        t = i * (S / 24);
        CHECK(!bs_log_repeat_feed(&r, WARN, DV, t, &rep));
        if (rep.count) {
            reported += rep.count;
            reports++;
        }
        CHECK(!bs_log_repeat_tick(&r, t, &rep)); /* never quiet */
    }
    CHECK_INT(reports, 2); /* at 30 s and 60 s */
    CHECK(bs_log_repeat_flush(&r, &rep));
    CHECK_INT(reported + rep.count, 24 * 70);
    CHECK(!bs_log_repeat_flush(&r, &rep));
    CHECK(bs_log_repeat_feed(&r, WARN, DV, t + 1, &rep)); /* forgotten by the flush */
}

static void test_level_and_text_both_have_to_match(void)
{
    bs_log_repeat r = {0};
    bs_log_repeat_report rep;
    CHECK(bs_log_repeat_feed(&r, WARN, DV, 0, &rep));
    CHECK(bs_log_repeat_feed(&r, 0, DV, 1, &rep)); /* same text as an error */
    CHECK(bs_log_repeat_feed(&r, 0, DV " ", 2, &rep));
    CHECK(!bs_log_repeat_feed(&r, 0, DV " ", 3, &rep));
}

static void test_alternating_lines_are_all_logged(void)
{
    bs_log_repeat r = {0};
    bs_log_repeat_report rep;
    for (int i = 0; i < 6; i++) {
        CHECK(bs_log_repeat_feed(&r, WARN, i % 2 ? "[a] one" : "[b] two", i, &rep));
        CHECK_INT(rep.count, 0);
    }
}

static void test_a_line_too_long_to_hold_is_always_logged(void)
{
    char longer[BS_LOG_REPEAT_LINE + 10];
    memset(longer, 'x', sizeof longer - 1);
    longer[sizeof longer - 1] = '\0';
    bs_log_repeat r = {0};
    bs_log_repeat_report rep;
    CHECK(bs_log_repeat_feed(&r, WARN, DV, 0, &rep));
    CHECK(!bs_log_repeat_feed(&r, WARN, DV, 1, &rep));
    CHECK(bs_log_repeat_feed(&r, WARN, longer, 2, &rep));
    CHECK_INT(rep.count, 1);
    CHECK(bs_log_repeat_feed(&r, WARN, longer, 3, &rep));
    CHECK_INT(rep.count, 0);
}

int main(void)
{
    RUN(test_the_first_is_logged_and_the_rest_counted_until_another_line);
    RUN(test_a_run_that_stops_gets_its_count_once_quiet);
    RUN(test_a_lone_line_again_after_a_quiet_spell_is_logged);
    RUN(test_a_run_that_goes_on_is_counted_every_so_often);
    RUN(test_level_and_text_both_have_to_match);
    RUN(test_alternating_lines_are_all_logged);
    RUN(test_a_line_too_long_to_hold_is_always_logged);
    return test_report();
}
