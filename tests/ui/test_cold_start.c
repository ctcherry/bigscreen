/* The cold start's stages (src/ui/cold_start.c): times since the process
 * started, the bench's baseline sample left out, and the log line. */
#include "../test.h"
#include "ui/cold_start.h"

static void test_stages_count_from_the_process_start(void)
{
    bs_cold_reset();
    bs_cold_mark_at(BS_COLD_MAIN, 1050);
    bs_cold_mark_at(BS_COLD_SDL, 1100);
    CHECK(bs_cold_ms(BS_COLD_MAIN) < 0); /* no origin yet */
    bs_cold_set_origin(1000);
    CHECK(bs_cold_ms(BS_COLD_MAIN) == 50);
    CHECK(bs_cold_ms(BS_COLD_SDL) == 100);
    CHECK(bs_cold_ms(BS_COLD_WINDOW) < 0);
}

static void test_the_first_mark_wins(void)
{
    bs_cold_reset();
    bs_cold_set_origin(0);
    bs_cold_mark_at(BS_COLD_FIRST_FRAME, 200);
    bs_cold_mark_at(BS_COLD_FIRST_FRAME, 300);
    CHECK(bs_cold_ms(BS_COLD_FIRST_FRAME) == 200);
}

static void test_a_pause_is_left_out_of_later_stages_only(void)
{
    bs_cold_reset();
    bs_cold_set_origin(0);
    bs_cold_mark_at(BS_COLD_CONTEXT, 100);
    bs_cold_pause(120, 3120); /* the bench's driver baseline sample */
    bs_cold_mark_at(BS_COLD_HOME, 3250);
    CHECK(bs_cold_ms(BS_COLD_CONTEXT) == 100);
    CHECK(bs_cold_ms(BS_COLD_HOME) == 250);
}

/* The core opens on its own thread; its stages are marked with their own
 * times once it is joined, which may be after the pause. */
static void test_a_stage_marked_late_keeps_its_own_time(void)
{
    bs_cold_reset();
    bs_cold_set_origin(0);
    bs_cold_pause(200, 3200);
    bs_cold_mark_at(BS_COLD_HOME, 3300);
    bs_cold_mark_at(BS_COLD_CORE, 150);  /* done before the pause */
    bs_cold_mark_at(BS_COLD_CHECKS, 1200); /* done during it */
    CHECK(bs_cold_ms(BS_COLD_CORE) == 150);
    CHECK(bs_cold_ms(BS_COLD_CHECKS) == 200);
    CHECK(bs_cold_ms(BS_COLD_HOME) == 300);
}

static void test_the_log_line_is_in_time_order_with_steps(void)
{
    bs_cold_reset();
    bs_cold_set_origin(0);
    bs_cold_mark_at(BS_COLD_MAIN, 10);
    bs_cold_mark_at(BS_COLD_GAMEPAD, 400); /* after the first frame */
    bs_cold_mark_at(BS_COLD_WINDOW, 60);
    bs_cold_mark_at(BS_COLD_HOME, 200);
    char buf[256];
    bs_cold_format(buf, sizeof buf);
    CHECK_STR(buf, "main 10 (+10), window 60 (+50), home 200 (+140), gamepad 400 (+200)");
    char tiny[20];
    bs_cold_format(tiny, sizeof tiny);
    CHECK_STR(tiny, "main 10 (+10)");
    bs_cold_reset();
    bs_cold_format(buf, sizeof buf);
    CHECK_STR(buf, "");
}

/* Ticket 32b: the log line's steps were timed on the raw clock, so the one
 * that held the bench's baseline sample read 3.5 s inside a 93 ms stage. */
static void test_steps_leave_a_pause_out_and_sum_to_the_stage(void)
{
    bs_cold_reset();
    bs_cold_set_origin(0);
    bs_cold_mark_at(BS_COLD_CONTEXT, 100);
    bs_cold_pause(130, 3630); /* the baseline, inside the program cache step */
    bs_cold_mark_at(BS_COLD_SHADERS, 3693);
    double t[5] = {100, 110, 120, 130, 3640}, end = 3693;
    double sum = 0;
    for (int i = 0; i < 4; i++)
        sum += bs_cold_span_ms(t[i], t[i + 1]);
    sum += bs_cold_span_ms(t[4], end);
    double stage = bs_cold_ms(BS_COLD_SHADERS) - bs_cold_ms(BS_COLD_CONTEXT);
    CHECK(bs_cold_span_ms(t[3], t[4]) == 10);
    CHECK(stage == 93);
    CHECK(sum <= stage + 1e-9);
    CHECK(bs_cold_span_ms(500, 400) == 0);
}

static void test_names(void)
{
    CHECK_STR(bs_cold_name(BS_COLD_FIRST_FRAME), "first_frame");
    CHECK_STR(bs_cold_name(BS_COLD_GAMEPAD), "gamepad");
    CHECK_STR(bs_cold_name(BS_COLD_COUNT), "?");
}

/* Ticket 86: the raw mark, for the bench's cold start. */
static void test_the_raw_mark_ignores_pauses_and_origin(void)
{
    bs_cold_reset();
    CHECK(bs_cold_at_ms(BS_COLD_CORE) < 0);
    bs_cold_set_origin(100);
    bs_cold_pause(200, 700);
    bs_cold_mark_at(BS_COLD_CORE, 500);
    CHECK(bs_cold_at_ms(BS_COLD_CORE) == 500);
    CHECK(bs_cold_ms(BS_COLD_CORE) == 100); /* the stage itself is cut at the pause's start */
}

int main(void)
{
    RUN(test_the_raw_mark_ignores_pauses_and_origin);
    RUN(test_stages_count_from_the_process_start);
    RUN(test_the_first_mark_wins);
    RUN(test_a_pause_is_left_out_of_later_stages_only);
    RUN(test_a_stage_marked_late_keeps_its_own_time);
    RUN(test_the_log_line_is_in_time_order_with_steps);
    RUN(test_steps_leave_a_pause_out_and_sum_to_the_stage);
    RUN(test_names);
    return test_report();
}
