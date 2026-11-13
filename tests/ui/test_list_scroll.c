/* The painters' plain lists' scroll rules (src/ui/list_scroll.c): the
 * Series page's Episode list and the Notices page, for keys and for the
 * pointer (US-2). */
#include <math.h>

#include "../test.h"
#include "ui/list_scroll.h"

#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 1e-3)

/* The Episode list as series_page.c lays it out: rows 82 apart, six whole
 * rows in the window, 548 shown from the first row's resting top (532) to
 * the canvas's bottom. */
#define ROWS 6
#define ROW_H 82.0f
#define SHOWN (1080.0f - 532.0f)

/* series_page.c's scroll_for before it moved here, for keys. */
static float old_scroll_for(float current, int focus, int count)
{
    float max = count > ROWS ? (float)(count - ROWS) * ROW_H : 0;
    int first = (int)(current / ROW_H + 0.5f);
    if (focus < first + 1)
        first = focus - 1;
    if (focus > first + ROWS - 2)
        first = focus - ROWS + 2;
    float s = (float)first * ROW_H;
    return s < 0 ? 0 : s > max ? max : s;
}

static void test_keys_scroll_the_episode_list_as_before(void)
{
    for (int count = 0; count < 30; count += 7)
        for (int first = 0; first < 25; first++)
            for (int focus = 0; focus < count; focus++)
                CHECK(NEAR(bs_list_scroll_for_focus((float)first * ROW_H, focus, count, ROWS, ROW_H),
                           old_scroll_for((float)first * ROW_H, focus, count)));
}

static void test_hover_keeps_the_episode_list_while_the_row_shows_whole(void)
{
    /* At rest at the top rows 0-5 show whole: hovering them moves nothing
     * (the keys' rule moves for row 5, keeping focus a row clear). */
    for (int f = 0; f < ROWS; f++)
        CHECK(NEAR(bs_list_scroll_for_pointer(0, f, 40, ROWS, ROW_H, SHOWN), 0));
    CHECK(NEAR(bs_list_scroll_for_focus(0, 5, 40, ROWS, ROW_H), ROW_H));
    /* Row 6, cut by the canvas's bottom, comes up just enough. */
    float s = bs_list_scroll_for_pointer(0, 6, 40, ROWS, ROW_H, SHOWN);
    CHECK(NEAR(s, 7 * ROW_H - SHOWN));
    CHECK(NEAR(bs_list_scroll_for_pointer(s, 6, 40, ROWS, ROW_H, SHOWN), s));
    /* A row above the window comes down to the top. */
    CHECK(NEAR(bs_list_scroll_for_pointer(10 * ROW_H, 9, 40, ROWS, ROW_H, SHOWN), 9 * ROW_H));
    /* Clamped as the keys' rule; focus elsewhere keeps it. */
    CHECK(NEAR(bs_list_scroll_for_pointer(0, 39, 40, ROWS, ROW_H, SHOWN), 40 * ROW_H - SHOWN));
    CHECK(NEAR(bs_list_scroll_for_pointer(5000, 39, 40, ROWS, ROW_H, SHOWN), 34 * ROW_H));
    CHECK(NEAR(bs_list_scroll_for_pointer(3 * ROW_H, -1, 40, ROWS, ROW_H, SHOWN), 3 * ROW_H));
    CHECK(NEAR(bs_list_scroll_for_pointer(3 * ROW_H, 2, 4, ROWS, ROW_H, SHOWN), 0)); /* fits: never scrolls */
}

/* The reviewer's case on the Episode list: the pointer held still over a
 * row near the bottom (or the top); each motion event focuses the row
 * under it. The list may move once, and the row stays under the pointer. */
static void test_a_still_pointer_never_walks_the_episode_list(void)
{
    static const float points[] = {20, 300, 420, 470, 520, 540}; /* from the first row's resting top */
    for (size_t k = 0; k < sizeof points / sizeof points[0]; k++) {
        float s = 10 * ROW_H; /* scrolled by the keys */
        int first_under = -1;
        for (int ev = 0; ev < 5; ev++) {
            int under = (int)floorf((points[k] + s) / ROW_H);
            if (ev == 0)
                first_under = under;
            CHECK_INT(under, first_under);
            s = bs_list_scroll_for_pointer(s, under, 40, ROWS, ROW_H, SHOWN);
        }
    }
}

static void test_keys_move_the_notices_window_as_before(void)
{
    for (int focus = 0; focus < 20; focus++)
        CHECK_INT(bs_list_first_for_focus(focus, 6), focus >= 6 ? focus - 5 : 0);
}

static void test_hover_keeps_the_notices_window(void)
{
    /* Keys left focus on Notice 10: rows 5-10 shown. Hovering any keeps it
     * (the keys' rule would move to 0 for Notice 5). */
    for (int f = 5; f <= 10; f++)
        CHECK_INT(bs_list_first_for_pointer(5, f, 12, 6), 5);
    CHECK_INT(bs_list_first_for_focus(5, 6), 0);
    /* Focus outside the window (a wheel step under the pointer): the least move. */
    CHECK_INT(bs_list_first_for_pointer(5, 4, 12, 6), 4);
    CHECK_INT(bs_list_first_for_pointer(5, 11, 12, 6), 6);
    /* Clamped to the list; focus elsewhere keeps it. */
    CHECK_INT(bs_list_first_for_pointer(9, 10, 12, 6), 6);
    CHECK_INT(bs_list_first_for_pointer(3, 1, 4, 6), 0);
    CHECK_INT(bs_list_first_for_pointer(4, -1, 12, 6), 4);
}

/* US-9: under the Menu (focus -1/-1) the Notices page stays on the Notice
 * being dismissed, not row 0; the ring is drawn only with focus in the
 * list (notices_page.c). */
static void test_the_notices_list_stays_on_its_row_while_focus_is_elsewhere(void)
{
    int kept = bs_list_kept_focus(0, 9, 12); /* focus on the tenth Notice */
    CHECK_INT(kept, 9);
    int first = bs_list_first_for_focus(kept, 6);
    CHECK_INT(first, 4);
    kept = bs_list_kept_focus(kept, -1, 12); /* the Menu opens over it */
    CHECK_INT(kept, 9);
    CHECK_INT(bs_list_first_for_pointer(first, kept, 12, 6), 4);
    /* Dismissed: the list is shorter, kept stays within it. */
    CHECK_INT(bs_list_kept_focus(9, -1, 9), 8);
    CHECK_INT(bs_list_kept_focus(9, 3, 9), 3);
    CHECK_INT(bs_list_kept_focus(5, -1, 0), 0);
    CHECK_INT(bs_list_kept_focus(5, 20, 12), 5); /* out of range: not a focus in the list */
}

/* US-10: the Episode list from its tween's target. The list slides to the
 * top for the tabs; before it gets there focus goes to the main button
 * (or the Menu opens). The list must still arrive at the top, not stop
 * where it was mid-slide, between rows. */
static void test_the_episode_list_never_stops_mid_slide(void)
{
    bs_tween scroll;
    bs_tween_snap(&scroll, 10 * ROW_H);
    float to = bs_list_scroll_target(&scroll, BS_LIST_FOCUS_ABOVE, 0, 40, ROWS, ROW_H, SHOWN, false);
    CHECK(NEAR(to, 0));
    bs_tween_retarget(&scroll, to, 1000, 120);
    float mid = (float)bs_tween_value(&scroll, 1060);
    CHECK(mid > ROW_H); /* mid-slide, between rows */
    CHECK(NEAR(bs_list_scroll_target(&scroll, BS_LIST_FOCUS_ELSEWHERE, -1, 40, ROWS, ROW_H, SHOWN, false), 0));
    /* Two Downs within the slide: each from where the list is heading. */
    bs_tween_snap(&scroll, 0);
    to = bs_list_scroll_target(&scroll, BS_LIST_FOCUS_ROW, 5, 40, ROWS, ROW_H, SHOWN, false);
    CHECK(NEAR(to, ROW_H));
    bs_tween_retarget(&scroll, to, 2000, 120);
    CHECK(NEAR(bs_list_scroll_target(&scroll, BS_LIST_FOCUS_ROW, 6, 40, ROWS, ROW_H, SHOWN, false), 2 * ROW_H));
    /* The pointer keeps the target, not the mid-flight value. */
    CHECK(NEAR(bs_list_scroll_target(&scroll, BS_LIST_FOCUS_ROW, 3, 40, ROWS, ROW_H, SHOWN, true), ROW_H));
}

/* US-10: the track picker. A section's first row brings its heading in;
 * while the list slides up to show it, a rebuild with the same focus
 * arrives once the row itself is in view. The slide must carry on to show
 * the heading whole, not stop with it half shown. */
static void test_the_track_picker_never_stops_mid_slide(void)
{
    static bs_model_item audio[12], subs[12];
    bs_model_section sections[2] = {{.title = (char *)"Audio", .items = audio, .item_count = 12},
                                    {.title = (char *)"Subtitles", .items = subs, .item_count = 12}};
    bs_screen_model m = {0};
    m.overlay.sections = sections;
    m.overlay.section_count = 2;
    bs_picker_layout L = {.row_h = 72, .row_gap = 10, .heading_h = 64, .section_gap = 22, .window_h = 820};
    float total = bs_picker_list_height(&L, &m);
    CHECK(NEAR(total, 2 * (64 + 12 * 82 + 22) - 22 - 10));
    float top = bs_picker_row_top(&L, &m, 1, 0);
    CHECK(NEAR(top, 64 + 12 * 82 + 22 + 64));
    /* At the bottom of the list; Up to the Subtitles' first row. */
    bs_tween scroll;
    bs_tween_snap(&scroll, total - L.window_h);
    m.overlay.focus = (bs_focus){1, 0};
    double to = bs_picker_scroll_target(&L, &m, &scroll);
    CHECK(NEAR(to, top - L.heading_h)); /* the heading whole */
    bs_tween_retarget(&scroll, to, 1000, 120);
    double mid = bs_tween_value(&scroll, 1060);
    CHECK(top - mid >= 0 && top - mid < L.heading_h); /* the row in view, its heading not yet */
    CHECK(NEAR(bs_picker_scroll_target(&L, &m, &scroll), top - L.heading_h));
    /* A list that fits never scrolls. */
    sections[0].item_count = sections[1].item_count = 3;
    CHECK(NEAR(bs_picker_scroll_target(&L, &m, &scroll), 0));
}

int main(void)
{
    RUN(test_keys_scroll_the_episode_list_as_before);
    RUN(test_hover_keeps_the_episode_list_while_the_row_shows_whole);
    RUN(test_a_still_pointer_never_walks_the_episode_list);
    RUN(test_keys_move_the_notices_window_as_before);
    RUN(test_hover_keeps_the_notices_window);
    RUN(test_the_notices_list_stays_on_its_row_while_focus_is_elsewhere);
    RUN(test_the_episode_list_never_stops_mid_slide);
    RUN(test_the_track_picker_never_stops_mid_slide);
    return test_report();
}
