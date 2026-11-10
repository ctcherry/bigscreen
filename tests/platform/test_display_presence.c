/* Displays gone and back by name (src/display/presence.c, ticket 18): the
 * Windows backend reads its Displays again on each of SDL's display
 * events and diffs the names into the answer queue. Runs on every OS; the
 * real hotplug (a TV or AVR going away) is on the hardware checklist
 * (W8, W15, W16). */
#include <string.h>

#include "../test.h"
#include "display/presence.h"

/* The queue as "-NAME" (gone) and "+NAME" (back), in order; emptied. */
static const char *changes(bs_display_answers *q)
{
    static char out[512];
    out[0] = '\0';
    bs_display_answer a;
    while (bs_display_answers_take(q, &a)) {
        size_t n = strlen(out);
        snprintf(out + n, sizeof out - n, "%s%s%s", n ? " " : "",
                 a.kind == BS_DISPLAY_ANSWER_GONE   ? "-"
                 : a.kind == BS_DISPLAY_ANSWER_BACK ? "+"
                                                    : "?",
                 a.display);
    }
    return out;
}

#define UPDATE(p, q, ...)                                                                     \
    bs_display_presence_update((p), (const char *const[]){__VA_ARGS__},                        \
                               sizeof((const char *const[]){__VA_ARGS__}) / sizeof(const char *), (q))

static void test_the_first_read_only_remembers(void)
{
    bs_display_presence p = {0};
    bs_display_answers q = {0};
    CHECK_INT((int)UPDATE(&p, NULL, "KYREL-AVR", "DELL U2720Q"), 0);
    CHECK_INT((int)p.count, 2);
    CHECK_STR(changes(&q), "");
    /* The same Displays again: nothing changed. */
    CHECK_INT((int)UPDATE(&p, &q, "DELL U2720Q", "KYREL-AVR"), 0);
    CHECK_STR(changes(&q), "");
}

static void test_a_display_that_went_is_gone_and_back_when_it_returns(void)
{
    bs_display_presence p = {0};
    bs_display_answers q = {0};
    UPDATE(&p, NULL, "KYREL-AVR");
    CHECK_INT((int)bs_display_presence_update(&p, NULL, 0, &q), 1);
    CHECK_STR(changes(&q), "-KYREL-AVR");
    CHECK_INT((int)p.count, 0);
    /* Read again while still gone: nothing new. */
    CHECK_INT((int)bs_display_presence_update(&p, NULL, 0, &q), 0);
    CHECK_INT((int)UPDATE(&p, &q, "KYREL-AVR"), 1);
    CHECK_STR(changes(&q), "+KYREL-AVR");
}

static void test_only_the_one_that_changed_is_reported(void)
{
    bs_display_presence p = {0};
    bs_display_answers q = {0};
    UPDATE(&p, NULL, "KYREL-AVR", "DELL U2720Q");
    UPDATE(&p, &q, "DELL U2720Q");
    CHECK_STR(changes(&q), "-KYREL-AVR");
    UPDATE(&p, &q, "DELL U2720Q", "KYREL-AVR");
    CHECK_STR(changes(&q), "+KYREL-AVR");
}

static void test_a_swap_is_gone_then_back(void)
{
    /* One read saw the TV replaced (or renamed): the old one goes first. */
    bs_display_presence p = {0};
    bs_display_answers q = {0};
    UPDATE(&p, NULL, "KYREL-AVR", "\\\\.\\DISPLAY2");
    CHECK_INT((int)UPDATE(&p, &q, "\\\\.\\DISPLAY2", "LG TV SSCR2"), 2);
    CHECK_STR(changes(&q), "-KYREL-AVR +LG TV SSCR2");
}

static void test_names_compare_exactly(void)
{
    bs_display_presence p = {0};
    bs_display_answers q = {0};
    UPDATE(&p, NULL, "KYREL-AVR");
    UPDATE(&p, &q, "kyrel-avr");
    CHECK_STR(changes(&q), "-KYREL-AVR +kyrel-avr");
}

static void test_two_displays_with_one_name_count_as_one(void)
{
    /* Two identical TVs: the name goes only once neither is there, so one
     * of them going never pauses a film on the other. */
    bs_display_presence p = {0};
    bs_display_answers q = {0};
    UPDATE(&p, NULL, "SAMSUNG", "SAMSUNG");
    CHECK_INT((int)p.count, 1);
    CHECK_INT((int)UPDATE(&p, &q, "SAMSUNG"), 0);
    CHECK_INT((int)bs_display_presence_update(&p, NULL, 0, &q), 1);
    CHECK_STR(changes(&q), "-SAMSUNG");
}

static void test_empty_and_missing_names_are_skipped(void)
{
    bs_display_presence p = {0};
    bs_display_answers q = {0};
    UPDATE(&p, NULL, "", NULL, "KYREL-AVR");
    CHECK_INT((int)p.count, 1);
    UPDATE(&p, &q, "KYREL-AVR", "");
    CHECK_STR(changes(&q), "");
}

static void test_a_long_name_matches_its_queued_form(void)
{
    /* A name past BS_DISPLAY_NAME_MAX is cut as the answer's is, so the
     * adapter's match by name still holds. */
    char longname[BS_DISPLAY_NAME_MAX + 20];
    memset(longname, 'A', sizeof longname - 1);
    longname[sizeof longname - 1] = '\0';
    bs_display_presence p = {0};
    bs_display_answers q = {0};
    UPDATE(&p, NULL, longname);
    CHECK_INT((int)UPDATE(&p, &q, longname), 0);
    bs_display_presence_update(&p, NULL, 0, &q);
    bs_display_answer a;
    CHECK(bs_display_answers_take(&q, &a));
    CHECK_INT((int)strlen(a.display), BS_DISPLAY_NAME_MAX - 1);
    CHECK(strncmp(a.display, longname, BS_DISPLAY_NAME_MAX - 1) == 0);
}

static void test_past_the_cap_names_are_left_out(void)
{
    const char *names[BS_DISPLAY_PRESENCE_MAX + 2];
    char buf[BS_DISPLAY_PRESENCE_MAX + 2][8];
    for (int i = 0; i < BS_DISPLAY_PRESENCE_MAX + 2; i++) {
        snprintf(buf[i], sizeof buf[i], "D%d", i);
        names[i] = buf[i];
    }
    bs_display_presence p = {0};
    bs_display_answers q = {0};
    bs_display_presence_update(&p, names, BS_DISPLAY_PRESENCE_MAX + 2, NULL);
    CHECK_INT((int)p.count, BS_DISPLAY_PRESENCE_MAX);
    CHECK_INT((int)bs_display_presence_update(&p, names, BS_DISPLAY_PRESENCE_MAX + 2, &q), 0);
}

static void test_results_and_changes_share_the_queue_in_order(void)
{
    /* A switch's answer, then a blip: the drain sees them in that order. */
    bs_display_presence p = {0};
    bs_display_answers q = {0};
    UPDATE(&p, NULL, "KYREL-AVR");
    bs_display_answers_push(&q, &(bs_display_answer){.id = 7, .applied = true});
    bs_display_presence_update(&p, NULL, 0, &q);
    UPDATE(&p, &q, "KYREL-AVR");
    bs_display_answer a;
    CHECK(bs_display_answers_take(&q, &a));
    CHECK_INT(a.kind == BS_DISPLAY_ANSWER_RESULT && a.id == 7, 1);
    CHECK_STR(changes(&q), "-KYREL-AVR +KYREL-AVR");
}

int main(void)
{
    RUN(test_the_first_read_only_remembers);
    RUN(test_a_display_that_went_is_gone_and_back_when_it_returns);
    RUN(test_only_the_one_that_changed_is_reported);
    RUN(test_a_swap_is_gone_then_back);
    RUN(test_names_compare_exactly);
    RUN(test_two_displays_with_one_name_count_as_one);
    RUN(test_empty_and_missing_names_are_skipped);
    RUN(test_a_long_name_matches_its_queued_form);
    RUN(test_past_the_cap_names_are_left_out);
    RUN(test_results_and_changes_share_the_queue_in_order);
    return test_report();
}
