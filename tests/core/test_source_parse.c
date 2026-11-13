/* The /movie, /series and /episode parsers on awkward numbers and repeated
 * keys, called directly with JSON text. */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/sources/radarr_movie.h"
#include "core/sources/sonarr_series.h"

static bool parse_episodes(const char *json, bs_episode_list *out)
{
    char *error = NULL;
    bool ok = bs_sonarr_parse_episodes(json, strlen(json), "tvdb:9", out, &error);
    free(error);
    return ok;
}

static void test_a_season_or_episode_number_that_is_not_a_small_whole_number_skips_the_episode(void)
{
    const char *json =
        "[{\"id\":1,\"seasonNumber\":1e300,\"episodeNumber\":1},"
        "{\"id\":2,\"seasonNumber\":1,\"episodeNumber\":1.9},"
        "{\"id\":3,\"seasonNumber\":-1,\"episodeNumber\":1},"
        "{\"id\":4,\"seasonNumber\":1,\"episodeNumber\":4000000000},"
        "{\"id\":5,\"seasonNumber\":2,\"episodeNumber\":3}]";
    bs_episode_list list;
    CHECK(parse_episodes(json, &list));
    CHECK_INT(list.count, 1);
    if (list.count == 1) {
        CHECK_INT(list.items[0].season, 2);
        CHECK_INT(list.items[0].number, 3);
    }
    bs_episode_list_clear(&list);
}

static void test_an_absurd_year_runtime_or_id_reads_as_absent(void)
{
    const char *json = "[{\"id\":1e300,\"tmdbId\":603,\"title\":\"M\",\"year\":1e300,\"runtime\":-5.5}]";
    bs_movie_list movies = {0};
    char *error = NULL;
    CHECK(bs_radarr_parse_movies(json, strlen(json), &movies, &error));
    CHECK_INT(movies.count, 1);
    if (movies.count == 1) {
        CHECK_INT(movies.items[0].radarr_id, 0);
        CHECK_INT(movies.items[0].tmdb_id, 603);
        CHECK_INT(movies.items[0].year, 0);
        CHECK_INT(movies.items[0].runtime_min, 0);
    }
    bs_movie_list_clear(&movies);
    free(error);

    json = "[{\"id\":1,\"tvdbId\":81,\"title\":\"S\",\"year\":2020.5,\"runtime\":1e300,\"seasons\":[]}]";
    bs_series_list series = {0};
    CHECK(bs_sonarr_parse_series(json, strlen(json), &series, &error));
    CHECK_INT(series.count, 1);
    if (series.count == 1) {
        CHECK_INT(series.items[0].year, 0);
        CHECK_INT(series.items[0].runtime_min, 0);
    }
    bs_series_list_clear(&series);
    free(error);
}

static void test_a_whole_number_written_with_a_fraction_part_is_still_whole(void)
{
    bs_episode_list list;
    CHECK(parse_episodes("[{\"id\":1,\"seasonNumber\":2.0,\"episodeNumber\":3}]", &list));
    CHECK_INT(list.count, 1);
    bs_episode_list_clear(&list);
}

static void test_later_episodes_with_an_earlier_ones_key_are_dropped(void)
{
    const char *json =
        "[{\"id\":1,\"tvdbId\":500,\"seasonNumber\":1,\"episodeNumber\":1,\"title\":\"First\"},"
        "{\"id\":2,\"tvdbId\":500,\"seasonNumber\":1,\"episodeNumber\":2,\"title\":\"Repeat\"},"
        "{\"id\":3,\"tvdbId\":501,\"seasonNumber\":1,\"episodeNumber\":3,\"title\":\"Other\"},"
        "{\"id\":4,\"seasonNumber\":1,\"episodeNumber\":4,\"title\":\"No tvdb id\"},"
        "{\"id\":5,\"seasonNumber\":1,\"episodeNumber\":4,\"title\":\"Same fallback key\"}]";
    bs_episode_list list;
    CHECK(parse_episodes(json, &list));
    CHECK_INT(list.count, 3);
    if (list.count == 3) {
        CHECK_STR(list.items[0].title, "First");
        CHECK_STR(list.items[1].title, "Other");
        CHECK_STR(list.items[2].title, "No tvdb id");
    }
    bs_episode_list_clear(&list);
}

int main(void)
{
    RUN(test_a_season_or_episode_number_that_is_not_a_small_whole_number_skips_the_episode);
    RUN(test_an_absurd_year_runtime_or_id_reads_as_absent);
    RUN(test_a_whole_number_written_with_a_fraction_part_is_still_whole);
    RUN(test_later_episodes_with_an_earlier_ones_key_are_dropped);
    return test_report();
}
