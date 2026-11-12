/* What the loop keeps awake, and when (src/ui/keep_awake.c, ticket 65). */
#include "../test.h"
#include "ui/keep_awake.h"

static void test_browsing_holds_nothing(void)
{
    bs_keep_awake k = bs_keep_awake_want(false, false, false);
    CHECK(!k.screensaver);
    CHECK(!k.display);
    CHECK(!k.system);
    CHECK(!bs_keep_awake_any(k));
}

static void test_playback_holds_everything(void)
{
    bs_keep_awake k = bs_keep_awake_want(true, false, false);
    CHECK(k.screensaver);
    CHECK(k.display);
    CHECK(k.system);
}

static void test_the_bench_holds_everything_while_browsing_too(void)
{
    bs_keep_awake k = bs_keep_awake_want(false, true, false);
    CHECK(k.screensaver);
    CHECK(k.display);
    CHECK(k.system);
    /* Its stand-in playback (the return phase) changes nothing. */
    CHECK(bs_keep_awake_same(k, bs_keep_awake_want(true, true, false)));
}

static void test_the_bench_turning_the_display_off_lets_go_of_the_display_only(void)
{
    bs_keep_awake k = bs_keep_awake_want(false, true, true);
    CHECK(!k.display);
    CHECK(k.screensaver); /* no screensaver behind the dark display */
    CHECK(k.system);      /* nor sleep */
    CHECK(bs_keep_awake_any(k));
}

static void test_display_off_means_nothing_without_the_bench(void)
{
    CHECK(bs_keep_awake_same(bs_keep_awake_want(true, false, true), bs_keep_awake_want(true, false, false)));
    CHECK(!bs_keep_awake_any(bs_keep_awake_want(false, false, true)));
}

static void test_same_compares_every_hold(void)
{
    bs_keep_awake a = {true, true, true};
    CHECK(bs_keep_awake_same(a, a));
    CHECK(!bs_keep_awake_same(a, (bs_keep_awake){false, true, true}));
    CHECK(!bs_keep_awake_same(a, (bs_keep_awake){true, false, true}));
    CHECK(!bs_keep_awake_same(a, (bs_keep_awake){true, true, false}));
}

int main(void)
{
    RUN(test_browsing_holds_nothing);
    RUN(test_playback_holds_everything);
    RUN(test_the_bench_holds_everything_while_browsing_too);
    RUN(test_the_bench_turning_the_display_off_lets_go_of_the_display_only);
    RUN(test_display_off_means_nothing_without_the_bench);
    RUN(test_same_compares_every_hold);
    return test_report();
}
