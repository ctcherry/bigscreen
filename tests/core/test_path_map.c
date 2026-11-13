/* Path Mapping: table-driven cases for every rule the spec names. */
#include <stdlib.h>

#include "../test.h"
#include "core/path_map.h"

#define S BS_SOURCE_SONARR
#define R BS_SOURCE_RADARR
#define BOTH BS_SOURCE_BOTH

typedef struct map_case {
    const char *name;
    bs_source_scope source;
    const char *path;
    const char *expected; /* NULL: no rule matches */
} map_case;

static void run_cases(const bs_path_rule *rules, size_t rule_count, const map_case *cases, size_t case_count)
{
    for (size_t i = 0; i < case_count; i++) {
        const map_case *c = &cases[i];
        char *got = bs_path_map(rules, rule_count, c->source, c->path, NULL);
        if (c->expected)
            CHECK_AT(got && strcmp(got, c->expected) == 0, __FILE__, __LINE__, "%s: \"%s\" -> \"%s\", expected \"%s\"",
                     c->name, c->path, got ? got : "(no rule)", c->expected);
        else
            CHECK_AT(!got, __FILE__, __LINE__, "%s: \"%s\" -> \"%s\", expected no rule", c->name, c->path, got);
        free(got);
    }
}

#define RUN_CASES(rules, cases) run_cases(rules, sizeof rules / sizeof *rules, cases, sizeof cases / sizeof *cases)

static void test_longest_prefix_at_component_boundaries(void)
{
    /* Order deliberately puts the shorter prefix first. */
    const bs_path_rule rules[] = {
        {.from = (char *)"/data", .to = (char *)"/var/mnt/nas/data"},
        {.from = (char *)"/data/tv", .to = (char *)"/var/mnt/nas/TV"},
        {.from = (char *)"/data/tv/Kids", .to = (char *)"/var/mnt/kids"},
    };
    const map_case cases[] = {
        {"longest wins", S, "/data/tv/Show/S01E01.mkv", "/var/mnt/nas/TV/Show/S01E01.mkv"},
        {"longer still", S, "/data/tv/Kids/Bluey/e.mkv", "/var/mnt/kids/Bluey/e.mkv"},
        {"boundary: tvshows is not tv", S, "/data/tvshows/x.mkv", "/var/mnt/nas/data/tvshows/x.mkv"},
        {"boundary: Kidsville is not Kids", S, "/data/tv/Kidsville/x.mkv", "/var/mnt/nas/TV/Kidsville/x.mkv"},
        {"shorter rule", R, "/data/movies/Dune (2021)/Dune.mkv", "/var/mnt/nas/data/movies/Dune (2021)/Dune.mkv"},
        {"exact folder", S, "/data/tv", "/var/mnt/nas/TV"},
        {"trailing slash on path", S, "/data/tv/", "/var/mnt/nas/TV"},
        {"doubled slashes", S, "/data//tv///Show/e.mkv", "/var/mnt/nas/TV/Show/e.mkv"},
        {"prefix of a component", S, "/dat/x.mkv", NULL},
        {"unmatched", S, "/srv/x.mkv", NULL},
        {"relative", S, "data/tv/x.mkv", NULL},
        {"empty", S, "", NULL},
    };
    RUN_CASES(rules, cases);
}

static void test_reverse_order_gives_same_answers(void)
{
    const bs_path_rule rules[] = {
        {.from = (char *)"/data/tv/Kids", .to = (char *)"/var/mnt/kids"},
        {.from = (char *)"/data/tv", .to = (char *)"/var/mnt/nas/TV"},
        {.from = (char *)"/data", .to = (char *)"/var/mnt/nas/data"},
    };
    const map_case cases[] = {
        {"longest wins", S, "/data/tv/Show/S01E01.mkv", "/var/mnt/nas/TV/Show/S01E01.mkv"},
        {"shortest", S, "/data/x.mkv", "/var/mnt/nas/data/x.mkv"},
    };
    RUN_CASES(rules, cases);
    size_t index = 99;
    char *got = bs_path_map(rules, 3, S, "/data/tv/Kids/x.mkv", &index);
    CHECK_STR(got, "/var/mnt/kids/x.mkv");
    CHECK_INT(index, 0);
    free(got);
}

static void test_trailing_slashes_in_rules(void)
{
    const bs_path_rule rules[] = {
        {.from = (char *)"/tv/", .to = (char *)"/var/mnt/tv/"},
        {.from = (char *)"/", .to = (char *)"/var/mnt/root"},
    };
    const map_case cases[] = {
        {"from and to slashes", S, "/tv/Show/e.mkv", "/var/mnt/tv/Show/e.mkv"},
        {"root rule catches the rest", S, "/movies/m.mkv", "/var/mnt/root/movies/m.mkv"},
        {"root rule, Windows path", S, "D:\\x.mkv", NULL},
    };
    RUN_CASES(rules, cases);
}

static void test_per_source_rules(void)
{
    const bs_path_rule rules[] = {
        {.from = (char *)"/data", .to = (char *)"/var/mnt/tv", .source = BS_SOURCE_SONARR},
        {.from = (char *)"/data", .to = (char *)"/var/mnt/movies", .source = BS_SOURCE_RADARR},
        {.from = (char *)"/media", .to = (char *)"/var/mnt/both"},
        {.from = (char *)"/media/4k", .to = (char *)"/var/mnt/4k-movies", .source = BS_SOURCE_RADARR},
        {.from = (char *)"/media/x", .to = (char *)"/var/mnt/x-both"},
        {.from = (char *)"/media/x", .to = (char *)"/var/mnt/x-sonarr", .source = BS_SOURCE_SONARR},
        {.from = (char *)"/only-radarr", .to = (char *)"/var/mnt/r", .source = BS_SOURCE_RADARR},
    };
    const map_case cases[] = {
        {"sonarr rule", S, "/data/Show/e.mkv", "/var/mnt/tv/Show/e.mkv"},
        {"radarr rule", R, "/data/Film/f.mkv", "/var/mnt/movies/Film/f.mkv"},
        {"both", S, "/media/a.mkv", "/var/mnt/both/a.mkv"},
        {"both", R, "/media/a.mkv", "/var/mnt/both/a.mkv"},
        {"longer rule is radarr's only", R, "/media/4k/f.mkv", "/var/mnt/4k-movies/f.mkv"},
        {"sonarr skips radarr's longer rule", S, "/media/4k/e.mkv", "/var/mnt/both/4k/e.mkv"},
        {"source-specific beats both, same from", S, "/media/x/e.mkv", "/var/mnt/x-sonarr/e.mkv"},
        {"both used when no specific", R, "/media/x/f.mkv", "/var/mnt/x-both/f.mkv"},
        {"other source's rule never applies", S, "/only-radarr/f.mkv", NULL},
    };
    RUN_CASES(rules, cases);
}

static void test_backslashes_and_windows_paths(void)
{
    const bs_path_rule rules[] = {
        {.from = (char *)"D:\\Media\\TV", .to = (char *)"/var/mnt/tv"},
        {.from = (char *)"\\\\nas\\Movies", .to = (char *)"/var/mnt/movies"},
        {.from = (char *)"//nas2/share/", .to = (char *)"/var/mnt/nas2"},
        {.from = (char *)"/posix/Case", .to = (char *)"/var/mnt/case"},
    };
    const map_case cases[] = {
        {"drive letter", S, "D:\\Media\\TV\\Show\\Season 1\\e.mkv", "/var/mnt/tv/Show/Season 1/e.mkv"},
        {"drive letter, forward slashes", S, "D:/Media/TV/Show/e.mkv", "/var/mnt/tv/Show/e.mkv"},
        {"drive letter folds case", S, "d:\\media\\tv\\Show\\e.mkv", "/var/mnt/tv/Show/e.mkv"},
        {"remainder keeps its case", S, "D:\\MEDIA\\TV\\ShOw\\E.mkv", "/var/mnt/tv/ShOw/E.mkv"},
        {"drive boundary", S, "D:\\Media\\TVshows\\e.mkv", NULL},
        {"other drive", S, "E:\\Media\\TV\\e.mkv", NULL},
        {"UNC", R, "\\\\nas\\Movies\\Dune (2021)\\Dune.mkv", "/var/mnt/movies/Dune (2021)/Dune.mkv"},
        {"UNC folds case", R, "\\\\NAS\\movies\\Dune.mkv", "/var/mnt/movies/Dune.mkv"},
        {"UNC written with slashes", R, "//nas/Movies/Dune.mkv", "/var/mnt/movies/Dune.mkv"},
        {"UNC is not a POSIX path", R, "/nas/Movies/Dune.mkv", NULL},
        {"UNC from with slashes", R, "\\\\nas2\\share\\f.mkv", "/var/mnt/nas2/f.mkv"},
        {"POSIX rule is case-sensitive", S, "/posix/case/e.mkv", NULL},
        {"POSIX rule matches exact case", S, "/posix/Case/e.mkv", "/var/mnt/case/e.mkv"},
        {"backslashes in a POSIX-ish path", S, "\\posix\\Case\\e.mkv", "/var/mnt/case/e.mkv"},
    };
    RUN_CASES(rules, cases);
}

static void test_unicode_nfc(void)
{
    /* "Amélie" with é precomposed (NFC, U+00E9) and decomposed (NFD,
     * e + U+0301). */
    const bs_path_rule rules[] = {
        {.from = (char *)"/data/Am\xC3\xA9lie", .to = (char *)"/var/mnt/amelie"},
        {.from = (char *)"/films/Am\x65\xCC\x81lie", .to = (char *)"/var/mnt/films-amelie"},
        {.from = (char *)"D:\\\xC3\x89t\xC3\xA9", .to = (char *)"/var/mnt/ete"},
    };
    const map_case cases[] = {
        {"NFC path, NFC rule", R, "/data/Am\xC3\xA9lie/a.mkv", "/var/mnt/amelie/a.mkv"},
        {"NFD path, NFC rule", R, "/data/Am\x65\xCC\x81lie/a.mkv", "/var/mnt/amelie/a.mkv"},
        {"NFC path, NFD rule", R, "/films/Am\xC3\xA9lie/a.mkv", "/var/mnt/films-amelie/a.mkv"},
        /* CF-4: the file is opened by the bytes the source reported. */
        {"remainder keeps its own bytes (NFD)", R, "/data/Am\xC3\xA9lie/Caf\x65\xCC\x81.mkv",
         "/var/mnt/amelie/Caf\x65\xCC\x81.mkv"},
        {"remainder keeps its own bytes (NFC)", R, "/data/Am\x65\xCC\x81lie/Caf\xC3\xA9.mkv",
         "/var/mnt/amelie/Caf\xC3\xA9.mkv"},
        {"POSIX rule doesn't fold accented case", R, "/data/AM\xC3\x89LIE/a.mkv", NULL},
        {"Windows rule folds accented case", R, "d:\\\xC3\xA9t\xC3\xA9\\a.mkv", "/var/mnt/ete/a.mkv"},
    };
    RUN_CASES(rules, cases);
}

static void test_path_below_keeps_the_remainders_bytes(void)
{
    char *r;
    CHECK_STR(r = bs_path_below("/data/Am\xC3\xA9lie", "/data/Am\x65\xCC\x81lie/Caf\x65\xCC\x81.mkv"),
              "Caf\x65\xCC\x81.mkv");
    free(r);
}

static void test_a_drive_root_target_keeps_its_slash(void)
{
    /* CF-11: "C:" alone is the current folder on C:, not its root. */
    const bs_path_rule rules[] = {{.from = (char *)"/data/tv", .to = (char *)"C:/"}, {.from = (char *)"/data/m", .to = (char *)"/"}};
    const map_case cases[] = {
        {"the folder itself", S, "/data/tv", "C:/"},
        {"a file below", S, "/data/tv/Show/x.mkv", "C:/Show/x.mkv"},
        {"root target", S, "/data/m", "/"},
    };
    RUN_CASES(rules, cases);
}

static void test_no_rules_is_always_an_error(void)
{
    CHECK(bs_path_map(NULL, 0, S, "/data/x.mkv", NULL) == NULL);
}

static void test_path_below(void)
{
    char *r;
    CHECK_STR(r = bs_path_below("/tv/", "/tv/Show/Season 1/e.mkv"), "Show/Season 1/e.mkv");
    free(r);
    CHECK_STR(r = bs_path_below("/tv", "/tv"), "");
    free(r);
    CHECK(bs_path_below("/tv", "/tvshows/x") == NULL);
    CHECK_STR(r = bs_path_below("D:\\Media", "d:\\media\\Show\\e.mkv"), "Show/e.mkv");
    free(r);
    CHECK(bs_path_below("/Media", "/media/x") == NULL);
}

static void test_ascii_and_non_ascii_parts_take_the_same_decisions(void)
{
    /* One rule shape, matched by an ASCII path and by paths whose parts are
     * composed or decomposed non-ASCII: the ASCII fast path must decide what
     * the NFC and case-folding path decides. */
    const bs_path_rule posix[] = {
        {.from = (char *)"/data/Cafe/Shows", .to = (char *)"/mnt/a"},
        {.from = (char *)"/data/Caf\xC3\xA9/Shows", .to = (char *)"/mnt/b"},
    };
    const map_case posix_cases[] = {
        {"ascii", R, "/data/Cafe/Shows/x.mkv", "/mnt/a/x.mkv"},
        {"ascii, other case", R, "/data/cafe/Shows/x.mkv", NULL},
        {"composed", R, "/data/Caf\xC3\xA9/Shows/x.mkv", "/mnt/b/x.mkv"},
        {"decomposed", R, "/data/Cafe\xCC\x81/Shows/x.mkv", "/mnt/b/x.mkv"},
        {"non-ASCII below an ASCII match", R, "/data/Cafe/Shows/\xC3\x89t\xC3\xA9.mkv", "/mnt/a/\xC3\x89t\xC3\xA9.mkv"},
        {"composed, other case", R, "/data/CAF\xC3\x89/Shows/x.mkv", NULL},
    };
    RUN_CASES(posix, posix_cases);

    const bs_path_rule win[] = {
        {.from = (char *)"D:\\Media\\Shows", .to = (char *)"/mnt/a"},
        {.from = (char *)"D:\\Media\\Caf\xC3\xA9", .to = (char *)"/mnt/b"},
        {.from = (char *)"\\\\nas\\Share\\Kids", .to = (char *)"/mnt/c"},
    };
    const map_case win_cases[] = {
        {"ascii", R, "D:\\Media\\Shows\\x.mkv", "/mnt/a/x.mkv"},
        {"ascii, other case", R, "d:\\MEDIA\\shows\\x.mkv", "/mnt/a/x.mkv"},
        {"ascii, differs", R, "D:\\Media\\Show\\x.mkv", NULL},
        {"ascii, longer", R, "D:\\Media\\Showsx\\x.mkv", NULL},
        {"composed", R, "D:\\Media\\Caf\xC3\xA9\\x.mkv", "/mnt/b/x.mkv"},
        {"decomposed", R, "D:\\Media\\Cafe\xCC\x81\\x.mkv", "/mnt/b/x.mkv"},
        {"composed, other case", R, "d:\\media\\CAF\xC3\x89\\x.mkv", "/mnt/b/x.mkv"},
        {"decomposed, other case", R, "d:\\media\\CAFE\xCC\x81\\x.mkv", "/mnt/b/x.mkv"},
        {"ascii only, not the accented rule", R, "D:\\Media\\Cafe\\x.mkv", NULL},
        {"UNC ascii", R, "\\\\NAS\\share\\kids\\x.mkv", "/mnt/c/x.mkv"},
        {"UNC with a non-ASCII file", R, "\\\\nas\\Share\\Kids\\\xC3\xA9.mkv", "/mnt/c/\xC3\xA9.mkv"},
    };
    RUN_CASES(win, win_cases);

    CHECK(bs_path_same_folder("/a/Caf\xC3\xA9", "/a/Cafe\xCC\x81"));
    CHECK(!bs_path_same_folder("/a/Cafe", "/a/Caf\xC3\xA9"));
    CHECK(bs_path_same_folder("D:\\A\\b", "d:/a/B"));
}

int main(void)
{
    RUN(test_longest_prefix_at_component_boundaries);
    RUN(test_reverse_order_gives_same_answers);
    RUN(test_trailing_slashes_in_rules);
    RUN(test_per_source_rules);
    RUN(test_backslashes_and_windows_paths);
    RUN(test_unicode_nfc);
    RUN(test_path_below_keeps_the_remainders_bytes);
    RUN(test_a_drive_root_target_keeps_its_slash);
    RUN(test_no_rules_is_always_an_error);
    RUN(test_path_below);
    RUN(test_ascii_and_non_ascii_parts_take_the_same_decisions);
    return test_report();
}
