/*
 * Search (visual reference: direction A, as the grids and pages): the
 * focused result's backdrop and information area across the top right, the
 * "Search" heading with the query on the left over the on-screen keyboard
 * (six columns, then the wide Space / Delete / Clear row), and the results
 * as poster cards with a "Movie" / "Series" label beneath the information
 * area. One amber ring slides between keys and cards; the results scroll
 * to keep their focus in view. A selected query (Windows ticket 54) sits on
 * an accent tint.
 */
#include <stdlib.h>
#include <string.h>

#include "core/util.h"
#include "ui/accent.h"
#include "ui/art_boxes.h"
#include "ui/backdrop.h"
#include "ui/cards.h"
#include "ui/gfx.h"
#include "ui/grid_layout.h"
#include "ui/hit.h"
#include "ui/info_area.h"
#include "ui/model_find.h"
#include "ui/prefetch_rules.h"
#include "ui/text_wrap.h"
#include "ui/screens/painter.h"
#include "ui/tween.h"

#define LEFT BS_CONTENT_LEFT /* beside the rail (ticket 29) */
#define HEADING_BASELINE 120.0f
#define FIELD_Y 156.0f
#define FIELD_H 84.0f
#define KEY_SIZE BS_ART_BOX_SEARCH_KEY_SIZE
#define KEY_GAP BS_ART_BOX_SEARCH_KEY_GAP
#define KEY_TOP 268.0f
#define KEY_RADIUS 14.0f
#define KEY_COLUMNS BS_ART_BOX_SEARCH_KEY_COLUMNS
#define KEYS_W BS_ART_BOX_SEARCH_KEYS_W
/* The results run from the keyboard's right to the content's right edge,
 * where the grids end (ticket 29); the cards take the width. */
#define RESULTS_GAP BS_ART_BOX_SEARCH_RESULTS_GAP /* the keyboard to the results */
#define RESULTS_LEFT BS_ART_BOX_SEARCH_RESULTS_LEFT
#define RESULTS_W BS_ART_BOX_SEARCH_RESULTS_W
#define RESULTS_TOP BS_SEARCH_RESULTS_TOP /* clear of the overview and the ring (ticket 38) */
#define RESULT_COLUMNS BS_ART_BOX_SEARCH_RESULT_COLUMNS
#define RESULT_GAP_X BS_ART_BOX_SEARCH_RESULT_GAP_X
#define RESULT_GAP_Y 26.0f
#define RESULT_W BS_ART_BOX_SEARCH_POSTER_W
#define RING_GAP BS_RING_GAP
#define RING_WIDTH BS_RING_WIDTH
#define RING_GLOW BS_RING_GLOW
#define PREFETCH_ROWS 1 /* either side (BIGSCREEN_EXP_PREFETCH=0) */
static const bs_prefetch_reach REACH = {.screens = 1.0f, .run_screens = 2.0f, .min_ahead = 1, .behind = 1};

typedef struct search_paint {
    bs_backdrop backdrop;
    bs_grid_layout layout;
    bool had_focus;
    bs_tween ring_x, ring_y, ring_w, ring_h, scroll;
    double fade_end; /* a poster or logo fade still running; -1 = none */
    bs_prefetch_track track; /* the results' scroll target's moves, in rows */
} search_paint;

static void *create(void)
{
    search_paint *p = bs_xcalloc(1, sizeof *p);
    if (p) {
        p->fade_end = -1;
        p->layout = (bs_grid_layout){
            .columns = RESULT_COLUMNS,
            .left = RESULTS_LEFT,
            .top = RESULTS_TOP,
            .card_w = RESULT_W,
            .card_h = BS_ART_BOX_SEARCH_POSTER_H,
            .gap_x = RESULT_GAP_X,
            .gap_y = RESULT_GAP_Y,
            .view_bottom = BS_CANVAS_H - BS_SAFE_Y,
        };
    }
    return p;
}

static void destroy(void *state)
{
    search_paint *p = state;
    if (p)
        bs_backdrop_clear(&p->backdrop);
    free(p);
}

static const bs_model_section *section_of(const bs_screen_model *m, bs_section_kind kind)
{
    return bs_model_find_section(m, kind);
}

/* The rectangle of key `i` (the three wide keys of the last row span two columns). */
static bs_rect key_rect(int i)
{
    if (i >= 36) {
        float w = 2 * KEY_SIZE + KEY_GAP;
        return (bs_rect){LEFT + (float)(i - 36) * (w + KEY_GAP), KEY_TOP + 6 * (KEY_SIZE + KEY_GAP), w, KEY_SIZE};
    }
    return (bs_rect){LEFT + (float)(i % KEY_COLUMNS) * (KEY_SIZE + KEY_GAP),
                     KEY_TOP + (float)(i / KEY_COLUMNS) * (KEY_SIZE + KEY_GAP), KEY_SIZE, KEY_SIZE};
}

static bool focus_in(const bs_screen_model *m, const bs_model_section *sec)
{
    return sec && m->focus.section >= 0 && &m->sections[m->focus.section] == sec;
}

static void update(void *state, const bs_screen_model *m, double now, bool entered)
{
    search_paint *p = state;
    const bs_model_section *g = section_of(m, BS_SECTION_GRID);
    const bs_model_section *kb = section_of(m, BS_SECTION_KEYBOARD);
    int count = g ? (int)g->item_count : 0;
    /* The result the core focuses, or will on Right; not the painter's
     * memory, which kept the last focused one after a query change moved
     * the core's to 0 (US-1). Read from each model, so entering starts
     * afresh. */
    int result_focus = bs_search_result_focus(m, g);
    /* Hovering a result keeps the results where they are while it shows
     * whole (US-2). */
    float scroll_to = m->focus_by_pointer && !entered
                          ? bs_grid_scroll_for_pointer(&p->layout, count ? result_focus : -1, count, (float)p->scroll.to)
                          : bs_grid_scroll_for_focus(&p->layout, count ? result_focus : -1, count);
    if (entered)
        p->track = (bs_prefetch_track){0};
    float pitch = bs_grid_row_pitch(&p->layout);
    bs_prefetch_note(&p->track, scroll_to / pitch, (p->layout.view_bottom - p->layout.top) / pitch, now);

    if (entered)
        bs_backdrop_reset(&p->backdrop);
    if (m->info.present)
        bs_backdrop_set_images(&p->backdrop, m->info.images);
    else
        bs_backdrop_clear(&p->backdrop);

    bs_rect target = {0};
    bool has_focus = m->focus.section >= 0 && m->focus.item >= 0;
    if (has_focus && focus_in(m, kb)) {
        target = key_rect(m->focus.item);
    } else if (has_focus && focus_in(m, g)) {
        target = bs_grid_cell(&p->layout, m->focus.item);
        target.y -= scroll_to;
    }
    bool snap = entered || !p->had_focus || !has_focus;
    p->had_focus = has_focus;
    if (snap) {
        bs_tween_snap(&p->scroll, scroll_to);
        bs_tween_snap(&p->ring_x, target.x);
        bs_tween_snap(&p->ring_y, target.y);
        bs_tween_snap(&p->ring_w, target.w);
        bs_tween_snap(&p->ring_h, target.h);
        return;
    }
    bs_tween_retarget(&p->scroll, scroll_to, now, BS_FOCUS_SLIDE_MS);
    bs_tween_retarget(&p->ring_x, target.x, now, BS_FOCUS_SLIDE_MS);
    bs_tween_retarget(&p->ring_y, target.y, now, BS_FOCUS_SLIDE_MS);
    bs_tween_retarget(&p->ring_w, target.w, now, BS_FOCUS_SLIDE_MS);
    bs_tween_retarget(&p->ring_h, target.h, now, BS_FOCUS_SLIDE_MS);
}

static double animations_end(const void *state, double now)
{
    const search_paint *p = state;
    double end = bs_backdrop_animations_end(&p->backdrop, now);
    if (p->fade_end > now && p->fade_end > end)
        end = p->fade_end;
    const bs_tween *tw[] = {&p->ring_x, &p->ring_y, &p->ring_w, &p->ring_h, &p->scroll};
    for (size_t i = 0; i < sizeof tw / sizeof tw[0]; i++)
        if (bs_tween_active(tw[i], now) && bs_tween_end_ms(tw[i]) > end)
            end = bs_tween_end_ms(tw[i]);
    return end;
}

/* The query's text runs from 26 inside the field to 26 short of its right
 * edge. A query wider than that slides left so the caret (always at its
 * end) stays in the field, and the text, its tint and the caret are cut to
 * the field (Codex UG05). */
#define QUERY_PAD 26.0f
#define CARET_GAP 4.0f
#define CARET_W 4.0f
#define SELECT_PAD 6.0f

static void draw_query(bs_paint_ctx *ctx, const bs_screen_model *m)
{
    bs_rect r = {LEFT, FIELD_Y, KEYS_W, FIELD_H};
    bs_gfx_rrect(r, KEY_RADIUS, (bs_color){0.10f, 0.10f, 0.11f, 0.9f}, (bs_color){0.10f, 0.10f, 0.11f, 0.9f});
    const bs_model_section *row = section_of(m, BS_SECTION_ROW);
    const char *q = row && row->item_count ? row->items[0].lines[0] : NULL;
    float left = r.x + QUERY_PAD, inner_w = r.w - 2 * QUERY_PAD, baseline = r.y + r.h / 2 + 14;
    float w = q ? bs_text_width(ctx->text, BS_FONT_MEDIUM, 42, q) : 0;
    bs_field_line f = bs_field_line_fit(left, inner_w, w, CARET_GAP, CARET_W, SELECT_PAD);
    bs_rect clip = {left - SELECT_PAD, r.y, inner_w + 2 * SELECT_PAD, r.h};
    bs_gfx_clip(&clip);
    float caret_x = left;
    if (q) {
        if (row->items[0].selected) /* "/" opened Search: typing replaces it (Windows ticket 54) */
            bs_gfx_rrect((bs_rect){f.sel_x, r.y + 16, f.sel_w, r.h - 32}, 6, bs_accent_tint(0.38f),
                         bs_accent_tint(0.38f));
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, 42, f.text_x, baseline, q, BS_COLOR_TEXT);
        caret_x = f.caret_x;
    }
    bs_gfx_rrect((bs_rect){caret_x, r.y + 18, CARET_W, r.h - 36}, 2, bs_accent(), bs_accent()); /* the caret */
    bs_gfx_clip(NULL);
}

static void draw_keyboard(bs_paint_ctx *ctx, const bs_screen_model *m, const bs_model_section *kb)
{
    for (size_t i = 0; i < kb->item_count; i++) {
        bs_rect r = key_rect((int)i);
        bs_hit_item(m, kb, (int)i, r);
        bs_gfx_rrect(r, KEY_RADIUS, (bs_color){0.14f, 0.14f, 0.16f, 0.88f}, (bs_color){0.14f, 0.14f, 0.16f, 0.88f});
        const char *label = kb->items[i].lines[0] ? kb->items[i].lines[0] : "";
        bool word = i >= 36;
        float size = word ? 30.0f : 36.0f;
        float w = bs_text_width(ctx->text, BS_FONT_MEDIUM, size, label);
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, size, r.x + (r.w - w) / 2, r.y + r.h / 2 + size * 0.36f, label,
                     word ? BS_COLOR_TEXT_DIM : BS_COLOR_TEXT);
    }
}

static void draw_label(bs_paint_ctx *ctx, const bs_model_item *item, bs_rect r)
{
    if (!item->badge)
        return;
    float size = 22, w = bs_text_width(ctx->text, BS_FONT_MEDIUM, size, item->badge) + 24;
    bs_color back = {0.04f, 0.04f, 0.05f, 0.82f};
    bs_gfx_rrect((bs_rect){r.x + 10, r.y + 10, w, 34}, 17, back, back);
    bs_text_draw(ctx->text, BS_FONT_MEDIUM, size, r.x + 22, r.y + 34, item->badge, BS_COLOR_TEXT);
}

static void draw_results(search_paint *p, bs_paint_ctx *ctx, const bs_screen_model *m, const bs_model_section *g)
{
    const bs_grid_layout *L = &p->layout;
    int count = (int)g->item_count;
    if (count == 0) {
        if (g->empty_text) {
            bs_text_draw_wrapped(ctx->text, BS_FONT_REGULAR, 36, RESULTS_LEFT, RESULTS_TOP + 60, RESULTS_W, 48, 3,
                                 BS_ALIGN_LEFT, g->empty_text, BS_COLOR_TEXT_DIM);
        }
        return;
    }
    /* Cut where the first row rests, so the margin above stays clear while
     * scrolling (ticket 62). The ring is drawn after, unclipped: it moves
     * to where the focused card will be once the scroll settles. */
    float scroll = (float)bs_tween_value(&p->scroll, ctx->now_ms);
    bs_rect clip = bs_scroll_clip(L->top, scroll, 0);
    bs_gfx_clip(&clip);
    bs_hit_clip(&clip);
    int first, last;
    bs_grid_visible_rows(L, scroll, count, RING_GLOW, &first, &last);
    int rows = (count + L->columns - 1) / L->columns;
    if (bs_textures_directed(ctx->textures)) {
        /* The rows in view from the leading edge, then those ahead. */
        for (int k = 0; k <= last - first; k++) {
            int row = bs_prefetch_in_view(&p->track, first, last, k);
            for (int i = row * L->columns; i < (row + 1) * L->columns && i < count; i++)
                bs_textures_ask_fit(ctx->textures, g->items[i].images[BS_IMAGE_POSTER], BS_ART_CARD,
                                    BS_FIT_SEARCH_CARD);
        }
        int slots[64];
        int n = bs_prefetch_slots(&p->track, &REACH, first, last, rows, ctx->now_ms, slots, 64);
        for (int k = 0; k < n; k++)
            for (int i = slots[k] * L->columns; i < (slots[k] + 1) * L->columns && i < count; i++)
                bs_textures_prefetch_fit(ctx->textures, g->items[i].images[BS_IMAGE_POSTER], BS_ART_CARD,
                                         BS_FIT_SEARCH_CARD);
    } else {
        for (int row = first - PREFETCH_ROWS; row <= last + PREFETCH_ROWS; row++)
            if (row >= 0 && row < rows && (row < first || row > last))
                for (int i = row * L->columns; i < (row + 1) * L->columns && i < count; i++)
                    bs_textures_prefetch_fit(ctx->textures, g->items[i].images[BS_IMAGE_POSTER], BS_ART_CARD,
                                             BS_FIT_SEARCH_CARD);
    }
    float alpha = bs_gfx_alpha();
    for (int row = first; row <= last; row++) {
        float row_bottom = bs_grid_cell(L, row * L->columns).y + L->card_h - scroll;
        float fade = (row_bottom - L->top) / (L->card_h * 0.6f);
        fade = fade < 0 ? 0 : fade > 1 ? 1 : fade;
        if (fade <= 0)
            continue;
        bs_gfx_set_alpha(alpha * fade);
        for (int col = 0; col < L->columns && row * L->columns + col < count; col++) {
            int i = row * L->columns + col;
            bs_rect r = bs_grid_cell(L, i);
            r.y -= scroll;
            double end = bs_card_draw_poster(ctx, &g->items[i], r, BS_FIT_SEARCH_CARD);
            if (end > p->fade_end)
                p->fade_end = end;
            draw_label(ctx, &g->items[i], r);
            if (fade >= 0.5f)
                bs_hit_item(m, g, i, (bs_rect){r.x - L->gap_x / 2, r.y - L->gap_y / 2, r.w + L->gap_x, r.h + L->gap_y});
        }
    }
    bs_gfx_set_alpha(alpha);
    bs_gfx_clip(NULL);
    bs_hit_clip(NULL);
}

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    search_paint *p = state;
    bs_backdrop_draw(&p->backdrop, ctx->textures, ctx->now_ms);
    /* A scrim, heavier on the left where the keyboard sits, keeps it legible over any fanart. */
    bs_gfx_hgradient((bs_rect){0, 0, BS_CANVAS_W, BS_CANVAS_H}, (bs_color){0.03f, 0.03f, 0.04f, 0.82f},
                     (bs_color){0.03f, 0.03f, 0.04f, 0.5f});

    p->fade_end = -1;
    bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, 64, LEFT, HEADING_BASELINE, "Search", BS_COLOR_TEXT);
    draw_query(ctx, m);
    const bs_model_section *kb = section_of(m, BS_SECTION_KEYBOARD);
    if (kb)
        draw_keyboard(ctx, m, kb);

    if (m->info.present) {
        bs_info_layout layout = {
            .x = RESULTS_LEFT,
            .logo_bottom = BS_SEARCH_LOGO_BOTTOM,
            .logo_max_w = BS_ART_BOX_SEARCH_LOGO_W,
            .logo_max_h = BS_ART_BOX_SEARCH_LOGO_H,
            .width = RESULTS_W,
            .overview_lines = BS_SEARCH_OVERVIEW_LINES,
        };
        bs_info_area_draw(&m->info, &layout, ctx, &p->fade_end);
    }
    const bs_model_section *g = section_of(m, BS_SECTION_GRID);
    if (g)
        draw_results(p, ctx, m, g);

    if (m->focus.section >= 0 && m->focus.item >= 0) {
        float gap = RING_GAP;
        bs_rect r = {(float)bs_tween_value(&p->ring_x, ctx->now_ms) - gap,
                     (float)bs_tween_value(&p->ring_y, ctx->now_ms) - gap,
                     (float)bs_tween_value(&p->ring_w, ctx->now_ms) + 2 * gap,
                     (float)bs_tween_value(&p->ring_h, ctx->now_ms) + 2 * gap};
        /* The keys are buttons: flat, no glow; the cards keep theirs. */
        bs_gfx_ring(r, (focus_in(m, g) ? BS_CARD_RADIUS : KEY_RADIUS) + gap, RING_WIDTH, focus_in(m, g) ? RING_GLOW : 0,
                    bs_accent());
    }
}

const bs_painter bs_painter_search = {
    .name = "search",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
};
