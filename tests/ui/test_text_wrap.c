/* Line breaking (src/ui/text_wrap.c) with a made-up font: every byte is
 * 10 units wide, so a width of 100 holds 10 bytes, and "…" is 10. */
#include "../test.h"
#include "ui/text_wrap.h"

#include <string.h>

static int measured; /* calls, to show wrapping measures, never shapes */

static float measure(void *ctx, int start, int end)
{
    (void)ctx;
    measured++;
    return 10.0f * (float)(end - start);
}

static int wrap(const char *s, float width, int max_lines, bs_wrap_line *out)
{
    return bs_text_wrap(s, (int)strlen(s), width, max_lines, measure, NULL, 10, out);
}

static void check_line(const char *s, const bs_wrap_line *l, const char *text, bool ellipsis)
{
    CHECK_INT(l->len, strlen(text));
    CHECK(strncmp(s + l->start, text, (size_t)l->len) == 0);
    CHECK(l->ellipsis == ellipsis);
}

static void test_short_text_is_one_line(void)
{
    bs_wrap_line l[BS_WRAP_MAX_LINES];
    const char *s = "Alien";
    CHECK_INT(wrap(s, 100, 3, l), 1);
    check_line(s, &l[0], "Alien", false);
}

static void test_greedy_breaks_at_spaces(void)
{
    bs_wrap_line l[BS_WRAP_MAX_LINES];
    const char *s = "The Lord of the Rings";
    CHECK_INT(wrap(s, 100, 4, l), 3);
    check_line(s, &l[0], "The Lord", false);
    check_line(s, &l[1], "of the", false); /* the space after "Lord" is skipped */
    check_line(s, &l[2], "Rings", false);
}

static void test_the_last_line_ends_in_an_ellipsis_when_more_is_left(void)
{
    bs_wrap_line l[BS_WRAP_MAX_LINES];
    const char *s = "The Lord of the Rings";
    CHECK_INT(wrap(s, 100, 2, l), 2);
    check_line(s, &l[0], "The Lord", false);
    /* "of the Rings" cut by code points until it and "…" fit in 100. */
    check_line(s, &l[1], "of the Ri", true);
}

static void test_a_word_wider_than_the_line_is_cut(void)
{
    bs_wrap_line l[BS_WRAP_MAX_LINES];
    const char *s = "Supercalifragilistic is long";
    CHECK_INT(wrap(s, 100, 3, l), 1);
    check_line(s, &l[0], "Supercali", true);
}

static void test_utf8_is_cut_between_code_points(void)
{
    bs_wrap_line l[BS_WRAP_MAX_LINES];
    const char *s = "\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9"; /* six e-acute, 12 bytes */
    CHECK_INT(wrap(s, 100, 1, l), 1);
    CHECK(l[0].ellipsis);
    CHECK_INT(l[0].len % 2, 0);
    CHECK(l[0].len * 10 + 10 <= 100);
}

static void test_spaces_only_and_empty(void)
{
    bs_wrap_line l[BS_WRAP_MAX_LINES];
    CHECK_INT(wrap("", 100, 2, l), 0);
    CHECK_INT(wrap("    ", 100, 2, l), 0);
}

static void test_trailing_spaces_are_not_drawn_before_the_ellipsis(void)
{
    bs_wrap_line l[BS_WRAP_MAX_LINES];
    const char *s = "abcdefgh ijklmnop";
    CHECK_INT(wrap(s, 100, 1, l), 1);
    check_line(s, &l[0], "abcdefgh", true); /* "abcdefgh " less its space, then "…" */
}

static void test_line_count_is_capped(void)
{
    bs_wrap_line l[BS_WRAP_MAX_LINES];
    const char *s = "a b c d e f g h i j k l";
    CHECK_INT(wrap(s, 10, 50, l), BS_WRAP_MAX_LINES);
}

static void test_measures_are_linear_in_the_words(void)
{
    /* One measure per word tried, plus one per code point cut: no prefix
     * shaping (O8). */
    bs_wrap_line l[BS_WRAP_MAX_LINES];
    measured = 0;
    CHECK_INT(wrap("one two three four five six seven", 1000, 1, l), 1);
    CHECK_INT(measured, 7);
}

/* Catalog text has line feeds, carriage returns and tabs (UR-1): words
 * break at them as at spaces, and none starts or ends a line. */
static void test_line_feeds_returns_and_tabs_break_like_spaces(void)
{
    bs_wrap_line l[BS_WRAP_MAX_LINES];
    const char *s = "The Lord\nof the\r\nRings";
    CHECK_INT(wrap(s, 100, 4, l), 3);
    check_line(s, &l[0], "The Lord", false);
    check_line(s, &l[1], "of the", false);
    check_line(s, &l[2], "Rings", false);
    s = "Alien\tRomulus";
    CHECK_INT(wrap(s, 100, 2, l), 2);
    check_line(s, &l[0], "Alien", false);
    check_line(s, &l[1], "Romulus", false);
    /* Leading ones are skipped; trailing ones are not drawn before "…". */
    s = "\n\r\tAlien";
    CHECK_INT(wrap(s, 100, 1, l), 1);
    check_line(s, &l[0], "Alien", false);
    s = "Alien\n\nRomulus";
    CHECK_INT(wrap(s, 70, 1, l), 1);
    check_line(s, &l[0], "Alien", true);
}

/* Search's query field (Codex UG05) with its numbers: the text from 26 in,
 * an interior 454 wide (506 less 26 each side), the caret 4 after the text
 * and 4 wide, the selection 6 beyond the text. */
#define FIELD_LEFT 126.0f
#define FIELD_INNER 454.0f

static bs_field_line fit(float text_w) { return bs_field_line_fit(FIELD_LEFT, FIELD_INNER, text_w, 4, 4, 6); }

static void test_a_short_query_sits_at_the_left(void)
{
    bs_field_line f = fit(200);
    CHECK(f.text_x == FIELD_LEFT);
    CHECK(f.caret_x == FIELD_LEFT + 204);
    CHECK(f.sel_x == FIELD_LEFT - 6);
    CHECK(f.sel_w == 212);
    /* Exactly full: the caret's right edge on the interior's. */
    f = fit(FIELD_INNER - 8);
    CHECK(f.text_x == FIELD_LEFT);
    CHECK(f.caret_x + 4 == FIELD_LEFT + FIELD_INNER);
}

static void test_a_query_wider_than_the_field_slides_left_to_keep_the_caret(void)
{
    /* About 20 characters at Medium 42 already overflow; 80 W's is ~3000. */
    float widths[] = {600, 3000};
    for (int i = 0; i < 2; i++) {
        bs_field_line f = fit(widths[i]);
        CHECK(f.caret_x + 4 == FIELD_LEFT + FIELD_INNER); /* the caret ends at the interior's edge */
        CHECK(f.caret_x >= FIELD_LEFT);
        CHECK(f.text_x + widths[i] + 4 == f.caret_x); /* the text's end stays beside the caret */
        CHECK(f.text_x < FIELD_LEFT);
    }
}

static void test_a_selected_query_wider_than_the_field_is_tinted_inside_it(void)
{
    float widths[] = {600, 3000};
    for (int i = 0; i < 2; i++) {
        bs_field_line f = fit(widths[i]);
        CHECK(f.sel_x == FIELD_LEFT - 6); /* cut at the field's left, not 2500 off it */
        CHECK(f.sel_x + f.sel_w == f.text_x + widths[i] + 6); /* still 6 past the text's end */
        CHECK(f.sel_x + f.sel_w <= FIELD_LEFT + FIELD_INNER + 6);
    }
}

int main(void)
{
    RUN(test_short_text_is_one_line);
    RUN(test_greedy_breaks_at_spaces);
    RUN(test_the_last_line_ends_in_an_ellipsis_when_more_is_left);
    RUN(test_a_word_wider_than_the_line_is_cut);
    RUN(test_utf8_is_cut_between_code_points);
    RUN(test_spaces_only_and_empty);
    RUN(test_trailing_spaces_are_not_drawn_before_the_ellipsis);
    RUN(test_line_count_is_capped);
    RUN(test_measures_are_linear_in_the_words);
    RUN(test_line_feeds_returns_and_tabs_break_like_spaces);
    RUN(test_a_short_query_sits_at_the_left);
    RUN(test_a_query_wider_than_the_field_slides_left_to_keep_the_caret);
    RUN(test_a_selected_query_wider_than_the_field_is_tinted_inside_it);
    return test_report();
}
