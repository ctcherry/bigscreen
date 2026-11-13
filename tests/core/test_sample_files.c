/*
 * The search for one sample file per root folder (sources/sample_files.h),
 * in steps, on hand-written answers: which GET comes next, and what each
 * answer finds. No ports.
 */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/sources/sample_files.h"
#include "core/tunables.h"

static bs_root_folders folders_of(const char *const *paths, size_t count)
{
    bs_root_folders f = {.items = bs_xcalloc(count + 1, sizeof *f.items), .count = count};
    for (size_t i = 0; i < count; i++)
        f.items[i].path = bs_xstrdup(paths[i]);
    return f;
}

/* The next GET's path, or NULL when the search is over. */
static const char *next(bs_sample_search *s)
{
    const char *path;
    int timeout_ms;
    return bs_sample_search_next(s, &path, &timeout_ms) ? path : NULL;
}

static bool answer(bs_sample_search *s, const char *body) { return bs_sample_search_answer(s, body, strlen(body)); }

static const char *sample(const bs_sample_search *s, size_t folder) { return bs_sample_search_files(s)->paths[folder]; }

static void test_radarr_takes_the_first_file_under_each_root_folder(void)
{
    static const char *const paths[] = {"/movies", "/kids"};
    bs_root_folders folders = folders_of(paths, 2);
    bs_sample_search s;
    bs_sample_search_begin(&s, BS_RADARR, &folders);
    const char *path;
    int timeout_ms = 0;
    CHECK(bs_sample_search_next(&s, &path, &timeout_ms));
    CHECK_STR(path, "/movie");
    CHECK_INT(timeout_ms, BS_HTTP_CATALOG_TIMEOUT_MS);
    CHECK(answer(&s, "[{\"id\":1,\"tmdbId\":1,\"title\":\"Wanted\",\"hasFile\":false},"
                     "{\"id\":2,\"tmdbId\":2,\"title\":\"Dune\",\"hasFile\":true,\"movieFile\":{\"path\":\"/movies/Dune/Dune.mkv\"}},"
                     "{\"id\":3,\"tmdbId\":3,\"title\":\"Alien\",\"hasFile\":true,\"movieFile\":{\"path\":\"/movies/Alien/Alien.mkv\"}},"
                     "{\"id\":4,\"tmdbId\":4,\"title\":\"Bluey\",\"hasFile\":true,\"movieFile\":{\"path\":\"/kids/Bluey/Bluey.mkv\"}}]"));
    CHECK(next(&s) == NULL);
    CHECK_STR(sample(&s, 0), "/movies/Dune/Dune.mkv");
    CHECK_STR(sample(&s, 1), "/kids/Bluey/Bluey.mkv");
    bs_sample_search_end(&s);
    bs_root_folders_clear(&folders);
}

static void test_sonarr_asks_the_series_with_files_under_each_folder_in_order(void)
{
    static const char *const paths[] = {"/tv", "/anime"};
    bs_root_folders folders = folders_of(paths, 2);
    bs_sample_search s;
    bs_sample_search_begin(&s, BS_SONARR, &folders);
    const char *path;
    int timeout_ms = 0;
    CHECK(bs_sample_search_next(&s, &path, &timeout_ms));
    CHECK_STR(path, "/series");
    CHECK_INT(timeout_ms, BS_HTTP_TIMEOUT_MS);
    CHECK(answer(&s, "[{\"id\":7,\"path\":\"/tv/Empty\",\"statistics\":{\"episodeFileCount\":0}},"
                     "{\"id\":5,\"path\":\"/anime/Frieren\",\"statistics\":{\"episodeFileCount\":2}},"
                     "{\"id\":9,\"path\":\"/tv/Bluey\",\"statistics\":{\"episodeFileCount\":3}}]"));
    CHECK_STR(next(&s), "/episodefile?seriesId=5");
    CHECK(answer(&s, "[{\"id\":1,\"path\":\"/anime/Frieren/S01E01.mkv\"}]"));
    CHECK_STR(next(&s), "/episodefile?seriesId=9");
    CHECK(answer(&s, "[{\"id\":2,\"path\":\"\"},{\"id\":3,\"path\":\"/tv/Bluey/S01E01.mkv\"}]"));
    CHECK(next(&s) == NULL);
    CHECK_STR(sample(&s, 0), "/tv/Bluey/S01E01.mkv");
    CHECK_STR(sample(&s, 1), "/anime/Frieren/S01E01.mkv");
    bs_sample_search_end(&s);
    bs_root_folders_clear(&folders);
}

static void test_a_folder_that_has_its_sample_is_not_asked_again(void)
{
    static const char *const paths[] = {"/tv", "/anime"};
    bs_root_folders folders = folders_of(paths, 2);
    bs_sample_search s;
    bs_sample_search_begin(&s, BS_SONARR, &folders);
    CHECK_STR(next(&s), "/series");
    CHECK(answer(&s, "[{\"id\":1,\"path\":\"/tv/A\"},{\"id\":2,\"path\":\"/tv/B\"},"
                     "{\"id\":3,\"path\":\"/anime/C\"},{\"id\":4,\"path\":\"/tv/D\"}]"));
    CHECK_STR(next(&s), "/episodefile?seriesId=1");
    CHECK(answer(&s, "[{\"id\":1,\"path\":\"/tv/A/1.mkv\"}]"));
    /* /tv has its sample: B and D are skipped. */
    CHECK_STR(next(&s), "/episodefile?seriesId=3");
    CHECK(answer(&s, "[]"));
    CHECK(next(&s) == NULL);
    CHECK_STR(sample(&s, 0), "/tv/A/1.mkv");
    CHECK(sample(&s, 1) == NULL);
    bs_sample_search_end(&s);
    bs_root_folders_clear(&folders);
}

static void test_three_series_per_folder_at_most(void)
{
    static const char *const paths[] = {"/tv"};
    bs_root_folders folders = folders_of(paths, 1);
    bs_sample_search s;
    bs_sample_search_begin(&s, BS_SONARR, &folders);
    CHECK_STR(next(&s), "/series");
    CHECK(answer(&s, "[{\"id\":1,\"path\":\"/tv/A\"},{\"id\":2,\"path\":\"/tv/B\"},"
                     "{\"id\":3,\"path\":\"/tv/C\"},{\"id\":4,\"path\":\"/tv/D\"}]"));
    size_t asked = 0;
    for (const char *p; (p = next(&s));) {
        CHECK(strncmp(p, "/episodefile?seriesId=", 22) == 0);
        CHECK(strcmp(p, "/episodefile?seriesId=4") != 0);
        CHECK(answer(&s, "[]"));
        asked++;
        if (asked > 10)
            break;
    }
    CHECK_INT(asked, BS_SAMPLE_SERIES_TRIES);
    CHECK(sample(&s, 0) == NULL);
    bs_sample_search_end(&s);
    bs_root_folders_clear(&folders);
}

static void test_a_body_that_is_not_an_array_ends_the_search(void)
{
    static const char *const paths[] = {"/tv"};
    bs_root_folders folders = folders_of(paths, 1);
    bs_sample_search s;

    bs_sample_search_begin(&s, BS_RADARR, &folders);
    CHECK_STR(next(&s), "/movie");
    CHECK(!answer(&s, "<html>login</html>"));
    CHECK(next(&s) == NULL);
    bs_sample_search_end(&s);

    bs_sample_search_begin(&s, BS_SONARR, &folders);
    CHECK_STR(next(&s), "/series");
    CHECK(!answer(&s, "{\"error\":1}"));
    CHECK(next(&s) == NULL);
    bs_sample_search_end(&s);

    bs_sample_search_begin(&s, BS_SONARR, &folders);
    CHECK_STR(next(&s), "/series");
    CHECK(answer(&s, "[{\"id\":1,\"path\":\"/tv/A\"},{\"id\":2,\"path\":\"/tv/B\"}]"));
    CHECK_STR(next(&s), "/episodefile?seriesId=1");
    CHECK(!answer(&s, "{}"));
    CHECK(next(&s) == NULL);
    bs_sample_search_end(&s);

    bs_root_folders_clear(&folders);
}

static void test_the_deepest_root_folder_holding_a_file_gets_it(void)
{
    static const char *const paths[] = {"/tv", "/tv/kids"};
    bs_root_folders folders = folders_of(paths, 2);
    bs_sample_search s;
    bs_sample_search_begin(&s, BS_SONARR, &folders);
    CHECK_STR(next(&s), "/series");
    CHECK(answer(&s, "[{\"id\":1,\"path\":\"/tv/kids/Bluey\"},{\"id\":2,\"path\":\"/tv/Severance\"}]"));
    CHECK_STR(next(&s), "/episodefile?seriesId=1");
    CHECK(answer(&s, "[{\"id\":1,\"path\":\"/tv/kids/Bluey/S01E01.mkv\"}]"));
    CHECK_STR(next(&s), "/episodefile?seriesId=2");
    CHECK(answer(&s, "[{\"id\":2,\"path\":\"/tv/Severance/S01E01.mkv\"}]"));
    CHECK(next(&s) == NULL);
    CHECK_STR(sample(&s, 0), "/tv/Severance/S01E01.mkv");
    CHECK_STR(sample(&s, 1), "/tv/kids/Bluey/S01E01.mkv");
    bs_sample_search_end(&s);
    bs_root_folders_clear(&folders);
}

static void test_no_root_folders_asks_nothing(void)
{
    bs_root_folders folders = {0};
    bs_sample_search s;
    bs_sample_search_begin(&s, BS_SONARR, &folders);
    CHECK(next(&s) == NULL);
    bs_sample_search_end(&s);
}

int main(void)
{
    RUN(test_radarr_takes_the_first_file_under_each_root_folder);
    RUN(test_sonarr_asks_the_series_with_files_under_each_folder_in_order);
    RUN(test_a_folder_that_has_its_sample_is_not_asked_again);
    RUN(test_three_series_per_folder_at_most);
    RUN(test_a_body_that_is_not_an_array_ends_the_search);
    RUN(test_the_deepest_root_folder_holding_a_file_gets_it);
    RUN(test_no_root_folders_asks_nothing);
    return test_report();
}
