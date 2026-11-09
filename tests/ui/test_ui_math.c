/* The renderer's pure parts: tweens, grid layout and the backdrop's
 * cross-fade. The renderer itself is
 * checked by screenshot (BIGSCREEN_SCREENSHOT), not here. */
#include <math.h>

#include "../test.h"
#include "ui/backdrop.h"
#include "ui/grid_layout.h"
#include "ui/hit.h"
#include "ui/tween.h"

#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 1e-3)

/* ---- Tweens --------------------------------------------------------------- */

static void test_ease_out_cubic_ends_and_shape(void)
{
    CHECK(NEAR(bs_ease_out_cubic(0), 0));
    CHECK(NEAR(bs_ease_out_cubic(1), 1));
    CHECK(NEAR(bs_ease_out_cubic(0.5), 0.875));
    CHECK(NEAR(bs_ease_out_cubic(-1), 0));
    CHECK(NEAR(bs_ease_out_cubic(2), 1));
}

static void test_a_tween_runs_for_its_duration_then_rests(void)
{
    bs_tween tw;
    bs_tween_snap(&tw, 10);
    CHECK(!bs_tween_active(&tw, 0));
    CHECK(NEAR(bs_tween_value(&tw, 0), 10));
    bs_tween_retarget(&tw, 110, 1000, 120);
    CHECK(bs_tween_active(&tw, 1000));
    CHECK(NEAR(bs_tween_value(&tw, 1000), 10));
    CHECK(NEAR(bs_tween_value(&tw, 1060), 10 + 100 * 0.875));
    CHECK(bs_tween_active(&tw, 1119.9));
    CHECK(!bs_tween_active(&tw, 1120));
    CHECK(NEAR(bs_tween_value(&tw, 5000), 110));
    CHECK(NEAR(bs_tween_end_ms(&tw), 1120));
}

static void test_retargeting_starts_from_the_current_value(void)
{
    bs_tween tw;
    bs_tween_snap(&tw, 0);
    bs_tween_retarget(&tw, 100, 0, 120);
    double mid = bs_tween_value(&tw, 60);
    bs_tween_retarget(&tw, 200, 60, 120);
    CHECK(NEAR(bs_tween_value(&tw, 60), mid)); /* no jump */
    CHECK(NEAR(bs_tween_end_ms(&tw), 180));
    CHECK(NEAR(bs_tween_value(&tw, 180), 200));
}

static void test_retargeting_to_the_same_target_keeps_the_clock(void)
{
    bs_tween tw;
    bs_tween_snap(&tw, 0);
    bs_tween_retarget(&tw, 100, 0, 120);
    bs_tween_retarget(&tw, 100, 50, 120);
    CHECK(NEAR(bs_tween_end_ms(&tw), 120));
    /* ...and at rest it stays at rest. */
    bs_tween_retarget(&tw, 100, 500, 120);
    CHECK(!bs_tween_active(&tw, 500));
}

/* ---- View fit ------------------------------------------------------------- */

static void test_the_canvas_scales_to_the_window(void)
{
    bs_view v = bs_view_fit(3840, 2160);
    CHECK(NEAR(v.scale, 2) && NEAR(v.off_x, 0) && NEAR(v.off_y, 0));
    v = bs_view_fit(1920, 1200); /* 16:10: letterboxed top and bottom */
    CHECK(NEAR(v.scale, 1) && NEAR(v.off_x, 0) && NEAR(v.off_y, 60));
    v = bs_view_fit(0, 0);
    CHECK(v.scale > 0);
}

/* ---- Grid layout ---------------------------------------------------------- */

static void test_the_grid_sits_inside_the_safe_area(void)
{
    bs_grid_layout g = bs_grid_layout_posters(7);
    bs_rect first = bs_grid_cell(&g, 0), last_col = bs_grid_cell(&g, 6);
    CHECK(first.x >= BS_SAFE_X && first.y >= BS_SAFE_Y);
    CHECK(last_col.x + last_col.w <= BS_CANVAS_W - BS_SAFE_X);
    CHECK(NEAR(first.y, last_col.y));
    CHECK(NEAR(first.h / first.w, 1.5)); /* 2:3 posters */
    bs_rect second_row = bs_grid_cell(&g, 7);
    CHECK(NEAR(second_row.x, first.x));
    CHECK(NEAR(second_row.y - first.y, bs_grid_row_pitch(&g)));
    CHECK(g.title_baseline < first.y && g.title_baseline > BS_SAFE_Y);
}

static void test_scroll_keeps_the_focused_row_in_view(void)
{
    bs_grid_layout g = bs_grid_layout_posters(7);
    float pitch = bs_grid_row_pitch(&g);
    int count = 7 * 20;
    CHECK(NEAR(bs_grid_scroll_for_focus(&g, 0, count), 0));
    CHECK(NEAR(bs_grid_scroll_for_focus(&g, 7 + 3, count), 0)); /* second row */
    CHECK(NEAR(bs_grid_scroll_for_focus(&g, 14, count), pitch)); /* third row becomes second */
    CHECK(NEAR(bs_grid_scroll_for_focus(&g, 7 * 9, count), 8 * pitch));
    for (int f = 0; f < count; f += 5) {
        float s = bs_grid_scroll_for_focus(&g, f, count);
        bs_rect r = bs_grid_cell(&g, f);
        CHECK_AT(r.y - s >= g.top - 0.01f && r.y + r.h - s <= g.view_bottom + 0.01f, __FILE__, __LINE__,
                 "focus %d out of view", f);
    }
}

static void test_scroll_stops_at_the_last_row(void)
{
    bs_grid_layout g = bs_grid_layout_posters(7);
    int count = 7 * 10 + 2;
    float s = bs_grid_scroll_for_focus(&g, count - 1, count);
    bs_rect last = bs_grid_cell(&g, count - 1);
    CHECK(NEAR(last.y + last.h - s, g.view_bottom));
    /* A grid that fits never scrolls. */
    CHECK(NEAR(bs_grid_scroll_for_focus(&g, 13, 14), 0));
    CHECK(NEAR(bs_grid_scroll_for_focus(&g, -1, 0), 0));
}

static void test_only_rows_on_screen_are_visible(void)
{
    bs_grid_layout g = bs_grid_layout_posters(7);
    int first, last;
    bs_grid_visible_rows(&g, 0, 7 * 20, 0, &first, &last);
    CHECK_INT(first, 0);
    CHECK(last >= 2 && last <= 3);
    bs_grid_visible_rows(&g, 5 * bs_grid_row_pitch(&g), 7 * 20, 0, &first, &last);
    CHECK(first == 4 || first == 5); /* the row above may peek in */
    bs_grid_visible_rows(&g, 0, 3, 0, &first, &last);
    CHECK_INT(first, 0);
    CHECK_INT(last, 0);
    bs_grid_visible_rows(&g, 0, 0, 0, &first, &last);
    CHECK(last < first);
}

/* ---- Backdrop cross-fade ---------------------------------------------------- */

#define SAME(a, b) ((a) && (b) && strcmp((a), (b)) == 0)

static void test_the_backdrop_rule_is_fanart_else_poster(void)
{
    char *with[BS_IMAGE_ROLE_COUNT] = {[BS_IMAGE_POSTER] = "p", [BS_IMAGE_FANART] = "f"};
    char *without[BS_IMAGE_ROLE_COUNT] = {[BS_IMAGE_POSTER] = "p"};
    char *none[BS_IMAGE_ROLE_COUNT] = {0};
    CHECK(SAME(bs_backdrop_handle(with), "f"));
    CHECK(SAME(bs_backdrop_handle(without), "p"));
    CHECK(bs_backdrop_handle(none) == NULL);
}

static void test_a_page_backdrop_waits_for_its_art_then_fades_in(void)
{
    bs_backdrop b = {0};
    bs_backdrop_layers l;
    bs_backdrop_set(&b, "a");
    bs_backdrop_step(&b, 0, false, &l); /* not on the GPU yet: background only */
    CHECK(l.under == NULL && l.over == NULL);
    CHECK_INT(bs_backdrop_animations_end(&b, 0), -1);
    bs_backdrop_step(&b, 100, true, &l);
    CHECK(l.under == NULL && SAME(l.over, "a"));
    CHECK(NEAR(l.over_alpha, 0));
    CHECK(NEAR(bs_backdrop_animations_end(&b, 100), 100 + BS_BACKDROP_FADE_MS));
    bs_backdrop_step(&b, 250, true, &l);
    CHECK(l.over_alpha > 0.5f && l.over_alpha < 1);
    bs_backdrop_clear(&b);
}

/* The GPU saving: once the fade ends the outgoing image isn't drawn. */
static void test_the_outgoing_backdrop_stops_drawing_when_the_fade_ends(void)
{
    bs_backdrop b = {0};
    bs_backdrop_layers l;
    bs_backdrop_set(&b, "a");
    bs_backdrop_step(&b, 0, true, &l);
    bs_backdrop_step(&b, BS_BACKDROP_FADE_MS, true, &l); /* a settles */
    CHECK(SAME(l.under, "a") && l.over == NULL);
    bs_backdrop_set(&b, "b");
    bs_backdrop_step(&b, 1000, false, &l); /* b loading: a stays */
    CHECK(SAME(l.under, "a") && l.over == NULL);
    bs_backdrop_step(&b, 1010, true, &l); /* b fades in over a */
    CHECK(SAME(l.under, "a") && SAME(l.over, "b"));
    bs_backdrop_step(&b, 1150, true, &l);
    CHECK(SAME(l.under, "a") && SAME(l.over, "b"));
    bs_backdrop_step(&b, 1010 + BS_BACKDROP_FADE_MS, true, &l);
    CHECK(SAME(l.under, "b") && l.over == NULL); /* only b from here on */
    CHECK_INT(bs_backdrop_animations_end(&b, 1400), -1);
    bs_backdrop_clear(&b);
}

static void test_a_new_target_mid_fade_waits_for_the_fade(void)
{
    bs_backdrop b = {0};
    bs_backdrop_layers l;
    bs_backdrop_set(&b, "a");
    bs_backdrop_step(&b, 0, true, &l);
    bs_backdrop_step(&b, 400, true, &l);
    bs_backdrop_set(&b, "b");
    bs_backdrop_step(&b, 500, true, &l);
    bs_backdrop_set(&b, "c"); /* focus moved on mid-fade */
    bs_backdrop_step(&b, 600, true, &l);
    CHECK(SAME(l.under, "a") && SAME(l.over, "b")); /* never three images */
    bs_backdrop_step(&b, 500 + BS_BACKDROP_FADE_MS, true, &l);
    CHECK(SAME(l.under, "b") && SAME(l.over, "c"));
    bs_backdrop_step(&b, 2000, true, &l);
    CHECK(SAME(l.under, "c") && l.over == NULL);
    bs_backdrop_clear(&b);
}

static void test_reset_fades_the_next_page_in_from_the_background(void)
{
    bs_backdrop b = {0};
    bs_backdrop_layers l;
    bs_backdrop_set(&b, "a");
    bs_backdrop_step(&b, 0, true, &l);
    bs_backdrop_step(&b, 1000, true, &l);
    bs_backdrop_reset(&b);
    bs_backdrop_set(&b, "b");
    bs_backdrop_step(&b, 2000, true, &l);
    CHECK(l.under == NULL && SAME(l.over, "b"));
    bs_backdrop_clear(&b);
}

/* ---- Mouse hit-testing (ticket 23) ---- */

static void test_the_pointer_finds_the_item_drawn_under_it(void)
{
    bs_model_section content[2] = {{0}}, overlay[1] = {{0}};
    bs_screen_model m = {.sections = content, .section_count = 2};
    m.overlay.sections = overlay;
    m.overlay.section_count = 1;
    bs_hits_begin();
    bs_hit_item(&m, &content[1], 4, (bs_rect){100, 100, 50, 50});
    bs_hit_rail(2, (bs_rect){0, 0, 120, 1080}); /* drawn later: wins where they overlap */
    bs_hit_item(&m, &overlay[0], 1, (bs_rect){110, 110, 10, 10});
    bs_pointer_target t = bs_hits_find(140, 140, false);
    CHECK_INT(t.section, 1);
    CHECK_INT(t.item, 4);
    CHECK(!t.overlay);
    t = bs_hits_find(110, 120, false);
    CHECK_INT(t.section, BS_TARGET_RAIL);
    CHECK_INT(t.item, 2);
    CHECK_INT(bs_hits_find(500, 500, false).section, BS_TARGET_NONE);
    /* with an overlay up only its own items count */
    t = bs_hits_find(115, 115, true);
    CHECK(t.overlay);
    CHECK_INT(t.section, 0);
    CHECK_INT(t.item, 1);
    CHECK_INT(bs_hits_find(140, 140, true).section, BS_TARGET_NONE);
    bs_hits_begin(); /* a new frame forgets the old rects */
    CHECK_INT(bs_hits_find(140, 140, false).section, BS_TARGET_NONE);
}

static void test_pixels_map_back_to_the_canvas(void)
{
    float x, y;
    bs_view_to_canvas(bs_view_fit(3840, 2160), 1920, 1080, &x, &y);
    CHECK(fabsf(x - 960) < 0.01f && fabsf(y - 540) < 0.01f);
    bs_view_to_canvas(bs_view_fit(1920, 1200), 0, 60, &x, &y); /* letterboxed */
    CHECK(fabsf(x) < 0.01f && fabsf(y) < 0.01f);
}

int main(void)
{
    RUN(test_the_backdrop_rule_is_fanart_else_poster);
    RUN(test_a_page_backdrop_waits_for_its_art_then_fades_in);
    RUN(test_the_outgoing_backdrop_stops_drawing_when_the_fade_ends);
    RUN(test_a_new_target_mid_fade_waits_for_the_fade);
    RUN(test_reset_fades_the_next_page_in_from_the_background);
    RUN(test_ease_out_cubic_ends_and_shape);
    RUN(test_a_tween_runs_for_its_duration_then_rests);
    RUN(test_retargeting_starts_from_the_current_value);
    RUN(test_retargeting_to_the_same_target_keeps_the_clock);
    RUN(test_the_canvas_scales_to_the_window);
    RUN(test_the_grid_sits_inside_the_safe_area);
    RUN(test_scroll_keeps_the_focused_row_in_view);
    RUN(test_scroll_stops_at_the_last_row);
    RUN(test_only_rows_on_screen_are_visible);
    RUN(test_the_pointer_finds_the_item_drawn_under_it);
    RUN(test_pixels_map_back_to_the_canvas);
    return test_report();
}
