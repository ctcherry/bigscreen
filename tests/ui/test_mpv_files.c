/* Which mpv event belongs to which load (src/ui/mpv_files.c): the
 * adapter's bookkeeping, driven as the drain reads mpv's queue. */
#include "../test.h"
#include "ui/mpv_files.h"

static void test_an_ordinary_file(void)
{
    uint64_t ended = 0;
    bs_mpv_files f = {0};
    bs_mpv_files_loaded(&f, 7);
    CHECK(bs_mpv_files_active(&f));
    CHECK_INT(bs_mpv_files_owed(&f), 7);
    CHECK_INT(bs_mpv_files_current(&f), 0); /* not started */
    CHECK_INT(bs_mpv_files_load_reply(&f, 7, true, 3), 0);
    CHECK_INT(bs_mpv_files_first_frame(&f), 0); /* a restart before its START_FILE isn't its */
    bs_mpv_files_start(&f, 3);
    CHECK_INT(bs_mpv_files_current(&f), 7);
    CHECK_INT(bs_mpv_files_first_frame(&f), 7);
    CHECK_INT(bs_mpv_files_first_frame(&f), 0); /* once */
    CHECK_INT(bs_mpv_files_end(&f, 3, &ended), 7);
    CHECK_INT(ended, 7);
    CHECK_INT(f.count, 0);
    CHECK(!bs_mpv_files_active(&f));
}

/* UL-7 scenario 1: load A, stop, load B, and only then A's events are read. */
static void test_a_stopped_files_start_is_not_taken_as_the_next_loads(void)
{
    uint64_t ended = 0;
    bs_mpv_files f = {0};
    bs_mpv_files_loaded(&f, 1);
    CHECK_INT(bs_mpv_files_stopped(&f), 1);
    CHECK_INT(bs_mpv_files_stopped(&f), 0); /* nothing more to stop */
    bs_mpv_files_loaded(&f, 2);
    bs_mpv_files_load_reply(&f, 1, true, 10);
    bs_mpv_files_start(&f, 10); /* A's START_FILE is not taken as B's */
    CHECK_INT(bs_mpv_files_current(&f), 0);
    CHECK_INT(bs_mpv_files_first_frame(&f), 0);
    CHECK_INT(bs_mpv_files_end(&f, 10, &ended), 0); /* A's end: its stop's, not the core's */
    CHECK_INT(ended, 1);
    bs_mpv_files_load_reply(&f, 2, true, 11);
    bs_mpv_files_start(&f, 11);
    CHECK_INT(bs_mpv_files_current(&f), 2);
    CHECK_INT(bs_mpv_files_first_frame(&f), 2);
    CHECK_INT(bs_mpv_files_end(&f, 11, &ended), 2);
    CHECK_INT(ended, 2);
}

static void test_a_replaced_file_is_let_go_without_a_stop(void)
{
    uint64_t ended = 0;
    bs_mpv_files f = {0};
    bs_mpv_files_loaded(&f, 1);
    bs_mpv_files_load_reply(&f, 1, true, 4);
    bs_mpv_files_start(&f, 4);
    bs_mpv_files_loaded(&f, 2);
    CHECK_INT(bs_mpv_files_current(&f), 0); /* A's time-pos no longer reaches the core */
    CHECK_INT(bs_mpv_files_end(&f, 4, &ended), 0);
    CHECK_INT(ended, 1);
    CHECK_INT(bs_mpv_files_owed(&f), 2);
}

static void test_a_refused_load_is_told_once_unless_let_go(void)
{
    bs_mpv_files f = {0};
    bs_mpv_files_loaded(&f, 5);
    CHECK_INT(bs_mpv_files_load_reply(&f, 5, false, 0), 5);
    CHECK_INT(f.count, 0);
    CHECK_INT(bs_mpv_files_load_reply(&f, 5, false, 0), 0); /* forgotten: not again */
    bs_mpv_files_loaded(&f, 6);
    bs_mpv_files_stopped(&f);
    CHECK_INT(bs_mpv_files_load_reply(&f, 6, false, 0), 0);
}

/* An [mpv] playlist option could start entries bigscreen never loaded. */
static void test_an_entry_that_is_not_ours_is_dropped(void)
{
    uint64_t ended = 5;
    bs_mpv_files f = {0};
    bs_mpv_files_start(&f, 99);
    CHECK_INT(bs_mpv_files_current(&f), 0);
    CHECK_INT(bs_mpv_files_end(&f, 99, &ended), 0);
    CHECK_INT(ended, 0);
}

static void test_more_loads_than_the_table_holds(void)
{
    bs_mpv_files f = {0};
    for (uint64_t i = 1; i <= 20; i++)
        bs_mpv_files_loaded(&f, i);
    CHECK_INT(f.count, BS_MPV_FILES_MAX);
    CHECK_INT(f.items[f.count - 1].load_id, 20);
    CHECK(bs_mpv_files_active(&f));
    CHECK_INT(bs_mpv_files_load_reply(&f, 1, false, 0), 0); /* the oldest went: its reply matches nothing */
}

static void test_a_reply_with_no_entry_takes_the_next_start(void)
{
    bs_mpv_files f = {0};
    bs_mpv_files_loaded(&f, 3);
    bs_mpv_files_load_reply(&f, 3, true, 0);
    bs_mpv_files_start(&f, 8);
    CHECK_INT(bs_mpv_files_current(&f), 3);
    CHECK_INT(bs_mpv_files_first_frame(&f), 3);
}

/* mpv quit by itself (MPV_EVENT_SHUTDOWN): the core is told its file ended
 * only while it still waits on one (moved from mpv_setup.c's
 * bs_mpv_shutdown_ends_file). */
static void test_shutdown_owes_the_core_only_a_file_it_waits_on(void)
{
    uint64_t ended = 0;
    bs_mpv_files f = {0};
    bs_mpv_files_loaded(&f, 1);
    CHECK_INT(bs_mpv_files_owed(&f), 1); /* loadfile sent, not started */
    bs_mpv_files_load_reply(&f, 1, true, 4);
    bs_mpv_files_start(&f, 4);
    CHECK_INT(bs_mpv_files_owed(&f), 1); /* playing, no END_FILE came */
    bs_mpv_files_stopped(&f);
    CHECK_INT(bs_mpv_files_owed(&f), 0); /* stopped (idle=no after a stop) */
    bs_mpv_files_loaded(&f, 2);
    bs_mpv_files_load_reply(&f, 2, true, 5);
    bs_mpv_files_start(&f, 5);
    bs_mpv_files_end(&f, 5, &ended);
    CHECK_INT(bs_mpv_files_owed(&f), 0); /* ended already */
}

static void test_reset_forgets_everything(void)
{
    bs_mpv_files f = {0};
    bs_mpv_files_loaded(&f, 1);
    bs_mpv_files_load_reply(&f, 1, true, 2);
    bs_mpv_files_start(&f, 2);
    bs_mpv_files_reset(&f);
    CHECK(!bs_mpv_files_active(&f));
    CHECK_INT(bs_mpv_files_current(&f), 0);
    CHECK_INT(f.playing, 0);
}

int main(void)
{
    RUN(test_an_ordinary_file);
    RUN(test_a_stopped_files_start_is_not_taken_as_the_next_loads);
    RUN(test_a_replaced_file_is_let_go_without_a_stop);
    RUN(test_a_refused_load_is_told_once_unless_let_go);
    RUN(test_an_entry_that_is_not_ours_is_dropped);
    RUN(test_more_loads_than_the_table_holds);
    RUN(test_a_reply_with_no_entry_takes_the_next_start);
    RUN(test_shutdown_owes_the_core_only_a_file_it_waits_on);
    RUN(test_reset_forgets_everything);
    return test_report();
}
