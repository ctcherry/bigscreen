/* A fresh mpv's setup (src/ui/mpv_setup.c, finding UL-16 and UL-7's
 * MPV_EVENT_SHUTDOWN): the [mpv] names kept per start, the log level
 * asked of mpv, and when mpv quitting by itself ends the core's file. */
#include "../test.h"
#include "ui/mpv_setup.h"

static const bs_player_option user[] = {{"hwdec", "no"}, {"vd-lavc-threads", "4"}};

/* The player sets the names at every fresh start (the first Play, and
 * after an abandon or SHUTDOWN): the list stays the config's, not one
 * more copy per start. */
static void test_the_names_dont_grow_across_fresh_starts(void)
{
    bs_mpv_names n = {0};
    for (int start = 0; start < 3; start++) {
        bs_mpv_names_set(&n, user, 2);
        CHECK_INT(n.count, 2);
    }
    CHECK_STR(n.names[0], "hwdec");
    CHECK_STR(n.names[1], "vd-lavc-threads");
    CHECK(bs_mpv_names_has(&n, "hwdec"));
    CHECK(bs_mpv_names_has(&n, "vd-lavc-threads"));
    CHECK(!bs_mpv_names_has(&n, "sid"));
    bs_mpv_names_free(&n);
    CHECK_INT(n.count, 0);
    CHECK(n.names == NULL);
}

static void test_no_options_leaves_no_names(void)
{
    bs_mpv_names n = {0};
    bs_mpv_names_set(&n, user, 2);
    bs_mpv_names_set(&n, NULL, 0);
    CHECK_INT(n.count, 0);
    CHECK(!bs_mpv_names_has(&n, "hwdec"));
    bs_mpv_names_free(&n); /* twice is fine */
    bs_mpv_names_free(&n);
}

/* The adapter keeps mpv's warnings and errors without debug logging, so
 * `warn` is enough; `v` with it. */
static void test_the_log_level_asked_of_mpv(void)
{
    CHECK_STR(bs_mpv_log_request(false), "warn");
    CHECK_STR(bs_mpv_log_request(true), "v");
}

/* mpv quit by itself: the core is told its file ended only while it is
 * still waiting on one. */
static void test_shutdown_ends_a_file_the_core_waits_on(void)
{
    CHECK(bs_mpv_shutdown_ends_file(true, 0));   /* loadfile sent, not started */
    CHECK(bs_mpv_shutdown_ends_file(false, 7));  /* playing, no END_FILE came */
    CHECK(!bs_mpv_shutdown_ends_file(false, 0)); /* stopped or ended already (idle=no after a stop) */
}

int main(void)
{
    RUN(test_the_names_dont_grow_across_fresh_starts);
    RUN(test_no_options_leaves_no_names);
    RUN(test_the_log_level_asked_of_mpv);
    RUN(test_shutdown_ends_a_file_the_core_waits_on);
    return test_report();
}
