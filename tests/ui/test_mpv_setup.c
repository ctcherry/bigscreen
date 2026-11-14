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

/* Only the interop the hwdec needs (ticket 227): with mpv's default the
 * render context loads every one it was built with. */
static void test_the_interop_follows_the_platforms_hwdec(void)
{
    CHECK_STR(bs_mpv_hwdec_interop("vaapi", NULL, 0), "vaapi");          /* Linux: zero-copy */
    CHECK_STR(bs_mpv_hwdec_interop("d3d11va-copy", NULL, 0), "no");      /* Windows: a copy mode */
    CHECK(bs_mpv_hwdec_interop("auto", NULL, 0) == NULL);                /* mpv's default */
    CHECK(bs_mpv_hwdec_interop(NULL, NULL, 0) == NULL);
}

static void test_an_mpv_hwdec_picks_the_interop(void)
{
    static const bs_player_option no[] = {{"hwdec", "no"}};
    static const bs_player_option copy[] = {{"vd-lavc-threads", "4"}, {"hwdec", "vaapi-copy"}};
    static const bs_player_option nvdec[] = {{"hwdec", "nvdec"}};
    static const bs_player_option safe[] = {{"hwdec", "auto-safe"}};
    static const bs_player_option list[] = {{"hwdec", "vaapi,nvdec-copy"}};
    static const bs_player_option twice[] = {{"hwdec", "nvdec"}, {"hwdec", "vaapi"}};
    CHECK_STR(bs_mpv_hwdec_interop("vaapi", no, 1), "no");
    CHECK_STR(bs_mpv_hwdec_interop("vaapi", copy, 2), "no");
    CHECK(bs_mpv_hwdec_interop("vaapi", nvdec, 1) == NULL); /* needs cuda's: mpv's default */
    CHECK(bs_mpv_hwdec_interop("d3d11va-copy", safe, 1) == NULL);
    CHECK(bs_mpv_hwdec_interop("vaapi", list, 1) == NULL);
    CHECK_STR(bs_mpv_hwdec_interop("d3d11va-copy", twice, 2), "vaapi"); /* the last, as mpv takes it */
}

static void test_an_mpv_interop_wins(void)
{
    static const bs_player_option own[] = {{"hwdec", "no"}, {"gpu-hwdec-interop", "all"}};
    CHECK(bs_mpv_hwdec_interop("vaapi", own, 2) == NULL); /* the [mpv] one, set after, is the only one */
    CHECK(bs_mpv_hwdec_interop("d3d11va-copy", own + 1, 1) == NULL);
}

int main(void)
{
    RUN(test_the_names_dont_grow_across_fresh_starts);
    RUN(test_no_options_leaves_no_names);
    RUN(test_the_log_level_asked_of_mpv);
    RUN(test_the_interop_follows_the_platforms_hwdec);
    RUN(test_an_mpv_hwdec_picks_the_interop);
    RUN(test_an_mpv_interop_wins);
    return test_report();
}
