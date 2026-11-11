/* The Action vocabulary: the spec's 22 plus toggle_fullscreen (Windows
 * ticket 34) and show_help (Windows ticket 36), named as [keys] names
 * them. */
#include "../test.h"
#include "core/action.h"

static void test_there_are_exactly_the_spec_actions(void)
{
    static const char *const spec[] = {
        "up", "down", "left", "right", "select", "back", "menu", "search", "home", "first", "last",
        "page_up", "page_down", "play_pause", "stop", "seek_forward", "seek_back", "fast_forward", "rewind",
        "next_chapter", "prev_chapter", "fast_modifier", "toggle_fullscreen",
        "show_help",
    };
    CHECK_INT(BS_ACTION_COUNT, sizeof spec / sizeof spec[0]);
    for (size_t i = 0; i < sizeof spec / sizeof spec[0]; i++) {
        bs_action a;
        CHECK_AT(bs_action_from_name(spec[i], &a), __FILE__, __LINE__, "unknown action %s", spec[i]);
        CHECK_STR(bs_action_name(a), spec[i]);
    }
}

static void test_unknown_names_are_rejected(void)
{
    bs_action a;
    CHECK(!bs_action_from_name("jump", &a));
    CHECK(!bs_action_from_name("UP", &a));
    CHECK(bs_action_name(BS_ACTION_COUNT) == NULL);
}

static void test_directions(void)
{
    int n = 0;
    for (int a = 0; a < BS_ACTION_COUNT; a++)
        n += bs_action_is_direction((bs_action)a);
    CHECK_INT(n, 4);
    CHECK(bs_action_is_direction(BS_ACTION_LEFT));
    CHECK(!bs_action_is_direction(BS_ACTION_PAGE_DOWN));
}

int main(void)
{
    RUN(test_there_are_exactly_the_spec_actions);
    RUN(test_unknown_names_are_rejected);
    RUN(test_directions);
    return test_report();
}
