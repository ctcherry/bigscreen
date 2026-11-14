/* Search through the core: the Search Index's matching and ranking (read
 * from the results in the Screen Model), original and alternate titles,
 * the on-screen keyboard's edges, typed text and Backspace, `/`, the empty
 * texts, and the query surviving a visit to a Title. Windows ticket 54:
 * the field as a text field through real keys (Escape, Backspace at the OS
 * repeat, Enter to the results, "/" selecting the query). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include <sqlite3.h>

#include "core/core_internal.h"
#include "core/library.h"
#include "core/search_index.h"
#include "core/tunables.h"
#include "harness.h"

#define MV(n, ...) {.tmdb = (n), .file = "/m/x.mkv", .date_added = "2026-01-01T00:00:00Z", __VA_ARGS__}

static const char *const amelie_alts[] = {"Amelie from Montmartre", NULL};
static const char *const name_alts[] = {"Kimi no Na wa", NULL};
static const char *const blazers_alts[] = {"Space Battleship Yamato", NULL};

static const fake_movie movies[] = {
    MV(1, .title = "Star Wars", .year = 1977, .fanart = "f1"),
    MV(2, .title = "Star Trek", .year = 2009),
    MV(3, .title = "Lone Star", .year = 1996),
    MV(4, .title = "Wars of Stars", .year = 2001),
    MV(5, .title = "Spider-Man", .year = 2002),
    MV(6, .title = "Amélie", .year = 2001, .original_title = "Le Fabuleux Destin d'Amélie Poulain",
       .alternates = amelie_alts),
    MV(7, .title = "Tom & Jerry", .year = 2021),
    MV(8, .title = "Fast and Furious", .year = 2009),
    MV(9, .title = "Spirited Away", .year = 2001, .original_title = "Sen to Chihiro no Kamikakushi"),
    MV(10, .title = "Your Name.", .year = 2016, .alternates = name_alts),
    {.tmdb = 11, .title = "Star Ghost", .year = 2000}, /* no file: not in the Library */
};

static const fake_episode blazer_eps[] = {{1, 1, 5001, "One", "2025-01-01T00:00:00Z", 51, NULL, 45}};
static const fake_episode empty_eps[] = {{1, 1, 6001, "One", "2025-01-01T00:00:00Z", 0, NULL, 45}};

static const fake_series series[] = {
    {.id = 1, .tvdb = 500, .title = "Star Blazers", .year = 1974, .episodes = blazer_eps, .episode_count = 1,
     .alternates = blazers_alts},
    {.id = 2, .tvdb = 600, .title = "Star Empty", .year = 2020, .episodes = empty_eps, .episode_count = 1},
};

static bs_core *start(test_env *env)
{
    fake_radarr_serve_movies(&env->http, movies, sizeof movies / sizeof movies[0]);
    fake_sonarr_serve(&env->http, series, sizeof series / sizeof series[0]);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

static void press(bs_core *core, bs_action action) { bs_core_on_action(core, &(bs_action_event){.action = action}); }
static void press_n(bs_core *core, bs_action action, int n)
{
    while (n-- > 0)
        press(core, action);
}
static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
static bs_screen_kind top_kind(bs_core *core) { return bs_model_top(model(core))->kind; }

static bs_core *start_in_search(test_env *env)
{
    bs_core *core = start(env);
    press(core, BS_ACTION_SEARCH);
    return core;
}

static void type(bs_core *core, const char *text) { bs_core_on_text(core, text); }

static const bs_model_section *results(bs_core *core) { return bs_model_find_section(model(core), BS_SECTION_GRID); }

static const char *query(bs_core *core)
{
    const bs_model_section *row = bs_model_find_section(model(core), BS_SECTION_ROW);
    return row && row->item_count ? row->items[0].lines[0] : NULL;
}

static const char *focused_line(bs_core *core)
{
    const bs_model_item *item = bs_model_focused(model(core));
    return item ? item->lines[0] : NULL;
}

/* The results' titles, best first, joined with "|". */
static char *titles(bs_core *core)
{
    const bs_model_section *g = results(core);
    char *out = bs_xstrdup("");
    for (size_t i = 0; g && i < g->item_count; i++) {
        char *more = bs_xasprintf("%s%s%s", out, i ? "|" : "", g->items[i].lines[0]);
        free(out);
        out = more;
    }
    return out;
}

/* A fresh Search with `typed` entered; the caller frees the core's env. */
static char *search_for(bs_core *core, const char *typed)
{
    press(core, BS_ACTION_SEARCH);
    /* Clear whatever is there (it shows selected: one Backspace). */
    while (query(core))
        type(core, "\b");
    type(core, typed);
    return titles(core);
}

#define CHECK_SEARCH(core, typed, expected)                                                                 \
    do {                                                                                                    \
        char *got_ = search_for((core), (typed));                                                           \
        CHECK_AT(strcmp(got_, (expected)) == 0, __FILE__, __LINE__, "\"%s\" found [%s], expected [%s]",    \
                 (typed), got_, (expected));                                                                \
        free(got_);                                                                                         \
    } while (0)

/* ---- Matching ---------------------------------------------------------------------- */

static void test_every_query_word_must_start_a_word_of_the_title(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    CHECK_SEARCH(core, "sta wa", "Star Wars|Wars of Stars");
    CHECK_SEARCH(core, "sta war", "Star Wars|Wars of Stars");
    CHECK_SEARCH(core, "star wars", "Star Wars|Wars of Stars");
    CHECK_SEARCH(core, "wars of", "Wars of Stars");
    CHECK_SEARCH(core, "wars star", "Star Wars|Wars of Stars");
    CHECK_SEARCH(core, "tar", "");
    CHECK_SEARCH(core, "star wars x", "");
    test_env_free(env);
}

static void test_punctuation_case_and_accents_do_not_matter(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    CHECK_SEARCH(core, "spiderman", "Spider-Man");
    CHECK_SEARCH(core, "spider man", "Spider-Man");
    CHECK_SEARCH(core, "Spider-Man", "Spider-Man");
    CHECK_SEARCH(core, "SPIDER", "Spider-Man");
    CHECK_SEARCH(core, "amelie", "Amélie");
    CHECK_SEARCH(core, "AMÉLIE", "Amélie");
    CHECK_SEARCH(core, "fabuleux destin", "Amélie");
    test_env_free(env);
}

static void test_ampersand_and_and_are_the_same_word(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    CHECK_SEARCH(core, "tom and", "Tom & Jerry");
    CHECK_SEARCH(core, "tom &", "Tom & Jerry");
    CHECK_SEARCH(core, "fast & furious", "Fast and Furious");
    CHECK_SEARCH(core, "tom&jerry", "Tom & Jerry");
    test_env_free(env);
}

static void test_a_title_is_found_by_its_original_or_an_alternate_title(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    CHECK_SEARCH(core, "chihiro", "Spirited Away");        /* original title */
    CHECK_SEARCH(core, "kimi na", "Your Name.");           /* alternate title */
    CHECK_SEARCH(core, "montmartre", "Amélie");            /* alternate title with a main title elsewhere */
    CHECK_SEARCH(core, "yamato", "Star Blazers");          /* a Series' alternate title */
    CHECK_SEARCH(core, "away chihiro", "");                /* words come from one name, not two */
    test_env_free(env);
}

static void test_only_titles_with_something_to_play_are_searchable(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    CHECK_SEARCH(core, "ghost", "");
    CHECK_SEARCH(core, "star empty", "");
    test_env_free(env);
}

/* ---- Ranking ------------------------------------------------------------------------ */

static void test_starts_with_comes_first_then_word_matches_each_a_to_z(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    CHECK_SEARCH(core, "star", "Star Blazers|Star Trek|Star Wars|Lone Star|Wars of Stars");
    CHECK_SEARCH(core, "wars", "Wars of Stars|Star Wars"); /* "Wars of Stars" starts with it */
    test_env_free(env);
}

/* Tier 0 is the main title only: a Title whose alternate title starts with
 * the query ranks with the word matches (real data: "star" listed Andor,
 * alternate "Star Wars: Andor", above Star Wars). */
static void test_only_the_main_title_counts_for_starts_with(void)
{
    static const char *const andor_alts[] = {"Star Wars: Andor", NULL};
    static const fake_movie mine[] = {
        MV(21, .title = "Star Wars", .year = 1977),
        MV(22, .title = "Andor", .year = 2022, .alternates = andor_alts),
        MV(23, .title = "Lone Star", .year = 1996),
    };
    test_env *env = test_env_new();
    fake_radarr_serve_movies(&env->http, mine, sizeof mine / sizeof mine[0]);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    press(core, BS_ACTION_SEARCH);
    CHECK_SEARCH(core, "star", "Star Wars|Andor|Lone Star");
    CHECK_SEARCH(core, "andor", "Andor");
    test_env_free(env);
}

static void test_results_are_labelled_movie_or_series_with_the_year(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "star");
    const bs_model_section *g = results(core);
    CHECK(g != NULL);
    if (g && g->item_count == 5) {
        CHECK_INT(g->items[0].subject.kind, BS_SUBJECT_SERIES);
        CHECK_STR(g->items[0].subject.key, "tvdb:500");
        CHECK_STR(g->items[0].badge, "Series");
        CHECK_STR(g->items[0].lines[1], "1974");
        CHECK_INT(g->items[1].subject.kind, BS_SUBJECT_MOVIE);
        CHECK_STR(g->items[1].badge, "Movie");
        CHECK_STR(g->items[1].lines[1], "2009");
        CHECK_INT(g->items[1].card, BS_CARD_POSTER);
    }
    test_env_free(env);
}

static void test_the_normal_form_drops_punctuation_inside_words_and_keeps_and(void)
{
    char *a = bs_search_normalise("Spider-Man");
    char *b = bs_search_normalise("  Tom & Jerry!  ");
    char *c = bs_search_normalise("Ocean's Eleven: Café");
    CHECK_STR(a, "spiderman");
    CHECK_STR(b, "tom and jerry");
    CHECK_STR(c, "oceans eleven cafe");
    free(a);
    free(b);
    free(c);
}

/* ---- The screen and its keyboard ------------------------------------------------------ */

static void test_search_opens_with_the_hint_and_focus_on_a(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    CHECK_INT(model(core)->rail.current, BS_RAIL_SEARCH);
    CHECK(!model(core)->rail.focused);
    const bs_model_section *kb = bs_model_find_section(model(core), BS_SECTION_KEYBOARD);
    CHECK(kb != NULL);
    if (kb) {
        CHECK_INT(kb->columns, 6);
        CHECK_INT(kb->item_count, 39);
        CHECK_STR(kb->items[0].lines[0], "A");
        CHECK_STR(kb->items[25].lines[0], "Z");
        CHECK_STR(kb->items[26].lines[0], "0");
        CHECK_STR(kb->items[35].lines[0], "9");
        CHECK_STR(kb->items[36].lines[0], "Space");
        CHECK_STR(kb->items[37].lines[0], "Delete");
        CHECK_STR(kb->items[38].lines[0], "Clear");
    }
    CHECK_STR(focused_line(core), "A");
    CHECK_STR(results(core)->empty_text, "Search Movies and Series");
    CHECK_INT(results(core)->item_count, 0);
    CHECK(!model(core)->info.present);
    test_env_free(env);
}

static void test_the_keyboard_moves_in_six_columns_and_never_wraps(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    press(core, BS_ACTION_UP);
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core), "B");
    press_n(core, BS_ACTION_RIGHT, 4);
    CHECK_STR(focused_line(core), "F");
    press(core, BS_ACTION_RIGHT); /* no results: nowhere to go */
    CHECK_STR(focused_line(core), "F");
    CHECK_INT(model(core)->focus.section, 1);
    press(core, BS_ACTION_DOWN);
    CHECK_STR(focused_line(core), "L");
    press_n(core, BS_ACTION_DOWN, 4); /* rows: G..L, M..R, S..X, Y Z 0 1 2 3, 4..9 */
    CHECK_STR(focused_line(core), "9");
    press(core, BS_ACTION_DOWN); /* 9 is in the right third of the wide row */
    CHECK_STR(focused_line(core), "Clear");
    press(core, BS_ACTION_DOWN);
    CHECK_STR(focused_line(core), "Clear");
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core), "Clear");
    press(core, BS_ACTION_LEFT);
    CHECK_STR(focused_line(core), "Delete");
    press(core, BS_ACTION_LEFT);
    CHECK_STR(focused_line(core), "Space");
    press(core, BS_ACTION_UP);
    CHECK_STR(focused_line(core), "4"); /* the key above its left half */
    press(core, BS_ACTION_LEFT); /* the keyboard's left edge is the rail's */
    CHECK(model(core)->rail.focused);
    test_env_free(env);
}

static void test_left_from_the_first_column_reaches_the_rail(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    press(core, BS_ACTION_LEFT);
    CHECK(model(core)->rail.focused);
    press(core, BS_ACTION_RIGHT);
    CHECK(!model(core)->rail.focused);
    CHECK_STR(focused_line(core), "A");
    test_env_free(env);
}

static void test_the_on_screen_keys_type_space_delete_and_clear(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    press(core, BS_ACTION_SELECT); /* A */
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_SELECT); /* B */
    CHECK_STR(query(core), "ab");
    press_n(core, BS_ACTION_DOWN, 5);
    press(core, BS_ACTION_DOWN); /* the wide row, under B (column 1): Space */
    CHECK_STR(focused_line(core), "Space");
    press(core, BS_ACTION_SELECT);
    CHECK_STR(query(core), "ab ");
    press(core, BS_ACTION_SELECT); /* a second Space adds nothing */
    CHECK_STR(query(core), "ab ");
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_SELECT); /* Delete */
    CHECK_STR(query(core), "ab");
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_SELECT); /* Clear */
    CHECK(query(core) == NULL);
    press_n(core, BS_ACTION_LEFT, 2);
    press(core, BS_ACTION_SELECT); /* Space on an empty query adds nothing */
    CHECK(query(core) == NULL);
    test_env_free(env);
}

static void test_results_update_as_the_keyboard_types_and_the_top_hit_drives_the_information_area(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "sta");
    CHECK_INT(results(core)->item_count, 5);
    const bs_screen_model *m = model(core);
    CHECK(m->info.present);
    CHECK_STR(m->info.title, "Star Blazers");
    CHECK_INT(m->info.subject.kind, BS_SUBJECT_SERIES);
    CHECK_STR(focused_line(core), "A"); /* focus is still on the keyboard */
    test_env_free(env);
}

/* The keyboard's layout is in the model (screen_model.h): six columns, the
 * last three keys two cells wide, and every row ends on a full row of cells. */
static void test_the_keyboard_section_carries_its_shape(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    const bs_model_section *kb = bs_model_find_section(model(core), BS_SECTION_KEYBOARD);
    CHECK(kb != NULL);
    CHECK_INT(kb->columns, 6);
    CHECK_INT(kb->item_count, 39);
    for (size_t i = 0; i < kb->item_count; i++)
        CHECK_INT(kb->items[i].span, i >= 36 ? 2 : 0);
    CHECK_STR(kb->items[36].lines[0], "Space");
    /* Laid out by the contract: no row overflows or ends short. */
    int used = 0, rows = 0;
    for (size_t i = 0; i < kb->item_count; i++) {
        int span = kb->items[i].span > 1 ? kb->items[i].span : 1;
        CHECK(used + span <= kb->columns);
        used += span;
        if (used == kb->columns) {
            used = 0;
            rows++;
        }
    }
    CHECK_INT(used, 0);
    CHECK_INT(rows, 7);
    test_env_free(env);
}

/* The selected result, or -1; fails when more than one is selected. */
static int selected_result(bs_core *core)
{
    const bs_model_section *g = results(core);
    int found = -1;
    for (size_t i = 0; g && i < g->item_count; i++) {
        if (!g->items[i].selected)
            continue;
        CHECK(found < 0);
        found = (int)i;
    }
    return found;
}

/* US-1: the result the information area describes is `selected`, from the
 * keyboard as from the results, so a painter can scroll to it. */
static void test_the_result_the_information_area_describes_is_selected(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    CHECK_INT(selected_result(core), -1); /* no results, none selected */
    type(core, "s");
    CHECK_INT(results(core)->item_count, 7);
    CHECK_INT(selected_result(core), 0);
    press_n(core, BS_ACTION_RIGHT, 6); /* across the keyboard into the results */
    press(core, BS_ACTION_DOWN);       /* the second row */
    CHECK_INT(model(core)->focus.item, 4);
    CHECK_INT(selected_result(core), 4);
    CHECK_STR(results(core)->items[4].subject.key, model(core)->info.subject.key);
    press(core, BS_ACTION_LEFT); /* back to the keyboard: the result stays selected */
    CHECK_INT(model(core)->focus.section, 1);
    CHECK_INT(selected_result(core), 4);
    CHECK_STR(results(core)->items[4].subject.key, model(core)->info.subject.key);
    type(core, "t");
    CHECK_INT(selected_result(core), 0);
    CHECK_STR(results(core)->items[0].subject.key, model(core)->info.subject.key);
    type(core, "qqq"); /* no results */
    CHECK_INT(selected_result(core), -1);
    test_env_free(env);
}

static void test_the_information_area_shows_the_follow_state_tag(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "sta");
    CHECK_STR(model(core)->info.title, "Star Blazers");
    CHECK(model(core)->info.tag == NULL); /* Automatic: no tag */
    bs_core_set_follow(core, "tvdb:500", BS_FOLLOW_FOLLOWING);
    CHECK_STR(model(core)->info.tag, "Following");
    bs_core_set_follow(core, "tvdb:500", BS_FOLLOW_IGNORED);
    CHECK_STR(model(core)->info.tag, "Ignored");
    bs_core_set_follow(core, "tvdb:500", BS_FOLLOW_AUTOMATIC);
    CHECK(model(core)->info.tag == NULL);
    test_env_free(env);
}

static void test_right_from_the_last_column_enters_the_results_and_left_comes_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "star");
    press_n(core, BS_ACTION_RIGHT, 5);
    CHECK_STR(focused_line(core), "F");
    press(core, BS_ACTION_RIGHT);
    CHECK_INT(model(core)->focus.section, 2);
    CHECK_INT(model(core)->focus.item, 0);
    CHECK_STR(focused_line(core), "Star Blazers");
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core), "Lone Star"); /* 4 columns, so index 3 */
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core), "Lone Star");
    CHECK_STR(model(core)->info.title, "Lone Star"); /* the focused result drives the information area */
    press(core, BS_ACTION_DOWN);
    CHECK_STR(focused_line(core), "Wars of Stars"); /* the short last row's only poster */
    press(core, BS_ACTION_DOWN);
    CHECK_STR(focused_line(core), "Wars of Stars");
    press(core, BS_ACTION_LEFT); /* column 0 of row 1: back to the keyboard, on the key we left */
    CHECK_INT(model(core)->focus.section, 1);
    CHECK_STR(focused_line(core), "F");
    press(core, BS_ACTION_RIGHT); /* the results remember their focus */
    CHECK_STR(focused_line(core), "Wars of Stars");
    press(core, BS_ACTION_UP);
    CHECK_STR(focused_line(core), "Star Blazers");
    press(core, BS_ACTION_LEFT);
    CHECK_INT(model(core)->focus.section, 1);
    CHECK_STR(focused_line(core), "F");
    test_env_free(env);
}

/* first / last (Home and End on a keyboard): the ends of the results; nothing
 * while focus is on the on-screen keyboard (CS-4, batch 12 answer 5). */
static void test_first_and_last_go_to_the_ends_of_the_results_and_leave_the_keyboard_alone(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "star");
    CHECK_INT(results(core)->item_count, 5);
    CHECK_STR(focused_line(core), "A");
    uint64_t r0 = model(core)->revision;
    press(core, BS_ACTION_LAST);
    press(core, BS_ACTION_FIRST);
    CHECK(model(core)->revision == r0);
    CHECK_INT(model(core)->focus.section, 1);
    CHECK_STR(focused_line(core), "A");
    CHECK_STR(query(core), "star");
    press_n(core, BS_ACTION_RIGHT, 6); /* into the results */
    CHECK_STR(focused_line(core), "Star Blazers");
    press(core, BS_ACTION_LAST);
    CHECK_INT(model(core)->focus.section, 2);
    CHECK_STR(focused_line(core), "Wars of Stars");
    CHECK_STR(model(core)->info.title, "Wars of Stars");
    uint64_t r1 = model(core)->revision;
    press(core, BS_ACTION_LAST); /* already there: nothing changes */
    CHECK(model(core)->revision == r1);
    press(core, BS_ACTION_FIRST);
    CHECK_STR(focused_line(core), "Star Blazers");
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    test_env_free(env);
}

static void test_no_matches_says_so_and_focus_stays_on_the_keyboard(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "xyz");
    CHECK_INT(results(core)->item_count, 0);
    CHECK_STR(results(core)->empty_text, "No Movies or Series match \"xyz\"");
    CHECK_INT(model(core)->focus.section, 1);
    press_n(core, BS_ACTION_RIGHT, 5);
    press(core, BS_ACTION_RIGHT);
    CHECK_INT(model(core)->focus.section, 1);
    CHECK(!model(core)->info.present);
    test_env_free(env);
}

/* ---- Typed text and Back ---------------------------------------------------------------- */

/* A key as the loop sends it: SDL's name, the kernel code, and whether it
 * is an OS repeat. */
static void key(bs_core *core, const char *name, int code, bool down, bool repeat)
{
    bs_core_on_key(core, &(bs_raw_key){name, code, down, NULL, repeat});
}
static void tap(bs_core *core, const char *name, int code)
{
    key(core, name, code, true, false);
    key(core, name, code, false, false);
}

static bool query_selected(bs_core *core)
{
    const bs_model_section *row = bs_model_find_section(model(core), BS_SECTION_ROW);
    return row && row->item_count && row->items[0].selected;
}

/* Windows ticket 54: Escape (and any Back) is Back, never a delete. Search
 * opened with "/" from Movies goes back to Movies. */
static void test_escape_goes_back_and_never_deletes(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env); /* "/" from the Movies grid */
    type(core, "ab");
    tap(core, "Escape", 1);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK_INT(model(core)->rail.current, BS_RAIL_MOVIES);
    press(core, BS_ACTION_SEARCH);
    CHECK_STR(query(core), "ab"); /* nothing was deleted */
    /* Opened from the rail, Back goes to the rail, as on any section root. */
    press(core, BS_ACTION_LEFT);
    press(core, BS_ACTION_SELECT);
    CHECK(!model(core)->rail.focused);
    press(core, BS_ACTION_BACK);
    CHECK(model(core)->rail.focused);
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    CHECK_STR(query(core), "ab");
    test_env_free(env);
}

/* Backspace deletes, at the OS repeat; on an empty field it does nothing.
 * The remote's Back and the pad's B still go back. */
static void test_backspace_deletes_with_the_os_repeat_and_does_nothing_when_empty(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "abcd");
    key(core, "Backspace", 14, true, false);
    CHECK_STR(query(core), "abc");
    key(core, "Backspace", 14, true, true); /* SDL's repeats, at the OS rate */
    key(core, "Backspace", 14, true, true);
    CHECK_STR(query(core), "a");
    key(core, "Backspace", 14, true, true);
    key(core, "Backspace", 14, true, true); /* empty: nothing, not Back */
    key(core, "Backspace", 14, false, false);
    CHECK(query(core) == NULL);
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    CHECK(!model(core)->rail.focused);
    tap(core, "Backspace", 14);
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    CHECK(!model(core)->rail.focused);
    /* The mapper's own deadlines don't repeat it either. */
    CHECK(bs_core_next_deadline_ms(core) < 0 || bs_core_next_deadline_ms(core) > env->clock.monotonic_ms);
    tap(core, "AC Back", 158); /* the remote's Back */
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    press(core, BS_ACTION_SEARCH);
    bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_BUTTON, .pad = 0, .control = BS_PAD_B, .down = true});
    bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_BUTTON, .pad = 0, .control = BS_PAD_B, .down = false});
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    test_env_free(env);
}

/* Outside Search, Backspace is Back as before, and an OS repeat of it (or
 * of anything) is ignored. */
static void test_outside_search_backspace_is_back_and_os_repeats_are_ignored(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    tap(core, "Return", 28); /* a Movie page */
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    key(core, "Backspace", 14, true, false);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    key(core, "Backspace", 14, true, true); /* a repeat would have reached the rail */
    key(core, "Backspace", 14, false, false);
    CHECK(!model(core)->rail.focused);
    key(core, "Right", 106, true, false);
    key(core, "Right", 106, true, true);
    key(core, "Right", 106, true, true);
    key(core, "Right", 106, false, false);
    CHECK_INT(model(core)->focus.item, 1);
    test_env_free(env);
}

/* Held arrows repeat on the on-screen keyboard and the results at the
 * app's rate (the Input Mapper's, on the core's deadlines). */
static void advance(test_env *env, bs_core *core, int64_t ms)
{
    for (int64_t t = 0; t < ms; t += 10) {
        fake_clock_advance(&env->clock, 10);
        int64_t dl = bs_core_next_deadline_ms(core);
        if (dl >= 0 && env->clock.monotonic_ms >= dl)
            bs_core_tick(core);
    }
}

static void test_held_arrows_repeat_on_the_keyboard_and_the_results(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "star");
    key(core, "Right", 106, true, false);
    CHECK_STR(focused_line(core), "B");
    advance(env, core, BS_REPEAT_DELAY_MS + 1000 / BS_REPEAT_RATE_HZ + 5); /* two repeats */
    CHECK_STR(focused_line(core), "D");
    advance(env, core, 3 * 1000 / BS_REPEAT_RATE_HZ); /* E, F, then into the results */
    CHECK_STR(focused_line(core), "Star Blazers");
    advance(env, core, 2 * 1000 / BS_REPEAT_RATE_HZ);
    CHECK_STR(focused_line(core), "Star Wars");
    key(core, "Right", 106, false, false);
    test_env_free(env);
}

/* Enter after typing goes to the first result, never types the focused
 * key; arrows then move through the results and Up from their top row is
 * the keyboard again. With no results it does nothing. */
static void test_enter_after_typing_goes_to_the_first_result(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "xyz");
    tap(core, "Return", 28);
    CHECK_STR(query(core), "xyz"); /* no "a" */
    CHECK_INT(model(core)->focus.section, 1);
    CHECK_STR(focused_line(core), "A");
    type(core, "\b\b\bstar");
    tap(core, "Return", 28);
    CHECK_STR(query(core), "star");
    CHECK_INT(model(core)->focus.section, 2);
    CHECK_STR(focused_line(core), "Star Blazers");
    tap(core, "Right", 106);
    tap(core, "Down", 108);
    CHECK_STR(focused_line(core), "Wars of Stars");
    tap(core, "Up", 103);
    tap(core, "Up", 103); /* the top row: back to the keyboard, on the key it left */
    CHECK_INT(model(core)->focus.section, 1);
    CHECK_STR(focused_line(core), "A");
    type(core, "\b"); /* "sta": typing again */
    tap(core, "Keypad Enter", 96);
    CHECK_INT(model(core)->focus.section, 2);
    CHECK_STR(focused_line(core), "Star Blazers"); /* the first result again */
    tap(core, "Return", 28); /* on a result, Enter opens it */
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    test_env_free(env);
}

/* Remote OK and pad A press the focused key; so does Enter once the arrows
 * have driven the on-screen keyboard (a remote whose OK is KEY_ENTER). */
static void test_ok_and_enter_after_the_arrows_press_the_focused_key(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    tap(core, "Select", 353); /* a remote's OK (KEY_SELECT) */
    CHECK_STR(query(core), "a");
    tap(core, "", 352); /* KEY_OK, no SDL name */
    CHECK_STR(query(core), "aa");
    bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_BUTTON, .pad = 0, .control = BS_PAD_A, .down = true});
    bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_BUTTON, .pad = 0, .control = BS_PAD_A, .down = false});
    CHECK_STR(query(core), "aaa");
    type(core, "\b\b\b");
    type(core, "sta");
    tap(core, "Right", 106); /* the arrows drive the keyboard: Enter presses B */
    tap(core, "Return", 28);
    CHECK_STR(query(core), "stab");
    CHECK_INT(model(core)->focus.section, 1);
    tap(core, "Return", 28); /* and again */
    CHECK_STR(query(core), "stabb");
    type(core, "\b\b"); /* typing again: Enter goes to the results */
    tap(core, "Return", 28);
    CHECK_STR(query(core), "sta");
    CHECK_INT(model(core)->focus.section, 2);
    test_env_free(env);
}

/* "/" (or the rail) shows the query selected: a typed character replaces
 * it, Backspace clears it, arrows and Enter keep it. */
static void test_slash_selects_the_query_to_type_over(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    CHECK(!query_selected(core)); /* nothing to select */
    type(core, "star");
    CHECK(!query_selected(core));
    tap(core, "/", 53);
    type(core, "/"); /* the text event of the "/" key: ignored, keeps it */
    CHECK(query_selected(core));
    type(core, "s");
    CHECK_STR(query(core), "s");
    CHECK(!query_selected(core));
    type(core, "pider");

    tap(core, "/", 53);
    CHECK(query_selected(core));
    key(core, "Backspace", 14, true, false);
    key(core, "Backspace", 14, true, true);
    key(core, "Backspace", 14, false, false);
    CHECK(query(core) == NULL);
    CHECK_INT(top_kind(core), BS_SCREEN_search);

    type(core, "star");
    tap(core, "/", 53);
    tap(core, "Down", 108);
    CHECK(!query_selected(core));
    type(core, "t");
    CHECK_STR(query(core), "start");
    type(core, "\b");

    tap(core, "/", 53);
    tap(core, "Return", 28);
    CHECK(!query_selected(core));
    CHECK_STR(query(core), "star");
    CHECK_INT(model(core)->focus.section, 2);

    /* From another section with "/", and from the rail. */
    tap(core, "Escape", 1);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    tap(core, "/", 53);
    CHECK(query_selected(core));
    press(core, BS_ACTION_LEFT);
    press(core, BS_ACTION_UP);
    press(core, BS_ACTION_SELECT); /* Series */
    press(core, BS_ACTION_LEFT);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT); /* Search */
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    CHECK(query_selected(core));
    type(core, "w");
    CHECK_STR(query(core), "w");
    test_env_free(env);
}

/* CS-3. Shift+/ is "?" (the key is named "/", typed "?") and a capital is
 * Shift, then the letter: neither may drop or re-select the query before
 * the text event arrives. */
static void test_a_shifted_key_types_over_the_selected_query(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "who");
    tap(core, "/", 53);
    CHECK(query_selected(core));
    bs_core_on_key(core, &(bs_raw_key){"/", 53, true, "?", false}); /* Shift+/ */
    type(core, "?");
    bs_core_on_key(core, &(bs_raw_key){"/", 53, false, "?", false});
    CHECK_STR(query(core), "?");
    type(core, "\b");
    CHECK(query(core) == NULL);

    type(core, "star");
    tap(core, "/", 53);
    CHECK(query_selected(core));
    key(core, "Left Shift", 42, true, false); /* a capital W: Shift first */
    CHECK(query_selected(core));
    type(core, "W");
    key(core, "Left Shift", 42, false, false);
    CHECK_STR(query(core), "W");
    test_env_free(env);
}

static void test_typing_deletes_whole_characters_and_ignores_controls_and_the_search_key(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "am\xc3\xa9"); /* "amé" */
    CHECK_STR(query(core), "am\xc3\xa9");
    type(core, "\b");
    CHECK_STR(query(core), "am");
    type(core, "/\n\t");
    CHECK_STR(query(core), "am");
    type(core, " li");
    CHECK_STR(query(core), "am li");
    test_env_free(env);
}

static void test_wants_text_while_search_has_the_screen_and_no_overlay(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(!model(core)->wants_text);
    type(core, "star"); /* nobody wants it */
    press(core, BS_ACTION_SEARCH);
    CHECK(model(core)->wants_text);
    CHECK(query(core) == NULL);
    type(core, "star");
    press_n(core, BS_ACTION_RIGHT, 7); /* into the results, on the second: a Movie */
    press(core, BS_ACTION_MENU); /* the Menu over the focused result */
    CHECK(model(core)->overlay.active);
    CHECK(!model(core)->wants_text);
    type(core, "x");
    press(core, BS_ACTION_BACK);
    CHECK(model(core)->wants_text);
    CHECK_STR(query(core), "star");
    press(core, BS_ACTION_SELECT); /* open the Title */
    CHECK(!model(core)->wants_text);
    test_env_free(env);
}

/* ---- Opening Search and keeping its state -------------------------------------------------- */

static void test_slash_opens_search_from_a_page_and_not_from_the_menu(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    press(core, BS_ACTION_SELECT); /* a Movie page from the Movies grid */
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    press(core, BS_ACTION_SEARCH);
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    CHECK_INT(model(core)->screen_count, 1);
    CHECK_INT(model(core)->rail.current, BS_RAIL_SEARCH);

    press(core, BS_ACTION_LEFT); /* the rail has focus; `/` takes it away */
    press(core, BS_ACTION_SEARCH);
    CHECK(!model(core)->rail.focused);

    press(core, BS_ACTION_LEFT);
    press_n(core, BS_ACTION_UP, 2);
    press(core, BS_ACTION_SELECT); /* Movies */
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    press(core, BS_ACTION_MENU);
    CHECK(model(core)->overlay.active);
    press(core, BS_ACTION_SEARCH);
    CHECK_INT(top_kind(core), BS_SCREEN_menu); /* an open Menu keeps the input */
    test_env_free(env);
}

static void test_the_query_results_and_focus_are_kept_after_visiting_a_title(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "star");
    press_n(core, BS_ACTION_RIGHT, 6);
    press_n(core, BS_ACTION_RIGHT, 2);
    CHECK_STR(focused_line(core), "Star Wars");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(model(core)->info.title, "Star Wars");
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    CHECK_STR(query(core), "star");
    CHECK_STR(focused_line(core), "Star Wars");
    CHECK_INT(results(core)->item_count, 5);

    /* A Series result opens its page the same way. */
    press_n(core, BS_ACTION_LEFT, 2);
    CHECK_STR(focused_line(core), "Star Blazers");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    press(core, BS_ACTION_BACK);
    CHECK_STR(focused_line(core), "Star Blazers");
    test_env_free(env);
}

static void test_the_query_survives_a_visit_to_another_section(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "spider");
    press(core, BS_ACTION_LEFT);
    press_n(core, BS_ACTION_UP, 2);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    press(core, BS_ACTION_SEARCH);
    CHECK_STR(query(core), "spider");
    char *found = titles(core);
    CHECK_STR(found, "Spider-Man");
    free(found);
    test_env_free(env);
}

static void rename_movie(test_env *env, const char *key, const char *title)
{
    char *path = bs_dirs_catalog_db(&env->dirs);
    sqlite3 *db;
    if (sqlite3_open(path, &db) == SQLITE_OK) {
        sqlite3_stmt *st;
        if (sqlite3_prepare_v2(db, "UPDATE movie SET title = ?1, sort_title = lower(?1) WHERE key = ?2", -1, &st,
                               NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, title, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 2, key, -1, SQLITE_TRANSIENT);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
    }
    sqlite3_close(db);
    free(path);
}

static void test_the_index_follows_the_catalog(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "new");
    CHECK_INT(results(core)->item_count, 0);
    rename_movie(env, "tmdb:3", "New Hope");
    uint64_t generation = bs_core_search_index_generation(core);
    bs_core_data_changed(core, BS_CHANGE_TITLES); /* what a sync that changed something does */
    /* The old index is used until the core has rebuilt it at idle. */
    CHECK_INT(results(core)->item_count, 0);
    CHECK_INT(bs_core_next_deadline_ms(core), env->clock.monotonic_ms);
    test_settle(env);
    char *found = titles(core);
    CHECK_STR(found, "New Hope");
    free(found);
    CHECK_STR(model(core)->info.title, "New Hope");
    CHECK_INT(bs_core_search_index_generation(core), generation + 1);
    test_env_free(env);
}

/* Refuses every read of catalog.db's series table: the build fails once
 * it reaches the Series, after the Movies. */
static int refuse_series(void *ctx, int action, const char *table, const char *column, const char *db,
                         const char *trigger)
{
    (void)ctx, (void)column, (void)db, (void)trigger;
    return action == SQLITE_READ && table && strcmp(table, "series") == 0 ? SQLITE_DENY : SQLITE_OK;
}

/* A rebuild that fails partway keeps the old index, doesn't spin, and is
 * tried again after a wait (Codex R2D4, ticket 203). */
static void test_a_rebuild_that_fails_partway_keeps_the_old_index_and_tries_again_later(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    test_settle(env);
    uint64_t built = bs_core_search_index_generation(core);
    rename_movie(env, "tmdb:3", "New Hope");
    sqlite3 *db = bs_core_library_db(core);
    sqlite3_set_authorizer(db, refuse_series, NULL);
    bs_core_data_changed(core, BS_CHANGE_TITLES);
    for (int i = 0; i < 4; i++)
        bs_core_tick(core);
    CHECK(bs_core_next_deadline_ms(core) > env->clock.monotonic_ms); /* no spin on the failure */
    sqlite3_set_authorizer(db, NULL, NULL);
    CHECK_INT(bs_core_search_index_generation(core), built);
    CHECK_SEARCH(core, "blazers", "Star Blazers"); /* the old index, whole */
    CHECK_SEARCH(core, "new", "");
    advance(env, core, BS_SEARCH_INDEX_RETRY_MS);
    test_settle(env);
    CHECK_INT(bs_core_search_index_generation(core), built + 1);
    CHECK_SEARCH(core, "new", "New Hope");
    CHECK_SEARCH(core, "blazers", "Star Blazers");
    test_env_free(env);
}

/* ---- Step 6: lean Title reads and the paged build ------------------------------- */

static void test_the_ascii_fast_path_gives_what_the_reference_gives(void)
{
    unsigned long long state = 88172645463325252ULL;
#define NEXT() (state ^= state << 13, state ^= state >> 7, state ^= state << 17, (unsigned)(state >> 11))
    size_t differing = 0;
    for (int i = 0; i < 20000; i++) {
        char text[48];
        int n = (int)(NEXT() % 47);
        for (int k = 0; k < n; k++) {
            unsigned r = NEXT() % 100;
            text[k] = r < 50   ? (char)('a' + NEXT() % 26)
                      : r < 62 ? (char)('A' + NEXT() % 26)
                      : r < 70 ? (char)('0' + NEXT() % 10)
                      : r < 82 ? ' '
                      : r < 86 ? '&'
                               : (char)(1 + NEXT() % 126);
        }
        text[n] = '\0';
        char *fast = bs_search_normalise(text), *slow = bs_search_normalise_reference(text);
        if (strcmp(fast, slow) != 0)
            differing++;
        free(fast);
        free(slow);
    }
#undef NEXT
    CHECK_INT((int)differing, 0);
}

static void test_letters_the_keyboard_cannot_type_fold_to_ones_it_can(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    rename_movie(env, "tmdb:1", "Følg pengene");               /* Følg pengene */
    rename_movie(env, "tmdb:2", "Łódź");     /* Łódź */
    rename_movie(env, "tmdb:3", "Æon Flux");                   /* Æon Flux */
    rename_movie(env, "tmdb:4", "Þór");               /* Þór */
    bs_core_data_changed(core, BS_CHANGE_TITLES); /* as a sync would: the index is rebuilt at idle */
    test_settle(env);
    press(core, BS_ACTION_SEARCH);
    CHECK_SEARCH(core, "folg", "Følg pengene");
    CHECK_SEARCH(core, "lodz", "Łódź");
    CHECK_SEARCH(core, "aeon", "Æon Flux");
    CHECK_SEARCH(core, "thor", "Þór");
    CHECK_SEARCH(core, "f\xc3\xb8lg", "Følg pengene");
    test_env_free(env);
}

static bool same_hit(const bs_search_hit *x, const bs_search_hit *y)
{
    return strcmp(x->key, y->key) == 0 && strcmp(x->title, y->title) == 0 && x->year == y->year &&
           x->is_series == y->is_series && strcmp(x->poster, y->poster) == 0 && (!x->fanart) == (!y->fanart) &&
           (!x->fanart || strcmp(x->fanart, y->fanart) == 0) && (!x->clearlogo) == (!y->clearlogo);
}

static void test_an_index_built_in_pages_gives_the_same_hits(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    sqlite3 *db = bs_core_library_db(core);
    bs_search_index *whole = bs_search_index_build(db);
    bs_search_builder *builder = bs_search_builder_new();
    int steps = 0;
    while (bs_search_builder_step(builder, db, 2))
        steps++;
    bs_search_index *paged = bs_search_builder_finish(builder);
    CHECK(steps >= 5);
    CHECK_INT((int)bs_search_index_title_count(paged), (int)bs_search_index_title_count(whole));
    CHECK_INT((int)bs_search_index_title_count(whole), 11); /* ten Movies and Star Blazers */
    const char *queries[] = {"star", "s", "wars", "amelie", "kimi", "yamato", "tom and", "chihiro", "zzz", "o"};
    for (size_t q = 0; q < sizeof queries / sizeof queries[0]; q++) {
        bs_search_hits a, b;
        bs_search_index_query(whole, queries[q], &a);
        bs_search_index_query(paged, queries[q], &b);
        CHECK_INT((int)a.count, (int)b.count);
        for (size_t i = 0; i < a.count && i < b.count; i++)
            CHECK(same_hit(&a.items[i], &b.items[i]));
        bs_search_hits_clear(&a);
        bs_search_hits_clear(&b);
    }
    /* An abandoned build and a retained index free cleanly. */
    builder = bs_search_builder_new();
    bs_search_builder_step(builder, db, 3);
    bs_search_builder_free(builder);
    bs_search_index_free(bs_search_index_retain(paged));
    CHECK_INT((int)bs_search_index_title_count(paged), 11);
    bs_search_index_free(paged);
    bs_search_index_free(whole);
    test_env_free(env);
}

static void test_a_titles_page_lists_library_titles_in_key_order_without_gaps(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    sqlite3 *db = bs_core_library_db(core);
    bs_library_titles all;
    CHECK(bs_library_titles_page(db, BS_SUBJECT_MOVIE, true, "", 1000, &all));
    CHECK_INT((int)all.count, 10); /* tmdb:11 has no file */
    for (size_t i = 1; i < all.count; i++)
        CHECK(strcmp(all.items[i - 1].key, all.items[i].key) < 0);
    for (int size = 1; size <= 3; size++) {
        size_t seen = 0;
        char *after = bs_xstrdup("");
        for (;;) {
            bs_library_titles page;
            CHECK(bs_library_titles_page(db, BS_SUBJECT_MOVIE, true, after, size, &page));
            CHECK(page.count <= (size_t)size);
            for (size_t i = 0; i < page.count; i++, seen++)
                CHECK(seen < all.count && strcmp(page.items[i].key, all.items[seen].key) == 0);
            free(after);
            after = page.count ? bs_xstrdup(page.items[page.count - 1].key) : NULL;
            bool last = page.count < (size_t)size;
            bs_library_titles_clear(&page);
            if (last)
                break;
        }
        free(after);
        CHECK_INT((int)seen, 10);
    }
    CHECK_STR(all.items[0].title, "Star Wars");
    CHECK(all.items[0].fanart != NULL);
    bs_library_titles_clear(&all);
    bs_library_titles shows;
    CHECK(bs_library_titles_page(db, BS_SUBJECT_SERIES, true, "", 10, &shows));
    CHECK_INT((int)shows.count, 1); /* Star Empty has no Episode file */
    CHECK_STR(shows.items[0].title, "Star Blazers");
    bs_library_titles_clear(&shows);
    CHECK(bs_library_titles_page(db, BS_SUBJECT_SERIES, false, "", 10, &shows));
    CHECK_INT((int)shows.count, 2);
    bs_library_titles_clear(&shows);
    CHECK(bs_library_titles_az(db, BS_SUBJECT_MOVIE, false, &all));
    CHECK_INT((int)all.count, 11);
    bs_library_titles_clear(&all);
    test_env_free(env);
}

static void test_a_brief_series_is_the_series_without_its_counted_columns(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    sqlite3 *db = bs_core_library_db(core);
    bs_library_series full, brief;
    bs_library_series_details fd, bd;
    CHECK(bs_library_series_get(db, "tvdb:500", &full, &fd));
    CHECK(bs_library_series_brief(db, "tvdb:500", &brief, &bd));
    CHECK_STR(brief.title, full.title);
    CHECK_STR(brief.poster, full.poster);
    CHECK_INT(bd.season_count, 0);
    CHECK(!brief.watched);
    bs_library_series_free(&full);
    bs_library_series_free(&brief);
    bs_library_series_details_clear(&fd);
    bs_library_series_details_clear(&bd);
    CHECK(!bs_library_series_brief(db, "tvdb:600", &brief, &bd)); /* not in the Library */
    test_env_free(env);
}


/* ---- Step 7: the index in the core, built in slices ----------------------------- */

static uint64_t generation(bs_core *core) { return bs_core_search_index_generation(core); }

/* Runs `sql` with the Movie key bound as ?1 through a second connection to
 * catalog.db, as a sync would have written it. */
static void catalog_exec(test_env *env, const char *sql, const char *key)
{
    char *path = bs_dirs_catalog_db(&env->dirs);
    sqlite3 *db;
    if (sqlite3_open(path, &db) == SQLITE_OK) {
        sqlite3_stmt *st;
        if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
    }
    sqlite3_close(db);
    free(path);
}

/* The Movies' file "/m/x.mkv" is on the share, so Play starts. */
static bs_core *start_playable(test_env *env)
{
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/m\"\nto = \"%s\"\n", test_minimal_config, env->share_dir);
    CHECK(test_env_load_config(env, toml)->config != NULL);
    free(toml);
    test_env_write(env, "share/x.mkv", "not really a video", 0644);
    return start(env);
}

static void player(bs_core *core, bs_player_event_kind kind, double number)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = kind, .number = number});
}

/* On a Movie page with Play focused: Play, the file opens and plays. */
static void play_from_the_page(bs_core *core)
{
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    player(core, BS_PLAYER_DURATION, 5400);
    player(core, BS_PLAYER_LOADED, 1080);
    player(core, BS_PLAYER_TIME_POS, 60);
}

/* 250 Movies "Title 0" .. "Title 249": three slices. */
#define MANY 250
static fake_movie many[MANY];
static char many_titles[MANY][16];
static bs_core *start_many(test_env *env)
{
    for (int i = 0; i < MANY; i++) {
        snprintf(many_titles[i], sizeof many_titles[i], "Title %d", i);
        many[i] = (fake_movie)MV(1000 + i, .title = many_titles[i], .year = 2000);
    }
    fake_radarr_serve_movies(&env->http, many, MANY);
    fake_sonarr_serve(&env->http, series, sizeof series / sizeof series[0]);
    int section = test_start_section;
    test_start_section = -1; /* no tick before the test's own */
    bs_core *core = test_env_start(env);
    test_start_section = section;
    return core;
}

static void test_the_index_is_built_at_idle_before_search_is_opened(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    test_settle(env);
    CHECK_INT(generation(core), 1);
    press(core, BS_ACTION_SEARCH);
    type(core, "star");
    CHECK_INT(results(core)->item_count, 5);
    CHECK_INT(generation(core), 1); /* nothing built when Search needed it */
    test_env_free(env);
}

static void test_the_index_is_kept_across_visits_and_watch_state_changes(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_playable(env);
    test_settle(env);
    uint64_t built = generation(core);
    press(core, BS_ACTION_SEARCH);
    type(core, "lone");
    press_n(core, BS_ACTION_RIGHT, 6); /* into the results */
    CHECK_STR(focused_line(core), "Lone Star");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core), "Mark watched");
    press(core, BS_ACTION_SELECT); /* a Watch State change */
    press(core, BS_ACTION_LEFT);
    play_from_the_page(core);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core); /* playback saves its Resume Point */
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    test_settle(env);
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    CHECK_STR(focused_line(core), "Lone Star");
    type(core, "\b\b\b\b");
    type(core, "star");
    CHECK_INT(results(core)->item_count, 5);
    CHECK_INT(generation(core), built);
    test_env_free(env);
}

static void test_a_large_catalog_is_built_a_slice_per_tick(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_many(env);
    CHECK_INT(generation(core), 0);
    bs_core_tick(core); /* the startup sync, then the first 100 Titles */
    CHECK_INT(generation(core), 0);
    CHECK_INT(bs_core_next_deadline_ms(core), env->clock.monotonic_ms); /* tick again at once */
    bs_core_tick(core);
    CHECK_INT(generation(core), 0);
    bs_core_tick(core); /* the last 50 Movies and the Series */
    CHECK_INT(generation(core), 1);
    CHECK(bs_core_next_deadline_ms(core) > env->clock.monotonic_ms); /* idle again */
    press(core, BS_ACTION_SEARCH);
    type(core, "title 24");
    CHECK_INT(results(core)->item_count, 11); /* 24 and 240 to 249 */
    test_env_free(env);
}

static void test_typing_before_the_index_is_ready_finishes_it_at_once(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_many(env);
    bs_core_tick(core); /* one slice of three */
    CHECK_INT(generation(core), 0);
    press(core, BS_ACTION_SEARCH);
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    type(core, "title 24");
    CHECK_INT(results(core)->item_count, 11);
    CHECK_STR(focused_line(core), "A");
    CHECK_INT(generation(core), 1);
    type(core, " ");
    type(core, "s"); /* nothing left to build */
    CHECK_INT(generation(core), 1);
    CHECK(bs_core_next_deadline_ms(core) > env->clock.monotonic_ms);
    test_env_free(env);
}

static void test_the_index_is_not_built_during_playback(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_playable(env);
    test_settle(env);
    uint64_t built = generation(core);
    press(core, BS_ACTION_SEARCH);
    type(core, "lone");
    press_n(core, BS_ACTION_RIGHT, 6);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    play_from_the_page(core);
    bs_core_data_changed(core, BS_CHANGE_TITLES);
    for (int i = 0; i < 3; i++) {
        int64_t due = bs_core_next_deadline_ms(core);
        CHECK(due < 0 || due > env->clock.monotonic_ms); /* the loop is not asked to spin */
        bs_core_tick(core);
    }
    CHECK_INT(generation(core), built);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(bs_core_next_deadline_ms(core), env->clock.monotonic_ms); /* the build is due now */
    test_settle(env);
    CHECK_INT(generation(core), built + 1);
    test_env_free(env);
}

static void test_results_keep_the_selected_title_when_the_index_is_swapped(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "star");
    press_n(core, BS_ACTION_RIGHT, 6);
    press_n(core, BS_ACTION_RIGHT, 2);
    CHECK_STR(focused_line(core), "Star Wars");
    rename_movie(env, "tmdb:8", "Star Alpha"); /* a new hit ahead of it */
    bs_core_data_changed(core, BS_CHANGE_TITLES);
    test_settle(env);
    CHECK_INT(results(core)->item_count, 6);
    CHECK_STR(focused_line(core), "Star Wars");

    /* On the keyboard the information area stays on it too. */
    press(core, BS_ACTION_UP);
    CHECK_STR(focused_line(core), "F"); /* the key it left */
    CHECK_STR(model(core)->info.title, "Star Wars");
    rename_movie(env, "tmdb:7", "Star Beta");
    bs_core_data_changed(core, BS_CHANGE_TITLES);
    test_settle(env);
    CHECK_INT(results(core)->item_count, 7);
    CHECK_STR(model(core)->info.title, "Star Wars");
    test_env_free(env);
}

static void test_a_result_whose_title_left_the_library_does_not_open(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_in_search(env);
    type(core, "lone");
    press_n(core, BS_ACTION_RIGHT, 6);
    CHECK_STR(focused_line(core), "Lone Star");
    catalog_exec(env, "UPDATE movie SET has_file = 0 WHERE key = ?1", "tmdb:3"); /* its file went */
    bs_core_data_changed(core, BS_CHANGE_TITLES);
    CHECK_STR(focused_line(core), "Lone Star"); /* the old index until the swap */
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    test_settle(env);
    CHECK_INT(results(core)->item_count, 0);
    test_env_free(env);
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* Home is the start screen; these tests start on Movies */
    RUN(test_every_query_word_must_start_a_word_of_the_title);
    RUN(test_punctuation_case_and_accents_do_not_matter);
    RUN(test_ampersand_and_and_are_the_same_word);
    RUN(test_a_title_is_found_by_its_original_or_an_alternate_title);
    RUN(test_only_the_main_title_counts_for_starts_with);
    RUN(test_only_titles_with_something_to_play_are_searchable);
    RUN(test_starts_with_comes_first_then_word_matches_each_a_to_z);
    RUN(test_results_are_labelled_movie_or_series_with_the_year);
    RUN(test_the_normal_form_drops_punctuation_inside_words_and_keeps_and);
    RUN(test_search_opens_with_the_hint_and_focus_on_a);
    RUN(test_the_keyboard_moves_in_six_columns_and_never_wraps);
    RUN(test_left_from_the_first_column_reaches_the_rail);
    RUN(test_the_on_screen_keys_type_space_delete_and_clear);
    RUN(test_results_update_as_the_keyboard_types_and_the_top_hit_drives_the_information_area);
    RUN(test_right_from_the_last_column_enters_the_results_and_left_comes_back);
    RUN(test_first_and_last_go_to_the_ends_of_the_results_and_leave_the_keyboard_alone);
    RUN(test_no_matches_says_so_and_focus_stays_on_the_keyboard);
    RUN(test_escape_goes_back_and_never_deletes);
    RUN(test_backspace_deletes_with_the_os_repeat_and_does_nothing_when_empty);
    RUN(test_outside_search_backspace_is_back_and_os_repeats_are_ignored);
    RUN(test_held_arrows_repeat_on_the_keyboard_and_the_results);
    RUN(test_enter_after_typing_goes_to_the_first_result);
    RUN(test_ok_and_enter_after_the_arrows_press_the_focused_key);
    RUN(test_slash_selects_the_query_to_type_over);
    RUN(test_typing_deletes_whole_characters_and_ignores_controls_and_the_search_key);
    RUN(test_wants_text_while_search_has_the_screen_and_no_overlay);
    RUN(test_a_shifted_key_types_over_the_selected_query);
    RUN(test_slash_opens_search_from_a_page_and_not_from_the_menu);
    RUN(test_the_query_results_and_focus_are_kept_after_visiting_a_title);
    RUN(test_the_query_survives_a_visit_to_another_section);
    RUN(test_the_information_area_shows_the_follow_state_tag);
    RUN(test_the_keyboard_section_carries_its_shape);
    RUN(test_the_result_the_information_area_describes_is_selected);
    RUN(test_the_index_follows_the_catalog);
    RUN(test_a_rebuild_that_fails_partway_keeps_the_old_index_and_tries_again_later);
    RUN(test_the_ascii_fast_path_gives_what_the_reference_gives);
    RUN(test_letters_the_keyboard_cannot_type_fold_to_ones_it_can);
    RUN(test_an_index_built_in_pages_gives_the_same_hits);
    RUN(test_a_titles_page_lists_library_titles_in_key_order_without_gaps);
    RUN(test_a_brief_series_is_the_series_without_its_counted_columns);
    RUN(test_the_index_is_built_at_idle_before_search_is_opened);
    RUN(test_the_index_is_kept_across_visits_and_watch_state_changes);
    RUN(test_a_large_catalog_is_built_a_slice_per_tick);
    RUN(test_typing_before_the_index_is_ready_finishes_it_at_once);
    RUN(test_the_index_is_not_built_during_playback);
    RUN(test_results_keep_the_selected_title_when_the_index_is_swapped);
    RUN(test_a_result_whose_title_left_the_library_does_not_open);
    return test_report();
}
