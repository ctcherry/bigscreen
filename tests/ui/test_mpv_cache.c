/* The read-ahead cache's mpv options (src/ui/mpv_cache.c, ticket 30): the
 * list the Player adapter applies after its defaults and before [mpv]. */
#include "../test.h"
#include "ui/mpv_cache.h"

static const char *value(const bs_mpv_cache *c, const char *name)
{
    for (size_t i = 0; i < c->count; i++)
        if (strcmp(c->options[i].name, name) == 0)
            return c->options[i].value;
    return NULL;
}

static void test_the_default_is_always_on_with_500_mib_ahead(void)
{
    bs_mpv_cache c;
    bs_mpv_cache_options(500, &c);
    CHECK_INT(c.count, 5);
    CHECK_STR(c.options[0].name, "cache"); /* first: the others only matter with it on */
    CHECK_STR(value(&c, "cache"), "yes");
    CHECK_STR(value(&c, "demuxer-max-bytes"), "500MiB");
    CHECK_STR(value(&c, "demuxer-max-back-bytes"), "50MiB");
    CHECK_STR(value(&c, "cache-secs"), "86400");
    CHECK_STR(value(&c, "cache-pause"), "yes");
}

static void test_the_size_follows_cache_mb(void)
{
    bs_mpv_cache c;
    bs_mpv_cache_options(1, &c);
    CHECK_STR(value(&c, "demuxer-max-bytes"), "1MiB");
    bs_mpv_cache_options(4096, &c);
    CHECK_STR(value(&c, "demuxer-max-bytes"), "4096MiB");
    CHECK_STR(value(&c, "cache"), "yes");
}

static void test_zero_leaves_mpv_on_auto(void)
{
    bs_mpv_cache c;
    bs_mpv_cache_options(0, &c);
    CHECK_INT(c.count, 1);
    CHECK_STR(value(&c, "cache"), "auto");
    CHECK(value(&c, "demuxer-max-bytes") == NULL);
    CHECK(value(&c, "cache-secs") == NULL);
}

/* cache-secs never caps the read-ahead before the byte limit does, even
 * at the largest cache and a low bitrate (1 Mbit/s). */
static void test_the_time_limit_outlasts_the_largest_cache(void)
{
    double secs_of_4096_mib_at_1_mbit = 4096.0 * 1024 * 1024 * 8 / 1e6;
    CHECK(BS_MPV_CACHE_SECS > secs_of_4096_mib_at_1_mbit);
}

int main(void)
{
    RUN(test_the_default_is_always_on_with_500_mib_ahead);
    RUN(test_the_size_follows_cache_mb);
    RUN(test_zero_leaves_mpv_on_auto);
    RUN(test_the_time_limit_outlasts_the_largest_cache);
    return test_report();
}
