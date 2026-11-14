/*
 * The keys overlay (Windows ticket 36): ? or F1 opens it over any screen,
 * Esc, ?, F1 (or Back) close it, and 30 s with no input does, on the fake
 * Clock. While it is open the screen beneath gets nothing, not even the
 * release of the key that closed it. Its rows come from the Input Mapper,
 * so a [keys] remap shows. The first half checks the content (help.c);
 * the second drives the core with raw keys, as the loop does.
 */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/build_info.h"
#include "core/help.h"
#include "core/input_mapper.h"
#include "core/tunables.h"
#include "harness.h"

/* ---- Content ------------------------------------------------------------------- */

/* A row's keys joined with " ", or NULL when there's no such row. */
static char *row_keys(const bs_model_help *h, bs_help_group g, const char *label)
{
    const bs_model_help_section *sec = &h->groups[g];
    for (size_t i = 0; i < sec->row_count; i++) {
        if (strcmp(sec->rows[i].label, label) != 0)
            continue;
        char *s = bs_xstrdup("");
        for (size_t k = 0; k < sec->rows[i].key_count; k++) {
            char *next = bs_xasprintf("%s%s%s", s, k ? " " : "", sec->rows[i].keys[k]);
            free(s);
            s = next;
        }
        if (sec->rows[i].more) {
            char *next = bs_xasprintf("%s +%zu", s, sec->rows[i].more);
            free(s);
            s = next;
        }
        return s;
    }
    return NULL;
}

#define CHECK_ROW(h, g, label, expected)                                                   \
    do {                                                                                   \
        char *got_ = row_keys((h), (g), (label));                                          \
        CHECK_STR(got_ ? got_ : "(no row)", (expected));                                   \
        free(got_);                                                                        \
    } while (0)

static bs_input_mapper *mapper_for(test_env *env, const char *keys_section)
{
    char *toml = bs_xasprintf("%s%s", test_minimal_config, keys_section ? keys_section : "");
    const bs_config_result *cr = test_env_load_config(env, toml);
    free(toml);
    return bs_input_mapper_new(cr->config, NULL, NULL);
}

static void test_key_labels_are_human(void)
{
    static const struct {
        const char *name, *label;
    } t[] = {
        {"Return", "Enter"},       {"Keypad Enter", "Enter"},     {"Escape", "Esc"},
        {"PageUp", "Page Up"},     {"page_up", "Page Up"},        {"Left Shift", "Shift"},
        {"Up", "\xe2\x86\x91"},    {"Right", "\xe2\x86\x92"},     {"Application", "Menu key"},
        {"F1", "F1"},              {"?", "?"},                    {"/", "/"},
        {"M", "M"},                {"AC Back", "Remote Back"},    {"scancode:358", "Remote Info"},
        {"scancode:99", "Remote key 99"}, {"MediaPlayPause", "Play/Pause"},
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        char *got = bs_help_key_label(t[i].name);
        CHECK_STR(got, t[i].label);
        free(got);
    }
    CHECK(bs_help_key_is_remote("AC Home"));
    CHECK(bs_help_key_is_remote("scancode:352"));
    CHECK(bs_help_key_is_remote("Menu"));
    CHECK(!bs_help_key_is_remote("Application"));
    CHECK(!bs_help_key_is_remote("MediaStop"));
    CHECK(!bs_help_key_is_remote("F1"));
}

static void test_the_default_list(void)
{
    test_env *env = test_env_new();
    bs_input_mapper *m = mapper_for(env, NULL);
    bs_model_help h = {0};
    bs_help_build(m, BS_HELP_IN_BROWSE, &h);
    CHECK(h.active);
    CHECK_STR(h.title, "Keyboard shortcuts");
    CHECK(h.groups[BS_HELP_NAVIGATION].current);
    CHECK(!h.groups[BS_HELP_PLAYBACK].current);
    CHECK_ROW(&h, BS_HELP_NAVIGATION, "Move", "\xe2\x86\x91 \xe2\x86\x93 \xe2\x86\x90 \xe2\x86\x92");
    CHECK_ROW(&h, BS_HELP_NAVIGATION, "Select", "Enter Space"); /* Keypad Enter is Enter; the remote's aren't listed */
    CHECK_ROW(&h, BS_HELP_NAVIGATION, "Back", "Esc Backspace");
    CHECK_ROW(&h, BS_HELP_NAVIGATION, "Search", "/");
    CHECK_ROW(&h, BS_HELP_NAVIGATION, "Home", "Remote Home"); /* no keyboard key: the remote's */
    CHECK_ROW(&h, BS_HELP_NAVIGATION, "First / last", "Home End");
    CHECK_ROW(&h, BS_HELP_NAVIGATION, "Page up / down", "Page Up Page Down");
    CHECK_ROW(&h, BS_HELP_PLAYBACK, "Play / pause", "Enter Space Play/Pause Play Pause");
    CHECK_ROW(&h, BS_HELP_PLAYBACK, "Back / forward 10 s", "\xe2\x86\x90 \xe2\x86\x92");
    CHECK_ROW(&h, BS_HELP_PLAYBACK, "Back / forward 60 s", "Page Up Page Down Rewind Fast Forward");
    CHECK_ROW(&h, BS_HELP_PLAYBACK, "Hold for 60 s steps", "Shift");
    CHECK_ROW(&h, BS_HELP_PLAYBACK, "Stop (asks first)", "Esc Backspace Stop");
    CHECK_ROW(&h, BS_HELP_APP, "Fullscreen or window", "F");
    CHECK_ROW(&h, BS_HELP_APP, "These shortcuts", "? F1");
    CHECK(h.note == NULL);
    CHECK_STR(h.footer, "Esc, ? or F1 closes this. It also closes by itself after 30 seconds.");

    bs_help_build(m, BS_HELP_IN_PLAYBACK, &h);
    CHECK(h.groups[BS_HELP_PLAYBACK].current);
    CHECK(!h.groups[BS_HELP_NAVIGATION].current);
    bs_help_build(m, BS_HELP_IN_TEXT, &h);
    CHECK_STR(h.note, "In Search, letters, digits and symbols type, and Enter goes to the results. "
                      "F1 opens this list.");
    bs_model_help_free(&h);
    CHECK(!h.active);
    bs_input_mapper_free(m);
    test_env_free(env);
}

static void test_remapped_keys_show(void)
{
    test_env *env = test_env_new();
    bs_input_mapper *m =
        mapper_for(env, "[keys]\nshow_help = [\"F2\"]\nback = [\"q\", \"esc\"]\nhome = [\"F9\", \"AC Home\"]\n"
                        "up = [\"w\", \"Up\"]\n");
    bs_model_help h = {0};
    bs_help_build(m, BS_HELP_IN_TEXT, &h);
    CHECK_ROW(&h, BS_HELP_APP, "These shortcuts", "F2");
    CHECK_ROW(&h, BS_HELP_NAVIGATION, "Back", "q Esc");
    CHECK_ROW(&h, BS_HELP_NAVIGATION, "Home", "F9");
    CHECK_ROW(&h, BS_HELP_NAVIGATION, "Move", "w \xe2\x86\x91 \xe2\x86\x93 \xe2\x86\x90 \xe2\x86\x92");
    CHECK_STR(h.footer, "q or F2 closes this. It also closes by itself after 30 seconds.");
    CHECK_STR(h.note, "In Search, letters, digits and symbols type, and Enter goes to the results. "
                      "F2 opens this list.");
    bs_model_help_free(&h);
    bs_input_mapper_free(m);
    test_env_free(env);
}

/* The build line (ticket 164): the help model carries exactly the line
 * `bigscreen --version` prints, from the same function (core/build_info.h;
 * test_cli_logging compares it with the real --version output), in every
 * context, and the overlay's layout test (tests/ui/test_ui_math.c) assumes
 * today's row counts: 8 navigation, 7 playback, 2 app. */
static void test_it_carries_the_build_line(void)
{
    test_env *env = test_env_new();
    bs_input_mapper *m = mapper_for(env, NULL);
    bs_model_help h = {0};
    const bs_help_context contexts[] = {BS_HELP_IN_BROWSE, BS_HELP_IN_TEXT, BS_HELP_IN_PLAYBACK,
                                        BS_HELP_IN_ERROR_PAGE};
    for (size_t i = 0; i < sizeof contexts / sizeof contexts[0]; i++) {
        bs_help_build(m, contexts[i], &h);
        CHECK(h.version != NULL);
        CHECK_STR(h.version ? h.version : "(none)", bs_build_line());
    }
    CHECK(strncmp(bs_build_line(), "bigscreen ", 10) == 0);
    CHECK_CONTAINS(bs_build_line(), " (commit ");
    CHECK_CONTAINS(bs_build_line(), ", built ");
    CHECK_INT(h.groups[BS_HELP_NAVIGATION].row_count, 8);
    CHECK_INT(h.groups[BS_HELP_PLAYBACK].row_count, 7);
    CHECK_INT(h.groups[BS_HELP_APP].row_count, 2);
    bs_model_help_free(&h);
    CHECK(h.version == NULL);
    bs_input_mapper_free(m);
    test_env_free(env);
}

/* ---- Through the core ------------------------------------------------------------ */

static bs_core *start_with_movies(test_env *env, const char *keys_section)
{
    char *toml = bs_xasprintf("%s%s", test_minimal_config, keys_section ? keys_section : "");
    test_env_load_config(env, toml);
    free(toml);
    fake_movie movies[] = {
        {.tmdb = 1001, .title = "Alpha", .year = 2000, .file = "/m/a.mkv", .date_added = "2026-01-01T00:00:00Z"},
        {.tmdb = 1002, .title = "Bravo", .year = 2001, .file = "/m/b.mkv", .date_added = "2026-01-02T00:00:00Z"},
        {.tmdb = 1003, .title = "Charlie", .year = 2002, .file = "/m/c.mkv", .date_added = "2026-01-03T00:00:00Z"},
    };
    fake_radarr_serve_movies(&env->http, movies, 3);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

static void key(bs_core *core, const char *name, const char *typed, int code, bool down)
{
    bs_core_on_key(core, &(bs_raw_key){name, code, down, typed, false});
}

static void tap(bs_core *core, const char *name, const char *typed, int code)
{
    key(core, name, typed, code, true);
    key(core, name, typed, code, false);
}

/* The keys as the tests press them: name, what Shift makes of it, code. */
typedef struct k {
    const char *name, *typed;
    int code;
} k;
static const k F1 = {"F1", NULL, 59};
static const k QUESTION = {"/", "?", 53}; /* Shift+/ on a US keyboard */
static const k ESC = {"Escape", NULL, 1};
static const k BACKSPACE = {"Backspace", NULL, 14};
static const k SLASH = {"/", NULL, 53};
static const k DOWN = {"Down", NULL, 108};
static const k RIGHT = {"Right", NULL, 106};
static const k LEFT = {"Left", NULL, 105};
static const k ENTER = {"Return", NULL, 28};

static void press(bs_core *core, k key_) { tap(core, key_.name, key_.typed, key_.code); }

static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
static bool shown(bs_core *core) { return model(core)->help.active; }
static bs_screen_kind top(bs_core *core) { return bs_model_top(model(core))->kind; }

static void advance(test_env *env, bs_core *core, int64_t ms)
{
    for (int64_t t = 0; t < ms; t += 10) {
        fake_clock_advance(&env->clock, 10);
        int64_t dl = bs_core_next_deadline_ms(core);
        if (dl >= 0 && env->clock.monotonic_ms >= dl)
            bs_core_tick(core);
    }
}

static void test_it_opens_by_each_key_and_closes_by_each_key(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, NULL);
    press(core, ENTER); /* the first Movie's page */
    CHECK_INT(top(core), BS_SCREEN_movie_page);
    press(core, F1); /* the Screen Model's keys overlay carries the build line (ticket 164) */
    CHECK_STR(model(core)->help.version ? model(core)->help.version : "(none)", bs_build_line());
    press(core, ESC);
    const k openers[] = {F1, QUESTION};
    const k closers[] = {ESC, F1, QUESTION, BACKSPACE};
    for (size_t o = 0; o < 2; o++) {
        for (size_t c = 0; c < 4; c++) {
            press(core, openers[o]);
            CHECK_AT(shown(core), __FILE__, __LINE__, "opener %zu", o);
            CHECK_INT(top(core), BS_SCREEN_movie_page); /* drawn over it; nothing pushed */
            press(core, closers[c]);
            CHECK_AT(!shown(core), __FILE__, __LINE__, "opener %zu closer %zu", o, c);
            CHECK_INT(top(core), BS_SCREEN_movie_page); /* Back closed it and went nowhere */
        }
    }
    test_env_free(env);
}

static void test_the_screen_beneath_gets_nothing_while_it_is_open(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, NULL);
    CHECK_INT(top(core), BS_SCREEN_movies_grid);
    int focus = model(core)->focus.item;
    press(core, F1);
    press(core, RIGHT);
    press(core, DOWN);
    press(core, ENTER);
    press(core, SLASH);
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_WHEEL, .target = {false, 0, 1}, .wheel_y = -1});
    CHECK(shown(core));
    CHECK_INT(top(core), BS_SCREEN_movies_grid);
    press(core, ESC);
    CHECK(!shown(core));
    CHECK_INT(top(core), BS_SCREEN_movies_grid);
    CHECK_INT(model(core)->focus.item, focus);
    CHECK(!model(core)->rail.focused);
    /* A click closes it, and doesn't open what's under the pointer. */
    press(core, F1);
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_CLICK, .target = {false, 0, 1}});
    CHECK(!shown(core));
    CHECK_INT(top(core), BS_SCREEN_movies_grid);
    test_env_free(env);
}

/* Over the open rail: Esc would ask "Exit bigscreen?" there; closing the
 * overlay must not. */
static void test_over_the_rail_back_only_closes_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, NULL);
    press(core, LEFT);
    CHECK(model(core)->rail.focused);
    int cursor = model(core)->rail.focus_entry;
    press(core, QUESTION);
    CHECK(shown(core));
    CHECK(model(core)->rail.focused); /* drawn over it, still open beneath */
    press(core, DOWN);
    key(core, "Escape", NULL, 1, true);
    CHECK(!shown(core));
    key(core, "Escape", NULL, 1, false);
    CHECK_INT(top(core), BS_SCREEN_movies_grid);
    CHECK(model(core)->rail.focused);
    CHECK_INT(model(core)->rail.focus_entry, cursor);
    test_env_free(env);
}

static void test_it_closes_after_30_s_without_input_on_the_clock(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, NULL);
    press(core, F1);
    CHECK(shown(core));
    int64_t due = env->clock.monotonic_ms + BS_HELP_TIMEOUT_MS;
    CHECK(bs_core_next_deadline_ms(core) >= 0 && bs_core_next_deadline_ms(core) <= due);
    advance(env, core, BS_HELP_TIMEOUT_MS - 1000);
    CHECK(shown(core));
    press(core, DOWN); /* input: another 30 s */
    advance(env, core, BS_HELP_TIMEOUT_MS - 100);
    CHECK(shown(core));
    advance(env, core, 200);
    CHECK(!shown(core));
    CHECK_INT(top(core), BS_SCREEN_movies_grid);
    test_env_free(env);
}

static const char *query(bs_core *core)
{
    const bs_model_section *row = bs_model_find_section(model(core), BS_SECTION_ROW);
    return row && row->item_count ? row->items[0].lines[0] : NULL;
}

/* In Search ? types (the loop sends it as text) and F1 opens the overlay;
 * while it is open nothing types, ? closes it, and typing comes back. */
static void test_in_search_question_mark_types_and_f1_opens(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, NULL);
    press(core, SLASH);
    CHECK_INT(top(core), BS_SCREEN_search);
    CHECK(model(core)->wants_text);
    press(core, QUESTION);
    bs_core_on_text(core, "?");
    CHECK(!shown(core));
    CHECK_INT(top(core), BS_SCREEN_search);
    CHECK_STR(query(core), "?");
    press(core, F1);
    CHECK(shown(core));
    CHECK(!model(core)->wants_text); /* the loop turns text input off */
    CHECK(model(core)->help.note != NULL);
    bs_core_on_text(core, "x");
    press(core, QUESTION);
    CHECK(!shown(core));
    CHECK(model(core)->wants_text);
    CHECK_STR(query(core), "?");
    CHECK_INT(top(core), BS_SCREEN_search);
    test_env_free(env);
}

static void test_a_remapped_key_opens_it_and_shows_in_the_list(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, "[keys]\nshow_help = [\"F2\"]\n");
    press(core, F1);
    CHECK(!shown(core));
    tap(core, "F2", NULL, 60);
    CHECK(shown(core));
    const bs_model_help_section *app = &model(core)->help.groups[BS_HELP_APP];
    CHECK_STR(app->rows[1].label, "These shortcuts");
    CHECK_INT(app->rows[1].key_count, 1);
    CHECK_STR(app->rows[1].keys[0], "F2");
    tap(core, "F2", NULL, 60);
    CHECK(!shown(core));
    test_env_free(env);
}

static void test_it_opens_on_the_error_page(void)
{
    test_env *env = test_env_new();
    char *toml = bs_xasprintf("%s[keys]\nselect = []\n", test_minimal_config);
    test_env_write(env, "config/bigscreen/config.toml", toml, 0600);
    free(toml);
    bs_core *core = test_env_launch(env);
    CHECK_INT(top(core), BS_SCREEN_error_page);
    press(core, F1);
    CHECK(shown(core));
    CHECK(model(core)->help.note != NULL);
    press(core, ENTER); /* would be Try again beneath */
    CHECK(!model(core)->retry_requested);
    press(core, ESC);
    CHECK(!shown(core));
    CHECK_INT(top(core), BS_SCREEN_error_page);
    test_env_free(env);
}

static void test_the_pad_view_held_opens_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, NULL);
    bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_BUTTON, .pad = 0, .control = BS_PAD_VIEW, .down = true});
    advance(env, core, BS_LONG_PRESS_MS + 20);
    bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_BUTTON, .pad = 0, .control = BS_PAD_VIEW, .down = false});
    CHECK(shown(core));
    CHECK_INT(top(core), BS_SCREEN_movies_grid);
    /* RT (a letter in the grid) is taken; B closes it and stays put */
    bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_AXIS, .pad = 0, .control = BS_PAD_RT, .value = 32767});
    bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_AXIS, .pad = 0, .control = BS_PAD_RT, .value = 0});
    CHECK_INT(model(core)->focus.item, 0);
    bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_BUTTON, .pad = 0, .control = BS_PAD_B, .down = true});
    bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_BUTTON, .pad = 0, .control = BS_PAD_B, .down = false});
    CHECK(!shown(core));
    CHECK_INT(top(core), BS_SCREEN_movies_grid);
    /* a tap of View still searches */
    bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_BUTTON, .pad = 0, .control = BS_PAD_VIEW, .down = true});
    bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_BUTTON, .pad = 0, .control = BS_PAD_VIEW, .down = false});
    CHECK_INT(top(core), BS_SCREEN_search);
    test_env_free(env);
}

/* ---- Coverage pass (2026-11-12): more screens beneath, and no timer while closed -- */

/* Over the Menu (an overlay screen): Esc closes the keys overlay only, and
 * the Menu is still up beneath with its focus; Esc again closes the Menu. */
static void test_over_the_menu_back_closes_only_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, NULL);
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_MENU});
    CHECK_INT(top(core), BS_SCREEN_menu);
    bs_focus menu_focus = model(core)->overlay.focus;
    press(core, F1);
    CHECK(shown(core));
    CHECK_INT(top(core), BS_SCREEN_menu);
    press(core, DOWN);
    press(core, ENTER); /* would choose a Menu entry beneath */
    CHECK_INT(top(core), BS_SCREEN_menu);
    press(core, ESC);
    CHECK(!shown(core));
    CHECK_INT(top(core), BS_SCREEN_menu);
    CHECK_INT(model(core)->overlay.focus.section, menu_focus.section);
    CHECK_INT(model(core)->overlay.focus.item, menu_focus.item);
    press(core, ESC);
    CHECK_INT(top(core), BS_SCREEN_movies_grid);
    test_env_free(env);
}

/* On Home and on a Series page, with ? and F1. */
static void test_it_opens_on_home_and_a_series_page(void)
{
    int saved = test_start_section;
    test_start_section = BS_RAIL_HOME;
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, NULL);
    CHECK_INT(top(core), BS_SCREEN_home);
    /* Three unwatched Movies leave Home empty: the rail holds focus (CS-5) */
    CHECK(model(core)->rail.focused);
    press(core, QUESTION);
    CHECK(shown(core));
    CHECK_INT(top(core), BS_SCREEN_home);
    press(core, ENTER); /* would select on the rail beneath */
    press(core, QUESTION);
    CHECK(!shown(core));
    CHECK_INT(top(core), BS_SCREEN_home);
    CHECK(model(core)->rail.focused);
    test_env_free(env);
    test_start_section = saved;

    env = test_env_new();
    test_env_load_config(env, test_minimal_config);
    static const fake_episode eps[] = {{1, 1, 9101, "One", "2025-01-01T02:00:00Z", 91, NULL, 45}};
    fake_series series[] = {{.id = 1, .tvdb = 900, .title = "Show", .year = 2025, .episodes = eps, .episode_count = 1}};
    fake_sonarr_serve(&env->http, series, 1);
    core = test_env_start(env);
    bs_core_tick(core);
    test_open_section(core, BS_RAIL_SERIES);
    press(core, ENTER);
    CHECK_INT(top(core), BS_SCREEN_series_page);
    press(core, F1);
    CHECK(shown(core));
    press(core, BACKSPACE);
    CHECK(!shown(core));
    CHECK_INT(top(core), BS_SCREEN_series_page); /* Back closed it, not the page */
    test_env_free(env);
}

/* Nothing is scheduled for it while it is closed: the core's next deadline
 * is the same before it opens and after it closes (by a key or by its
 * timeout), and while open it is at most the 30 s timeout away. */
static void test_nothing_is_scheduled_while_it_is_closed(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, NULL);
    int64_t before = bs_core_next_deadline_ms(core);
    press(core, F1);
    CHECK(shown(core));
    int64_t open = bs_core_next_deadline_ms(core);
    CHECK(open >= 0 && open <= env->clock.monotonic_ms + BS_HELP_TIMEOUT_MS);
    press(core, ESC);
    CHECK(!shown(core));
    CHECK_INT(bs_core_next_deadline_ms(core), before);
    /* Closed by its timeout: the same. */
    press(core, F1);
    advance(env, core, BS_HELP_TIMEOUT_MS + 100);
    CHECK(!shown(core));
    CHECK_INT(bs_core_next_deadline_ms(core), before);
    test_env_free(env);
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES;
    RUN(test_key_labels_are_human);
    RUN(test_the_default_list);
    RUN(test_remapped_keys_show);
    RUN(test_it_carries_the_build_line);
    RUN(test_it_opens_by_each_key_and_closes_by_each_key);
    RUN(test_the_screen_beneath_gets_nothing_while_it_is_open);
    RUN(test_over_the_rail_back_only_closes_it);
    RUN(test_it_closes_after_30_s_without_input_on_the_clock);
    RUN(test_in_search_question_mark_types_and_f1_opens);
    RUN(test_a_remapped_key_opens_it_and_shows_in_the_list);
    RUN(test_it_opens_on_the_error_page);
    RUN(test_the_pad_view_held_opens_it);
    RUN(test_over_the_menu_back_closes_only_it);
    RUN(test_it_opens_on_home_and_a_series_page);
    RUN(test_nothing_is_scheduled_while_it_is_closed);
    return test_report();
}
