/* The renderer's pure parts: tweens, grid layout, the backdrop's
 * cross-fade and where the keys overlay puts the build line. The renderer itself is
 * checked by screenshot (BIGSCREEN_SCREENSHOT), not here. */
#include <math.h>

#include "../test.h"
#include "core/tunables.h"
#include "ui/backdrop.h"
#include "ui/grid_layout.h"
#include "ui/grid_motion.h"
#include "ui/help_layout.h"
#include "ui/hit.h"
#include "ui/model_find.h"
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

static void test_the_grid_sits_between_the_side_columns(void)
{
    bs_grid_layout g = bs_grid_layout_posters(7);
    bs_rect first = bs_grid_cell(&g, 0), last_col = bs_grid_cell(&g, 6);
    CHECK(first.y >= BS_SAFE_Y);
    CHECK(NEAR(first.y, last_col.y));
    CHECK(NEAR(first.h / first.w, 1.5)); /* 2:3 posters */
    CHECK(NEAR(first.w, 220) && NEAR(first.h, 330)); /* seven a row at 220 x 330 (ticket 29) */
    bs_rect second_row = bs_grid_cell(&g, 7);
    CHECK(NEAR(second_row.x, first.x));
    CHECK(NEAR(second_row.y - first.y, bs_grid_row_pitch(&g)));
    CHECK(g.title_baseline < first.y && g.title_baseline > BS_SAFE_Y);
    CHECK(NEAR(g.title_x, first.x)); /* the heading lines up with the first column */
}

static void test_the_side_columns_mirror_each_other(void)
{
    /* Ticket 29: the rail's icons and the letter strip sit the same
     * distance from their edges, and the grid the same gap from each. */
    bs_grid_layout g = bs_grid_layout_posters(7);
    bs_rect first = bs_grid_cell(&g, 0), last_col = bs_grid_cell(&g, 6);
    float rail_edge = BS_SIDE_CX + BS_SIDE_HALF_W;                /* the rail's inner edge */
    float strip_edge = BS_CANVAS_W - BS_SIDE_CX - BS_SIDE_HALF_W; /* the strip's */
    CHECK(NEAR(rail_edge, BS_SIDE_EDGE));
    CHECK(NEAR(first.x - rail_edge, strip_edge - (last_col.x + last_col.w)));
    CHECK(NEAR(first.x - rail_edge, BS_SIDE_GAP));
    CHECK(NEAR(first.x, BS_CONTENT_LEFT) && NEAR(last_col.x + last_col.w, BS_CONTENT_RIGHT));
    /* The columns are outside the safe margin (the displays don't crop)
     * but not at the very edge; the content is inside it. */
    CHECK(BS_SIDE_CX - BS_SIDE_HALF_W > 0 && BS_SIDE_CX < BS_SAFE_X);
    CHECK(BS_CONTENT_LEFT > BS_SAFE_X && BS_CONTENT_RIGHT < BS_CANVAS_W - BS_SAFE_X);
    /* The focused card's ring (gap 5, width 4, glow 10) stays off both columns. */
    CHECK(first.x - 19 > rail_edge && last_col.x + last_col.w + 19 < strip_edge);
}

static void test_the_content_edges_are_centred(void)
{
    /* Every page places its content between BS_CONTENT_LEFT and
     * BS_CONTENT_RIGHT, so a page with no rail (the Error page, the
     * playback overlay) is centred on the canvas. */
    CHECK(NEAR(BS_CONTENT_LEFT + BS_CONTENT_RIGHT, BS_CANVAS_W));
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

/* ---- Card rows (ticket 31) ---------------------------------------------------- */

/* Home's poster row: 200 x 300 at the text margin. */
static const bs_row_layout poster_row = {.left = BS_CONTENT_LEFT, .top = 520, .card_w = 200, .card_h = 300, .gap = 22};

static void test_a_row_rests_at_the_text_margin_and_runs_to_the_screen_edge(void)
{
    /* The first two cards don't slide; past them, the focused card stays second. */
    CHECK(NEAR(bs_row_slide_for_focus(&poster_row, 0), 0));
    CHECK(NEAR(bs_row_slide_for_focus(&poster_row, 1), 0));
    for (int f = 2; f < 30; f++) {
        float s = bs_row_slide_for_focus(&poster_row, f);
        CHECK(NEAR(bs_row_card(&poster_row, f, s).x, BS_CONTENT_LEFT + 222));
        /* The card before it rests at the text margin, whole. */
        bs_rect prev = bs_row_card(&poster_row, f - 1, s);
        CHECK(NEAR(prev.x, BS_CONTENT_LEFT));
        CHECK(NEAR(bs_row_card_alpha(prev), 1));
    }
    /* At rest the row runs past the safe margin: a card straddles the
     * canvas's right edge, drawn whole (the screen cuts it), so there's
     * visibly more. */
    int straddling = -1;
    for (int i = 0; i < 12; i++) {
        bs_rect r = bs_row_card(&poster_row, i, 0);
        if (r.x < BS_CANVAS_W && r.x + r.w > BS_CANVAS_W)
            straddling = i;
    }
    CHECK(straddling > 0);
    bs_rect edge = bs_row_card(&poster_row, straddling, 0);
    CHECK(edge.x + edge.w > BS_CANVAS_W - BS_SAFE_X);
    CHECK(NEAR(bs_row_card_alpha(edge), 1));
    CHECK(NEAR(bs_row_visible(edge).x + bs_row_visible(edge).w, BS_CANVAS_W));
    /* Wholly off the right edge: not drawn. */
    CHECK(NEAR(bs_row_card_alpha(bs_row_card(&poster_row, straddling + 1, 0)), 0));
}

static void test_cards_pass_under_the_left_area_and_fade_at_the_rails_edge(void)
{
    /* Sliding left past the text margin a card stays whole while half of
     * it shows right of the rail's edge... */
    bs_rect r = {BS_ROW_CLIP_LEFT - 100, 520, 200, 300};
    CHECK(NEAR(bs_row_card_alpha(r), 1));
    /* ...then fades as it goes under, and is gone before it is a sliver. */
    r.x = BS_ROW_CLIP_LEFT - 150;
    float half_gone = bs_row_card_alpha(r);
    CHECK(half_gone > 0 && half_gone < 1);
    r.x = BS_ROW_CLIP_LEFT - 185;
    CHECK(NEAR(bs_row_card_alpha(r), 0));
    /* Fading never rises as the card goes further left. */
    float last = 2;
    for (float x = 400; x > -300; x -= 7) {
        float a = bs_row_card_alpha((bs_rect){x, 0, 420, 236});
        CHECK(a <= last + 1e-6f);
        last = a;
    }
    /* At rest, the card before the one at the margin is never drawn
     * between the rail and the row. */
    float s = bs_row_slide_for_focus(&poster_row, 5);
    CHECK(NEAR(bs_row_card_alpha(bs_row_card(&poster_row, 3, s)), 0));
    /* The rail's edge is clear of the rail's icons (about 18 either side
     * of their centre) and left of the text margin. */
    CHECK(BS_ROW_CLIP_LEFT > BS_SIDE_CX + 18 && BS_ROW_CLIP_LEFT < poster_row.left);
}

static void test_a_rows_window_is_the_rails_edge_to_the_screens_edge(void)
{
    bs_rect w = bs_row_visible((bs_rect){0, 300, BS_CANVAS_W, 780});
    CHECK(NEAR(w.x, BS_ROW_CLIP_LEFT) && NEAR(w.x + w.w, BS_CANVAS_W));
    CHECK(NEAR(w.y, 300) && NEAR(w.h, 780));
    /* A card wholly under the rail shows nothing. */
    CHECK(bs_row_visible((bs_rect){-200, 0, 150, 10}).w <= 0);
    /* A card past the right edge shows nothing. */
    CHECK(bs_row_visible((bs_rect){BS_CANVAS_W + 5, 0, 150, 10}).w <= 0);
}

static void test_the_pointer_finds_a_row_card_only_where_it_shows(void)
{
    bs_model_section content[1] = {{0}};
    bs_screen_model m = {.sections = content, .section_count = 1};
    bs_hits_begin(0);
    /* A card half under the rail's edge, and one cut by the right edge. */
    bs_hit_item(&m, &content[0], 3, bs_row_visible((bs_rect){BS_ROW_CLIP_LEFT - 90, 500, 200, 300}));
    bs_hit_item(&m, &content[0], 9, bs_row_visible((bs_rect){1800, 500, 200, 300}));
    CHECK_INT(bs_hits_find(BS_ROW_CLIP_LEFT + 20, 600, false, 0).item, 3);
    CHECK_INT(bs_hits_find(BS_ROW_CLIP_LEFT - 20, 600, false, 0).section, BS_TARGET_NONE); /* under the rail */
    CHECK_INT(bs_hits_find(1900, 600, false, 0).item, 9);
    CHECK_INT(bs_hits_find(BS_CANVAS_W + 20, 600, false, 0).section, BS_TARGET_NONE);
}

/* ---- The mouse on a row (Windows ticket 47) -------------------------------------- */

static const bs_row_layout land_row = {.left = BS_CONTENT_LEFT, .top = 420, .card_w = 420, .card_h = 236, .gap = 22};

static void test_hover_never_slides_a_row_while_the_card_is_wholly_in_view(void)
{
    /* At rest 4 landscape cards (0..3) and 8 posters (0..7) are wholly in view. */
    for (int f = 0; f < 4; f++)
        CHECK(NEAR(bs_row_slide_for_pointer(&land_row, f, 0), 0));
    for (int f = 0; f < 8; f++)
        CHECK(NEAR(bs_row_slide_for_pointer(&poster_row, f, 0), 0));
    /* The next one slides a card in, just far enough to show it whole. */
    float s = bs_row_slide_for_pointer(&land_row, 4, 0);
    CHECK(NEAR(s, 442));
    bs_rect r = bs_row_card(&land_row, 4, s);
    CHECK(r.x + r.w <= BS_CANVAS_W);
    CHECK(NEAR(bs_row_slide_for_pointer(&poster_row, 8, 0), 222));
    /* Slid along by the keys (focus second), hovering any card in view keeps it. */
    float k = bs_row_slide_for_focus(&land_row, 6);
    for (int f = 5; f <= 8; f++)
        CHECK(NEAR(bs_row_slide_for_pointer(&land_row, f, k), k));
    /* A card gone under the left area comes back to the text margin. */
    s = bs_row_slide_for_pointer(&land_row, 4, k);
    CHECK(NEAR(bs_row_card(&land_row, 4, s).x, BS_CONTENT_LEFT));
}

/* US-2: the grids' scroll with focus moved by the pointer. */
static void test_hover_never_scrolls_a_grid_while_the_row_is_wholly_in_view(void)
{
    bs_grid_layout g = bs_grid_layout_posters(7);
    float pitch = bs_grid_row_pitch(&g), shown = BS_CANVAS_H - g.top;
    int count = 7 * 40;
    /* Keys left focus in row 10: rows 9 and 10 wholly in view, 11 cut. */
    float k = bs_grid_scroll_for_focus(&g, 7 * 10, count);
    CHECK(NEAR(k, 9 * pitch));
    CHECK(NEAR(bs_grid_scroll_for_pointer(&g, 7 * 9 + 2, count, k), k));
    CHECK(NEAR(bs_grid_scroll_for_pointer(&g, 7 * 10 + 6, count, k), k));
    /* The cut row comes up the least that shows it whole: its foot on the
     * canvas's bottom, between rows. */
    float s = bs_grid_scroll_for_pointer(&g, 7 * 11, count, k);
    CHECK(NEAR(s, 11 * pitch + g.card_h - shown));
    CHECK(s > k && s < k + pitch);
    CHECK(NEAR(bs_grid_scroll_for_pointer(&g, 7 * 11, count, s), s)); /* and stays */
    /* A row above comes down to the first row's resting top. */
    CHECK(NEAR(bs_grid_scroll_for_pointer(&g, 7 * 8, count, k), 8 * pitch));
    /* The clamps: never above 0, never past the last row's foot. */
    CHECK(NEAR(bs_grid_scroll_for_pointer(&g, 0, count, 30), 0));
    float max = bs_grid_scroll_for_focus(&g, count - 1, count);
    CHECK(NEAR(bs_grid_scroll_for_pointer(&g, count - 1, count, max + 500), max));
    float last = bs_grid_scroll_for_pointer(&g, count - 1, count, k); /* shown whole short of the clamp */
    CHECK(NEAR(last, 39 * pitch + g.card_h - shown) && last <= max);
    /* No focus in the grid keeps where it is; an empty grid is at 0. */
    CHECK(NEAR(bs_grid_scroll_for_pointer(&g, -1, count, k), k));
    CHECK(NEAR(bs_grid_scroll_for_pointer(&g, 3, 0, k), 0));
}

/* The reviewer's case (US-2): the pointer held at one canvas point over
 * the third visible row; each motion event focuses the card under it.
 * Before the fix every event scrolled a row and the next card slid under
 * the pointer (focus rows 11, 12, 13, 14, 15). Now the grid moves once, to
 * show that row whole, and the card stays under the pointer. */
static void test_a_still_pointer_never_walks_the_grid(void)
{
    int count = 7 * 40;
    bs_grid_motion gm = {0};
    double now = 0;
    int focus = 7 * 10 + 3;
    bs_grid_motion_update(&gm, 7, focus, count, now, true, false);
    float px = gm.layout.left + 3 * (gm.layout.card_w + gm.layout.gap_x) + 100, py = 950;
    int first_under = -1;
    for (int ev = 0; ev < 5; ev++) {
        now += 500; /* well after the slide settled */
        float s = bs_grid_motion_scroll(&gm, now);
        int under = -1;
        for (int i = 0; i < count; i++) {
            bs_rect r = bs_grid_cell(&gm.layout, i);
            r.y -= s;
            if (px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h)
                under = i;
        }
        if (ev == 0)
            first_under = under;
        CHECK_INT(under, first_under);
        focus = under;
        bs_grid_motion_update(&gm, 7, focus, count, now, false, true);
    }
    CHECK_INT(first_under, 7 * 11 + 3);
    /* Wherever the pointer is on the cut row's visible part (down to the
     * canvas's bottom), that card is still under it after the scroll. */
    bs_grid_layout L = gm.layout;
    float k = bs_grid_scroll_for_focus(&L, 7 * 10, count);
    float s2 = bs_grid_scroll_for_pointer(&L, 7 * 11, count, k);
    for (float y = bs_grid_cell(&L, 7 * 11).y - k; y < BS_CANVAS_H; y += 7) {
        CHECK(y >= bs_grid_cell(&L, 7 * 11).y - s2 && y < bs_grid_cell(&L, 7 * 11).y - s2 + L.card_h);
    }
    /* The keys still put the focused row second. */
    float s = bs_grid_motion_update(&gm, 7, focus + 7, count, now, false, false);
    CHECK(NEAR(s, bs_grid_scroll_for_focus(&gm.layout, focus + 7, count)));
}

static void test_edge_zones_are_narrow_strips_at_the_rows_ends_where_there_is_more(void)
{
    /* At rest only the right zone; its first step brings in the card cut by the edge. */
    CHECK_INT(bs_row_edge_item(&land_row, 0, 20, -1), -1);
    CHECK_INT(bs_row_edge_item(&land_row, 0, 20, 1), 4);
    CHECK_INT(bs_row_edge_item(&poster_row, 0, 20, 1), 8);
    /* A short row that fits has none. */
    CHECK_INT(bs_row_edge_item(&land_row, 0, 4, 1), -1);
    /* Slid: the left zone brings back the card under the left area. */
    float k = bs_row_slide_for_focus(&land_row, 6);
    CHECK_INT(bs_row_edge_item(&land_row, k, 20, -1), 4);
    CHECK_INT(bs_row_edge_item(&land_row, k, 20, 1), 9);
    CHECK_INT(bs_row_edge_item(&land_row, k, 9, 1), -1); /* the last card is in view */
    /* BS_EDGE_ZONE_W wide, as tall as the cards, from the rail's edge and to the screen's. */
    bs_rect l = bs_row_edge_zone(&land_row, -1), r = bs_row_edge_zone(&land_row, 1);
    CHECK(NEAR(l.x, BS_ROW_CLIP_LEFT) && NEAR(l.w, BS_EDGE_ZONE_W));
    CHECK(NEAR(r.x + r.w, BS_CANVAS_W) && NEAR(r.w, BS_EDGE_ZONE_W));
    CHECK(NEAR(l.y, land_row.top) && NEAR(l.h, land_row.card_h) && NEAR(r.h, land_row.card_h));
    /* Narrower than a card: most of the end cards stays hoverable. */
    CHECK(BS_EDGE_ZONE_W < poster_row.card_w / 2);
}

static void test_the_pointer_finds_an_edge_zone_over_the_card_beneath(void)
{
    bs_model_section content[1] = {{0}}, overlay[1] = {{0}};
    bs_screen_model m = {.sections = content, .section_count = 1};
    m.overlay.sections = overlay;
    m.overlay.section_count = 1;
    bs_hits_begin(0);
    bs_hit_item(&m, &content[0], 3, (bs_rect){1456, 420, 442, 236});
    bs_hit_edge(&m, &content[0], 1, 4, (bs_rect){1840, 420, 80, 236});
    bs_hit_edge(&m, &overlay[0], 1, 4, (bs_rect){1840, 0, 80, 100}); /* never the overlay's */
    bs_pointer_edge e = bs_hits_find_edge(1880, 500, false, 0);
    CHECK_INT(e.dir, 1);
    CHECK_INT(e.section, 0);
    CHECK_INT(e.item, 4);
    /* A click there still finds the card. */
    CHECK_INT(bs_hits_find(1880, 500, false, 0).item, 3);
    CHECK_INT(bs_hits_find_edge(1800, 500, false, 0).dir, 0); /* on the card, outside the zone */
    CHECK_INT(bs_hits_find_edge(1900, 50, false, 0).dir, 0);
    CHECK_INT(bs_hits_find_edge(1900, 500, true, 0).dir, 0); /* an overlay is up */
    /* Something drawn over the zone (the rail's drawer) hides it. */
    bs_hit_rail(1, (bs_rect){1800, 400, 200, 300});
    CHECK_INT(bs_hits_find_edge(1900, 500, false, 0).dir, 0);
}

/* ---- Backdrop cross-fade ---------------------------------------------------- */

#define SAME(a, b) ((a) && (b) && strcmp((a), (b)) == 0)

static void test_the_backdrop_rule_is_fanart_else_poster(void)
{
    char *with[BS_IMAGE_ROLE_COUNT] = {[BS_IMAGE_POSTER] = (char *)"p", [BS_IMAGE_FANART] = (char *)"f"};
    char *without[BS_IMAGE_ROLE_COUNT] = {[BS_IMAGE_POSTER] = (char *)"p"};
    char *none[BS_IMAGE_ROLE_COUNT] = {0};
    CHECK(SAME(bs_backdrop_handle(with), "f"));
    CHECK(SAME(bs_backdrop_handle(without), "p"));
    CHECK(bs_backdrop_handle(none) == NULL);
}

static void test_a_page_backdrop_waits_for_its_art_then_fades_in(void)
{
    bs_backdrop b = {0};
    bs_backdrop_layers l;
    bs_backdrop_set(&b, "a", NULL);
    bs_backdrop_step(&b, 0, false, false, &l); /* not on the GPU yet: background only */
    CHECK(l.under == NULL && l.over == NULL);
    CHECK_NUM(bs_backdrop_animations_end(&b, 0), -1, 0);
    bs_backdrop_step(&b, 100, true, false, &l);
    CHECK(l.under == NULL && SAME(l.over, "a"));
    CHECK(NEAR(l.over_alpha, 0));
    CHECK(NEAR(bs_backdrop_animations_end(&b, 100), 100 + BS_BACKDROP_FADE_MS));
    bs_backdrop_step(&b, 250, true, false, &l);
    CHECK(l.over_alpha > 0.5f && l.over_alpha < 1);
    bs_backdrop_clear(&b);
}

/* The GPU saving: once the fade ends the outgoing image isn't drawn. */
static void test_the_outgoing_backdrop_stops_drawing_when_the_fade_ends(void)
{
    bs_backdrop b = {0};
    bs_backdrop_layers l;
    bs_backdrop_set(&b, "a", NULL);
    bs_backdrop_step(&b, 0, true, false, &l);
    bs_backdrop_step(&b, BS_BACKDROP_FADE_MS, true, false, &l); /* a settles */
    CHECK(SAME(l.under, "a") && l.over == NULL);
    bs_backdrop_set(&b, "b", NULL);
    bs_backdrop_step(&b, 1000, false, false, &l); /* b loading: a stays */
    CHECK(SAME(l.under, "a") && l.over == NULL);
    bs_backdrop_step(&b, 1010, true, false, &l); /* b fades in over a */
    CHECK(SAME(l.under, "a") && SAME(l.over, "b"));
    bs_backdrop_step(&b, 1150, true, false, &l);
    CHECK(SAME(l.under, "a") && SAME(l.over, "b"));
    bs_backdrop_step(&b, 1010 + BS_BACKDROP_FADE_MS, true, false, &l);
    CHECK(SAME(l.under, "b") && l.over == NULL); /* only b from here on */
    CHECK_NUM(bs_backdrop_animations_end(&b, 1400), -1, 0);
    bs_backdrop_clear(&b);
}

static void test_a_new_target_mid_fade_waits_for_the_fade(void)
{
    bs_backdrop b = {0};
    bs_backdrop_layers l;
    bs_backdrop_set(&b, "a", NULL);
    bs_backdrop_step(&b, 0, true, false, &l);
    bs_backdrop_step(&b, 400, true, false, &l);
    bs_backdrop_set(&b, "b", NULL);
    bs_backdrop_step(&b, 500, true, false, &l);
    bs_backdrop_set(&b, "c", NULL); /* focus moved on mid-fade */
    bs_backdrop_step(&b, 600, true, false, &l);
    CHECK(SAME(l.under, "a") && SAME(l.over, "b")); /* never three images */
    bs_backdrop_step(&b, 500 + BS_BACKDROP_FADE_MS, true, false, &l);
    CHECK(SAME(l.under, "b") && SAME(l.over, "c"));
    bs_backdrop_step(&b, 2000, true, false, &l);
    CHECK(SAME(l.under, "c") && l.over == NULL);
    bs_backdrop_clear(&b);
}

static void test_reset_fades_the_next_page_in_from_the_background(void)
{
    bs_backdrop b = {0};
    bs_backdrop_layers l;
    bs_backdrop_set(&b, "a", NULL);
    bs_backdrop_step(&b, 0, true, false, &l);
    bs_backdrop_step(&b, 1000, true, false, &l);
    bs_backdrop_reset(&b);
    bs_backdrop_set(&b, "b", NULL);
    bs_backdrop_step(&b, 2000, true, false, &l);
    CHECK(l.under == NULL && SAME(l.over, "b"));
    bs_backdrop_clear(&b);
}


/* ---- The stand-in while the fanart isn't made (ticket 30) ---- */

static void test_the_stand_in_is_the_poster(void)
{
    bs_backdrop b = {0};
    char *with[BS_IMAGE_ROLE_COUNT] = {[BS_IMAGE_POSTER] = (char *)"p", [BS_IMAGE_FANART] = (char *)"f"};
    bs_backdrop_set_images(&b, with);
    CHECK(SAME(b.wanted, "f") && SAME(b.standin, "p"));
    char *none[BS_IMAGE_ROLE_COUNT] = {0};
    bs_backdrop_set_images(&b, none); /* no images: keeps the target */
    CHECK(SAME(b.wanted, "f") && SAME(b.standin, "p"));
    bs_backdrop_clear(&b);
}

static void test_missing_fanart_shows_the_stand_in_then_fades_to_the_fanart(void)
{
    bs_backdrop b = {0};
    bs_backdrop_layers l;
    bs_backdrop_set(&b, "f", "p");
    bs_backdrop_step(&b, 1000, false, true, &l); /* the fanart may still be loading from disk */
    CHECK(l.under == NULL && l.over == NULL);
    /* A frame is wanted when the stand-in is due. */
    CHECK(NEAR(bs_backdrop_animations_end(&b, 1000), 1000 + BS_BACKDROP_STANDIN_DELAY_MS));
    bs_backdrop_step(&b, 1000 + BS_BACKDROP_STANDIN_DELAY_MS, false, true, &l);
    CHECK(l.under == NULL && SAME(l.over, "p") && l.over_standin);
    bs_backdrop_step(&b, 2000, false, true, &l);
    CHECK(SAME(l.under, "p") && l.under_standin && l.over == NULL);
    CHECK_NUM(bs_backdrop_animations_end(&b, 2000), -1, 0);
    bs_backdrop_step(&b, 3000, true, false, &l); /* the fanart is made: it cross-fades in */
    CHECK(SAME(l.under, "p") && l.under_standin && SAME(l.over, "f") && !l.over_standin);
    bs_backdrop_step(&b, 3000 + BS_BACKDROP_FADE_MS, true, false, &l);
    CHECK(SAME(l.under, "f") && !l.under_standin && l.over == NULL);
    bs_backdrop_clear(&b);
}

static void test_fanart_that_loads_in_time_never_shows_the_stand_in(void)
{
    bs_backdrop b = {0};
    bs_backdrop_layers l;
    bs_backdrop_set(&b, "f", "p");
    bs_backdrop_step(&b, 0, false, true, &l);
    bs_backdrop_step(&b, 100, true, false, &l);
    CHECK(l.under == NULL && SAME(l.over, "f") && !l.over_standin);
    bs_backdrop_step(&b, 1000, true, false, &l);
    CHECK(SAME(l.under, "f") && l.over == NULL);
    bs_backdrop_clear(&b);
}

/* No fanart at all: the target is the poster's blurred backdrop variant,
 * and the poster card stands in while that's made. */
static void test_the_stand_in_and_the_poster_backdrop_are_different_images(void)
{
    bs_backdrop b = {0};
    bs_backdrop_layers l;
    bs_backdrop_set(&b, "p", "p");
    bs_backdrop_step(&b, 0, false, true, &l);
    bs_backdrop_step(&b, 1000, false, true, &l);
    bs_backdrop_step(&b, 2000, false, true, &l);
    CHECK(SAME(l.under, "p") && l.under_standin);
    bs_backdrop_step(&b, 3000, true, false, &l);
    CHECK(SAME(l.under, "p") && l.under_standin && SAME(l.over, "p") && !l.over_standin);
    bs_backdrop_clear(&b);
}

/* Moving on from a Title whose fanart is showing: it stays while the next
 * one's loads, and the next one's stand-in only comes after the wait. */
static void test_the_previous_backdrop_stays_through_the_stand_in_wait(void)
{
    bs_backdrop b = {0};
    bs_backdrop_layers l;
    bs_backdrop_set(&b, "a", "pa");
    bs_backdrop_step(&b, 0, true, false, &l);
    bs_backdrop_step(&b, 1000, true, false, &l);
    bs_backdrop_set(&b, "b", "pb");
    bs_backdrop_step(&b, 2000, false, true, &l);
    CHECK(SAME(l.under, "a") && l.over == NULL);
    bs_backdrop_step(&b, 2000 + BS_BACKDROP_STANDIN_DELAY_MS, false, true, &l);
    CHECK(SAME(l.under, "a") && SAME(l.over, "pb") && l.over_standin);
    /* A page opening restarts the wait. */
    bs_backdrop_step(&b, 3000, false, true, &l);
    bs_backdrop_reset(&b);
    bs_backdrop_step(&b, 4000, false, true, &l);
    CHECK(l.under == NULL && l.over == NULL);
    bs_backdrop_step(&b, 4000 + BS_BACKDROP_STANDIN_DELAY_MS, false, true, &l);
    CHECK(SAME(l.over, "pb") && l.over_standin);
    bs_backdrop_clear(&b);
}

/* ---- Mouse hit-testing (ticket 23) ---- */

static void test_the_pointer_finds_the_item_drawn_under_it(void)
{
    bs_model_section content[2] = {{0}}, overlay[1] = {{0}};
    bs_screen_model m = {.sections = content, .section_count = 2};
    m.overlay.sections = overlay;
    m.overlay.section_count = 1;
    bs_hits_begin(0);
    bs_hit_item(&m, &content[1], 4, (bs_rect){100, 100, 50, 50});
    bs_hit_rail(2, (bs_rect){0, 0, 120, 1080}); /* drawn later: wins where they overlap */
    bs_hit_item(&m, &overlay[0], 1, (bs_rect){110, 110, 10, 10});
    bs_pointer_target t = bs_hits_find(140, 140, false, 0);
    CHECK_INT(t.section, 1);
    CHECK_INT(t.item, 4);
    CHECK(!t.overlay);
    t = bs_hits_find(110, 120, false, 0);
    CHECK_INT(t.section, BS_TARGET_RAIL);
    CHECK_INT(t.item, 2);
    CHECK_INT(bs_hits_find(500, 500, false, 0).section, BS_TARGET_NONE);
    /* with an overlay up only its own items count */
    t = bs_hits_find(115, 115, true, 0);
    CHECK(t.overlay);
    CHECK_INT(t.section, 0);
    CHECK_INT(t.item, 1);
    CHECK_INT(bs_hits_find(140, 140, true, 0).section, BS_TARGET_NONE);
    bs_hits_begin(0); /* a new frame forgets the old rects */
    CHECK_INT(bs_hits_find(140, 140, false, 0).section, BS_TARGET_NONE);
}

/* US-7: at the end of a grid the top visible row is half under the
 * heading, cut by the cards' clip. Its hit rects are cut too, so the Sort
 * and Unwatched buttons (registered first, as movies_grid.c does) are
 * still found where they are drawn. */
static void test_a_clipped_card_never_covers_the_grids_header(void)
{
    bs_model_section content[2] = {{0}};
    bs_screen_model m = {.sections = content, .section_count = 2};
    bs_grid_layout g = bs_grid_layout_posters(7);
    int count = 21; /* three rows, focus in the last */
    float scroll = bs_grid_scroll_for_focus(&g, 20, count);
    float right = g.left + 7 * g.card_w + 6 * g.gap_x;
    bs_hits_begin(0);
    bs_rect sort = {right - 300, 128 - 42, 300, 60}; /* the header's Sort button */
    bs_hit_item(&m, &content[0], 0, sort);
    bs_rect clip = bs_scroll_clip(g.top, scroll, 0);
    bs_hit_clip(&clip);
    int first, last, hits = 0;
    bs_grid_visible_rows(&g, scroll, count, BS_RING_GLOW, &first, &last);
    for (int row = first; row <= last; row++) {
        float fade = (bs_grid_cell(&g, row * 7).y + g.card_h - scroll - g.top) / (g.card_h * 0.6f);
        if (fade < 0.5f)
            continue;
        for (int i = row * 7; i < row * 7 + 7 && i < count; i++) {
            bs_rect r = bs_grid_cell(&g, i);
            r.y -= scroll;
            bs_hit_item(&m, &content[1], i, (bs_rect){r.x - g.gap_x / 2, r.y - g.gap_y / 2, r.w + g.gap_x, r.h + g.gap_y});
            hits++;
        }
    }
    bs_hit_clip(NULL);
    CHECK(hits > 7); /* the half-hidden top row is registered */
    bs_pointer_target t = bs_hits_find(sort.x + 150, sort.y + 30, false, 0);
    CHECK_INT(t.section, 0);
    CHECK_INT(t.item, 0);
    /* The top row is still found below the clip's edge... */
    t = bs_hits_find(g.left + g.card_w / 2, g.top + 10, false, 0);
    CHECK_INT(t.section, 1);
    CHECK_INT(t.item, first * 7);
    /* ...and nothing of it above. */
    CHECK_INT(bs_hits_find(g.left + g.card_w / 2, g.top - 10, false, 0).section, BS_TARGET_NONE);
    /* A rect wholly outside the clip is not registered at all; a new
     * frame lifts the clip. */
    bs_hits_begin(0);
    bs_hit_clip(&clip);
    bs_hit_item(&m, &content[1], 3, (bs_rect){500, 20, 100, 100});
    CHECK_INT(bs_hits_find(550, 50, false, 0).section, BS_TARGET_NONE);
    bs_hits_begin(0);
    bs_hit_item(&m, &content[1], 3, (bs_rect){500, 20, 100, 100});
    CHECK_INT(bs_hits_find(550, 50, false, 0).item, 3);
}

/* US-14: the rects are indexes into the model they were drawn from; once
 * the core has rebuilt it (a sort toggle, a Season change) a click queued
 * behind that input finds nothing rather than another Title. */
static void test_hits_from_an_older_model_find_nothing(void)
{
    bs_model_section content[1] = {{0}};
    bs_screen_model m = {.sections = content, .section_count = 1, .revision = 41};
    bs_hits_begin(m.revision);
    bs_hit_item(&m, &content[0], 2, (bs_rect){100, 100, 50, 50});
    bs_hit_edge(&m, &content[0], 1, 3, (bs_rect){1840, 100, 80, 50});
    CHECK_INT(bs_hits_find(120, 120, false, 41).item, 2);
    CHECK_INT(bs_hits_find_edge(1880, 120, false, 41).dir, 1);
    CHECK_INT(bs_hits_find(120, 120, false, 42).section, BS_TARGET_NONE);
    CHECK_INT(bs_hits_find(120, 120, false, 42).item, -1);
    CHECK_INT(bs_hits_find_edge(1880, 120, false, 42).dir, 0);
    bs_hits_begin(42); /* the next frame, drawn from the new model */
    bs_hit_item(&m, &content[0], 5, (bs_rect){100, 100, 50, 50});
    CHECK_INT(bs_hits_find(120, 120, false, 42).item, 5);
}

/* US-1: Search's results scroll to the result the core focuses, or will
 * focus on Right: after a query change that is result 0 (the information
 * area describes it), not the one last focused under the old query. */
static void test_search_scrolls_to_the_result_the_core_will_focus(void)
{
    static char *keys[12] = {(char *)"m0", (char *)"m1", (char *)"m2", (char *)"m3", (char *)"m4", (char *)"m5", (char *)"m6", (char *)"m7", (char *)"m8", (char *)"m9", (char *)"s10", (char *)"m11"};
    static bs_model_item items[12];
    for (int i = 0; i < 12; i++)
        items[i].subject = (bs_subject){i == 10 ? BS_SUBJECT_SERIES : BS_SUBJECT_MOVIE, keys[i]};
    bs_model_section sections[2] = {{.kind = BS_SECTION_KEYBOARD}, {.kind = BS_SECTION_GRID, .items = items, .item_count = 12}};
    bs_screen_model m = {.sections = sections, .section_count = 2};
    /* Focus in the results: that result. */
    m.focus = (bs_focus){1, 8};
    m.info.present = true;
    m.info.subject = items[8].subject;
    CHECK_INT(bs_search_result_focus(&m, &sections[1]), 8);
    /* Back on the keyboard, the query unchanged: the core keeps result 8. */
    m.focus = (bs_focus){0, 3};
    CHECK_INT(bs_search_result_focus(&m, &sections[1]), 8);
    /* Another letter: the core's result is 0 again, so the scroll is. */
    m.info.subject = items[0].subject;
    CHECK_INT(bs_search_result_focus(&m, &sections[1]), 0);
    bs_grid_layout g = {.columns = 4, .top = 400, .card_w = 200, .card_h = 300, .gap_y = 26, .view_bottom = 1026};
    CHECK(NEAR(bs_grid_scroll_for_focus(&g, bs_search_result_focus(&m, &sections[1]), 12), 0));
    /* Kind and key both match (a Series and a Movie may share a key). */
    m.info.subject = (bs_subject){BS_SUBJECT_SERIES, (char *)"s10"};
    CHECK_INT(bs_search_result_focus(&m, &sections[1]), 10);
    m.info.subject = (bs_subject){BS_SUBJECT_SERIES, (char *)"m4"};
    CHECK_INT(bs_search_result_focus(&m, &sections[1]), 0);
    /* No information area, no results: 0. */
    m.info.present = false;
    CHECK_INT(bs_search_result_focus(&m, &sections[1]), 0);
    CHECK_INT(bs_search_result_focus(&m, NULL), 0);
    CHECK_INT(bs_model_item_about(&sections[1], &(bs_subject){BS_SUBJECT_MOVIE, (char *)"m11"}), 11);
    CHECK_INT(bs_model_item_about(&sections[1], &(bs_subject){BS_SUBJECT_NONE, NULL}), -1);
}

static void test_pixels_map_back_to_the_canvas(void)
{
    float x, y;
    bs_view_to_canvas(bs_view_fit(3840, 2160), 1920, 1080, &x, &y);
    CHECK(fabsf(x - 960) < 0.01f && fabsf(y - 540) < 0.01f);
    bs_view_to_canvas(bs_view_fit(1920, 1200), 0, 60, &x, &y); /* letterboxed */
    CHECK(fabsf(x) < 0.01f && fabsf(y) < 0.01f);
}


/* ---- Full bleed and cover (ticket 30) ---- */

#define RECT(r, X, Y, W, H) (fabsf((r).x - (X)) < 0.01f && fabsf((r).y - (Y)) < 0.01f && fabsf((r).w - (W)) < 0.01f && fabsf((r).h - (H)) < 0.01f)

static void test_a_16_9_image_covers_any_window(void)
{
    /* 16:9: exactly the window. */
    bs_rect r = bs_cover_rect(1920, 1080, (bs_rect){0, 0, 3840, 2160});
    CHECK(RECT(r, 0, 0, 3840, 2160));
    /* The dev box's 3840x2015: as wide as the window, cropped top and bottom. */
    r = bs_cover_rect(1920, 1080, (bs_rect){0, 0, 3840, 2015});
    CHECK(RECT(r, 0, -72.5f, 3840, 2160));
    /* Portrait: as tall as the window, cropped left and right. */
    r = bs_cover_rect(1920, 1080, (bs_rect){0, 0, 1080, 1920});
    CHECK(RECT(r, (1080 - 3413.333f) / 2, 0, 3413.333f, 1920));
    /* Ultra-wide 32:9. */
    r = bs_cover_rect(1920, 1080, (bs_rect){0, 0, 5120, 1440});
    CHECK(RECT(r, 0, -720, 5120, 2880));
    /* 4:3, smaller than the image: scaled down. */
    r = bs_cover_rect(1920, 1080, (bs_rect){0, 0, 1024, 768});
    CHECK(RECT(r, (1024 - 1365.333f) / 2, 0, 1365.333f, 768));
}

static void test_a_poster_covers_a_wide_window(void)
{
    /* The stand-in: a 2:3 poster card, as wide as the window. */
    bs_rect r = bs_cover_rect(480, 720, (bs_rect){0, 0, 3840, 2015});
    CHECK(RECT(r, 0, (2015 - 5760) / 2.0f, 3840, 5760));
    /* Every pixel covered, the aspect kept. */
    CHECK(r.x <= 0 && r.y <= 0 && r.x + r.w >= 3840 && r.y + r.h >= 2015);
    CHECK(fabsf(r.w / r.h - 480.0f / 720.0f) < 1e-4f);
}

static void test_a_degenerate_cover_gives_the_destination(void)
{
    bs_rect d = {10, 20, 300, 200};
    CHECK(RECT(bs_cover_rect(0, 1080, d), 10, 20, 300, 200));
    CHECK(RECT(bs_cover_rect(1920, 1080, (bs_rect){0, 0, 0, 0}), 0, 0, 0, 0));
    /* A destination off the origin stays centred on it. */
    CHECK(RECT(bs_cover_rect(100, 100, d), 10, -30, 300, 300));
}

static void test_full_screen_layers_bleed_to_the_window_edges(void)
{
    const bs_rect full = {0, 0, BS_CANVAS_W, BS_CANVAS_H};
    /* 3840x2015: the canvas is 3582.4 wide, 128.8 px bands either side. */
    bs_view v = bs_view_fit(3840, 2015);
    CHECK(NEAR(v.off_x, (3840 - 1920 * 2015.0 / 1080) / 2) && NEAR(v.off_y, 0));
    bs_rect r = bs_view_bleed(v, 3840, 2015, full, 0);
    CHECK(RECT(r, 0, 0, 3840, 2015));
    r = bs_view_bleed(v, 3840, 2015, full, 2);
    CHECK(RECT(r, -2, -2, 3844, 2019));
    /* Portrait: bands above and below. */
    v = bs_view_fit(1080, 1920);
    r = bs_view_bleed(v, 1080, 1920, full, 0);
    CHECK(RECT(r, 0, 0, 1080, 1920));
    /* Ultra-wide. */
    v = bs_view_fit(5120, 1440);
    r = bs_view_bleed(v, 5120, 1440, full, 0);
    CHECK(RECT(r, 0, 0, 5120, 1440));
    /* 16:9: nothing to bleed into. */
    v = bs_view_fit(3840, 2160);
    CHECK(RECT(bs_view_bleed(v, 3840, 2160, full, 0), 0, 0, 3840, 2160));
}

static void test_only_sides_at_the_canvas_edge_bleed(void)
{
    bs_view v = bs_view_fit(3840, 2015);
    float s = v.scale, ox = v.off_x;
    /* A bottom strip (a scrim under a list): out to the sides and the bottom, not up. */
    bs_rect r = bs_view_bleed(v, 3840, 2015, (bs_rect){0, 800, BS_CANVAS_W, 280}, 0);
    CHECK(RECT(r, 0, 800 * s, 3840, 2015 - 800 * s));
    /* The rail's drawer, from off the left edge: to the window's left edge. */
    r = bs_view_bleed(v, 3840, 2015, (bs_rect){-40, -20, 400, BS_CANVAS_H + 40}, 0);
    CHECK(RECT(r, 0, -20 * s, 360 * s + ox, (BS_CANVAS_H + 40) * s));
    /* Something inside the canvas: where bs_view_fit puts it. */
    r = bs_view_bleed(v, 3840, 2015, (bs_rect){100, 100, 200, 50}, 2);
    CHECK(RECT(r, 100 * s + ox, 100 * s, 200 * s, 50 * s));
}

/* ---- Search's results clear the overview (ticket 38) ---------------------- */

static void test_search_results_clear_the_overview_and_the_focus_ring(void)
{
    /* The worst case: a two-line overview (the title's second line sits above the logo line). */
    float header_bottom = BS_INFO_OVERVIEW_BOTTOM(BS_SEARCH_LOGO_BOTTOM, BS_SEARCH_OVERVIEW_LINES);
    CHECK(header_bottom + BS_RING_GAP + BS_RING_WIDTH + BS_RING_GLOW <= BS_SEARCH_RESULTS_TOP);
    /* And a clear gap beyond the glow, as Home leaves under a heading. */
    CHECK(BS_SEARCH_RESULTS_TOP - header_bottom - BS_FOCUS_OUTSET >= BS_TITLE_TO_CARD);
    /* A shorter overview leaves more. */
    CHECK(BS_INFO_OVERVIEW_BOTTOM(BS_SEARCH_LOGO_BOTTOM, 1) < header_bottom);
}

/* Ticket 39: a clip grown by the focus ring's reach holds its glow's tail. */
static void test_a_clip_grown_by_the_rings_reach_holds_its_glow(void)
{
    /* gap 5, then the ring 4 wide, then the glow fading out by 3 x 10. */
    CHECK(fabsf(BS_FOCUS_REACH - 39.0f) < 0.01f);
    CHECK(BS_FOCUS_REACH > BS_FOCUS_OUTSET);
    bs_rect r = bs_rect_outset((bs_rect){100, 164, 1920, 832}, BS_FOCUS_REACH);
    CHECK(RECT(r, 61, 125, 1998, 910));
}

/* Ticket 62: a scrolling grid is cut where its first row rests, with room
 * for that row's focus glow only while it is at rest. */
static void test_a_scrolling_grid_is_clipped_where_its_first_row_rests(void)
{
    bs_grid_layout g = bs_grid_layout_posters(7);
    /* The cards: at the first row's resting top, at rest and mid-scroll. */
    CHECK(RECT(bs_scroll_clip(g.top, 0, 0), 0, g.top, BS_CANVAS_W, BS_CANVAS_H - g.top));
    CHECK(RECT(bs_scroll_clip(g.top, 150, 0), 0, g.top, BS_CANVAS_W, BS_CANVAS_H - g.top));
    /* The ring at rest: the glow's whole reach above the first row... */
    bs_rect ring = bs_scroll_clip(g.top, 0, BS_FOCUS_REACH);
    CHECK(NEAR(ring.y, g.top - BS_FOCUS_REACH));
    CHECK(NEAR(ring.y + ring.h, BS_CANVAS_H));
    /* ...which still clears the Movies header (its buttons end at 146). */
    CHECK(ring.y >= 128.0f - 42.0f + 60.0f - 1.0f);
    /* ...sliding away with the first row as it scrolls, never past it. */
    CHECK(NEAR(bs_scroll_clip(g.top, 10, BS_FOCUS_REACH).y, g.top - BS_FOCUS_REACH + 10));
    CHECK(NEAR(bs_scroll_clip(g.top, BS_FOCUS_REACH, BS_FOCUS_REACH).y, g.top));
    CHECK(NEAR(bs_scroll_clip(g.top, 400, BS_FOCUS_REACH).y, g.top));
    /* A scroll below zero (none today) never opens more than the reach. */
    CHECK(NEAR(bs_scroll_clip(g.top, -20, BS_FOCUS_REACH).y, g.top - BS_FOCUS_REACH));
    /* Search's results: the same rule from their own top. */
    CHECK(NEAR(bs_scroll_clip(BS_SEARCH_RESULTS_TOP, 300, 0).y, BS_SEARCH_RESULTS_TOP));
}

/* ---- The keys overlay's build line (ticket 164) ------------------------------ */

/* The build line sits in the overlay's bottom right corner at 1080p and 4K
 * (canvas scale 1 and 2): on the footer's baseline, ending at
 * BS_CONTENT_RIGHT, inside the safe area, at least BS_HELP_VERSION_GAP
 * clear of the footer's text, below the key rows (today's counts: 8
 * navigation, 7 playback, 2 app; test_help checks them), and at least 20
 * pixels tall. Widths are Inter Regular's advances (assets/fonts) at each
 * line's size: today's footer, today's build line, and the longest line
 * the build really produces (a two-digit version, a short commit marked
 * "+dirty", the date, Meson's longest build type): 37.10 em, 742 canvas
 * units at 20. Beside today's footer (29.97 em, 839 at 28) that leaves a
 * gap of 79, 39 more than BS_HELP_VERSION_GAP asks. A footer
 * stretched by a [keys] remap leaves no room, and the line is left out. */
static void test_the_build_line_fits_the_keys_overlays_corner(void)
{
    static const struct {
        const char *what;
        float em;
    } lines[] = {
        {"bigscreen 0.1.0 (commit 5a3fe30, built 2026-11-13, debug)", 27.66f},
        {"bigscreen 10.20.30 (commit 0123456+dirty, built 2026-11-13, debugoptimized)", 37.10f},
    };
    /* "Esc, ? or F1 closes this. It also closes by itself after 30 seconds." */
    const float footer_w = 29.97f * BS_HELP_FOOTER_SIZE;
    static const struct {
        int w, h;
        float scale;
    } displays[] = {{1920, 1080, 1}, {3840, 2160, 2}};
    float rows_bottom = bs_help_rows_bottom(8, 7, 2);
    float footer_top = BS_HELP_FOOTER_Y - BS_HELP_FOOTER_SIZE * BS_HELP_INK_ASCENT;
    CHECK(footer_top >= rows_bottom); /* the footer itself clears the rows */
    for (size_t d = 0; d < sizeof displays / sizeof displays[0]; d++) {
        bs_view v = bs_view_fit(displays[d].w, displays[d].h);
        CHECK(NEAR(v.scale, displays[d].scale));
        for (size_t i = 0; i < sizeof lines / sizeof lines[0]; i++) {
            float w = lines[i].em * BS_HELP_VERSION_SIZE;
            bs_help_version_place p = bs_help_version_place_for(w, footer_w);
            bs_rect r = p.rect;
            CHECK_AT(p.fits, __FILE__, __LINE__, "%s", lines[i].what);
            CHECK(NEAR(p.baseline, BS_HELP_FOOTER_Y)); /* the footer's baseline */
            CHECK(NEAR(r.x + r.w, BS_CONTENT_RIGHT));   /* the bottom right corner */
            CHECK(NEAR(p.x, r.x));
            CHECK_AT(r.x - (BS_CONTENT_LEFT + footer_w) >= BS_HELP_VERSION_GAP, __FILE__, __LINE__, "%s",
                     lines[i].what);
            CHECK(BS_HELP_VERSION_GAP >= 40);
            CHECK(r.y >= rows_bottom);
            CHECK(p.baseline > r.y && p.baseline < r.y + r.h);
            /* Inside the safe area. */
            CHECK(r.x >= BS_SAFE_X && r.x + r.w <= BS_CANVAS_W - BS_SAFE_X);
            CHECK(r.y >= BS_SAFE_Y && r.y + r.h <= BS_CANVAS_H - BS_SAFE_Y);
            /* In the window's pixels. */
            float px = r.x * v.scale + v.off_x, py = r.y * v.scale + v.off_y;
            CHECK(px >= 0 && py >= 0);
            CHECK(px + r.w * v.scale <= (float)displays[d].w);
            CHECK(py + r.h * v.scale <= (float)displays[d].h);
            CHECK(BS_HELP_VERSION_SIZE * v.scale >= 20);
        }
    }
    /* A footer as wide as the row leaves no room: the line is left out. */
    CHECK(!bs_help_version_place_for(27.66f * BS_HELP_VERSION_SIZE, BS_CONTENT_RIGHT - BS_CONTENT_LEFT).fits);
}

int main(void)
{
    RUN(test_the_backdrop_rule_is_fanart_else_poster);
    RUN(test_a_page_backdrop_waits_for_its_art_then_fades_in);
    RUN(test_the_outgoing_backdrop_stops_drawing_when_the_fade_ends);
    RUN(test_a_new_target_mid_fade_waits_for_the_fade);
    RUN(test_reset_fades_the_next_page_in_from_the_background);
    RUN(test_the_stand_in_is_the_poster);
    RUN(test_missing_fanart_shows_the_stand_in_then_fades_to_the_fanart);
    RUN(test_fanart_that_loads_in_time_never_shows_the_stand_in);
    RUN(test_the_stand_in_and_the_poster_backdrop_are_different_images);
    RUN(test_the_previous_backdrop_stays_through_the_stand_in_wait);
    RUN(test_a_16_9_image_covers_any_window);
    RUN(test_a_poster_covers_a_wide_window);
    RUN(test_a_degenerate_cover_gives_the_destination);
    RUN(test_full_screen_layers_bleed_to_the_window_edges);
    RUN(test_only_sides_at_the_canvas_edge_bleed);
    RUN(test_ease_out_cubic_ends_and_shape);
    RUN(test_a_tween_runs_for_its_duration_then_rests);
    RUN(test_retargeting_starts_from_the_current_value);
    RUN(test_retargeting_to_the_same_target_keeps_the_clock);
    RUN(test_the_canvas_scales_to_the_window);
    RUN(test_the_grid_sits_between_the_side_columns);
    RUN(test_the_side_columns_mirror_each_other);
    RUN(test_the_content_edges_are_centred);
    RUN(test_scroll_keeps_the_focused_row_in_view);
    RUN(test_scroll_stops_at_the_last_row);
    RUN(test_only_rows_on_screen_are_visible);
    RUN(test_a_row_rests_at_the_text_margin_and_runs_to_the_screen_edge);
    RUN(test_cards_pass_under_the_left_area_and_fade_at_the_rails_edge);
    RUN(test_a_rows_window_is_the_rails_edge_to_the_screens_edge);
    RUN(test_the_pointer_finds_a_row_card_only_where_it_shows);
    RUN(test_hover_never_slides_a_row_while_the_card_is_wholly_in_view);
    RUN(test_hover_never_scrolls_a_grid_while_the_row_is_wholly_in_view);
    RUN(test_a_still_pointer_never_walks_the_grid);
    RUN(test_edge_zones_are_narrow_strips_at_the_rows_ends_where_there_is_more);
    RUN(test_the_pointer_finds_an_edge_zone_over_the_card_beneath);
    RUN(test_the_pointer_finds_the_item_drawn_under_it);
    RUN(test_a_clipped_card_never_covers_the_grids_header);
    RUN(test_hits_from_an_older_model_find_nothing);
    RUN(test_search_scrolls_to_the_result_the_core_will_focus);
    RUN(test_pixels_map_back_to_the_canvas);
    RUN(test_search_results_clear_the_overview_and_the_focus_ring);
    RUN(test_a_clip_grown_by_the_rings_reach_holds_its_glow);
    RUN(test_a_scrolling_grid_is_clipped_where_its_first_row_rests);
    RUN(test_the_build_line_fits_the_keys_overlays_corner);
    return test_report();
}
