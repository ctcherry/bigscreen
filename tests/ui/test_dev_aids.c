/* The window's dev aids' pure parts (src/ui/dev_aids.c): when they run,
 * and how BIGSCREEN_ACTIONS splits. The window itself (BIGSCREEN_ACTIONS
 * driving it, the screenshot ending it) is checked by hand. */
#include <string.h>

#include "../test.h"
#include "ui/dev_aids.h"

static void test_actions_alone_turn_the_dev_aids_on(void)
{
    CHECK(bs_dev_aids_wanted(NULL, "down,right"));
    CHECK(bs_dev_aids_wanted("", "down"));
    CHECK(bs_dev_aids_wanted("out.png", NULL));
    CHECK(bs_dev_aids_wanted("out.png", "down"));
    CHECK(!bs_dev_aids_wanted(NULL, NULL));
    CHECK(!bs_dev_aids_wanted("", ""));
}

static void test_tokens_split_at_commas_and_spaces(void)
{
    char list[] = " down,, right key:Down ,wait:500";
    char *next = list;
    const char *want[] = {"down", "right", "key:Down", "wait:500"};
    for (size_t i = 0; i < sizeof want / sizeof want[0]; i++) {
        char *tok = bs_dev_next_token(&next);
        CHECK(tok && strcmp(tok, want[i]) == 0);
    }
    CHECK(bs_dev_next_token(&next) == NULL);
    CHECK(bs_dev_next_token(&next) == NULL);
}

static void test_a_list_resumes_after_a_wait(void)
{
    /* The loop stops at the wait and carries on later from the same place. */
    char list[] = "select,wait:3000,hold:right";
    char *next = list;
    CHECK(strcmp(bs_dev_next_token(&next), "select") == 0);
    CHECK(strcmp(bs_dev_next_token(&next), "wait:3000") == 0);
    CHECK(strcmp(bs_dev_next_token(&next), "hold:right") == 0);
    CHECK(bs_dev_next_token(&next) == NULL);
}

/* "repeat" (a soak run): the tokenised list gets its script back and
 * starts again from its first token. */
static void test_a_list_starts_over_at_repeat(void)
{
    const char *script = "select,wait:3000,repeat";
    char list[32];
    strcpy(list, script);
    char *next = list;
    for (int round = 0; round < 3; round++) {
        CHECK(strcmp(bs_dev_next_token(&next), "select") == 0);
        CHECK(strcmp(bs_dev_next_token(&next), "wait:3000") == 0);
        CHECK(strcmp(bs_dev_next_token(&next), BS_DEV_REPEAT) == 0);
        bs_dev_rewind(list, script, &next);
    }
    CHECK(strcmp(list, script) == 0);
}

/* "hide:<ms>" (the soak's not-presenting variant): how long the window
 * stays hidden; anything else is not one. */
static void test_hide_takes_its_milliseconds(void)
{
    CHECK(bs_dev_hide_ms("hide:7000") == 7000);
    CHECK(bs_dev_hide_ms("hide:1.5") == 1.5);
    CHECK(bs_dev_hide_ms("hide:") < 0);
    CHECK(bs_dev_hide_ms("hide:0") < 0);
    CHECK(bs_dev_hide_ms("hide:-5") < 0);
    CHECK(bs_dev_hide_ms("hide:5s") < 0);
    CHECK(bs_dev_hide_ms("hide") < 0);
    CHECK(bs_dev_hide_ms("wait:500") < 0);
}

static void test_an_empty_list_has_no_tokens(void)
{
    char list[] = " , ";
    char *next = list;
    CHECK(bs_dev_next_token(&next) == NULL);
}

static void test_the_shot_delay_applies_with_or_without_actions(void)
{
    /* No delay: the settled frame. */
    CHECK(bs_dev_shot_due(-1, 100, 150, true));
    CHECK(!bs_dev_shot_due(-1, 100, 150, false));
    /* A delay counts from the anchor, settled or not, so a screen that
     * settles at once (the Error page) still waits. */
    CHECK(!bs_dev_shot_due(2000, 100, 300, true));
    CHECK(!bs_dev_shot_due(2000, 100, 2099, true));
    CHECK(bs_dev_shot_due(2000, 100, 2100, false));
}

/* Ticket 63: after a shot the run ends on a settled frame, or a second
 * after the shot when nothing settles. */
static void test_a_run_ends_on_a_settled_frame_after_its_shot(void)
{
    CHECK(bs_dev_end_due(500, 500, true));
    CHECK(!bs_dev_end_due(500, 520, false));
    CHECK(!bs_dev_end_due(500, 500 + BS_DEV_FINISH_MS - 1, false));
    CHECK(bs_dev_end_due(500, 500 + BS_DEV_FINISH_MS, false));
}

int main(void)
{
    RUN(test_actions_alone_turn_the_dev_aids_on);
    RUN(test_tokens_split_at_commas_and_spaces);
    RUN(test_a_list_resumes_after_a_wait);
    RUN(test_a_list_starts_over_at_repeat);
    RUN(test_hide_takes_its_milliseconds);
    RUN(test_an_empty_list_has_no_tokens);
    RUN(test_the_shot_delay_applies_with_or_without_actions);
    RUN(test_a_run_ends_on_a_settled_frame_after_its_shot);
    return test_report();
}
