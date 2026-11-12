/*
 * The Movies and Series grids (visual reference A-movies-grid): the heading,
 * seven rounded poster cards a row, and the amber focus ring that slides
 * between them. Each card is a title placeholder until its poster is on the
 * GPU, then the poster fades in over it (BS_ART_FADE_MS). Posters are asked
 * for only for the rows drawn, plus the rows ahead the way it scrolls
 * (prefetch_rules.h: about a screen, two while a key repeats) and a row
 * behind; or PREFETCH_ROWS either side (BIGSCREEN_EXP_PREFETCH=0). Watch marks
 * sit on top: a small tick for Watched, a thin amber bar for a Resume
 * Point.
 *
 * Above the grid, right-aligned beside the heading: the Sort and Unwatched
 * only buttons (Up from the top row). Down the right edge: the letter strip,
 * '#' and A-Z at 3 m reading size (the reference's is too small, wayfinder
 * 06), letters with no Titles dimmed, the focused poster's letter in amber
 * and the strip's own cursor a filled amber pill.
 */
#include <stdio.h>
#include <stdlib.h>

#include "ui/accent.h"
#include "ui/cards.h"
#include "ui/grid_layout.h"
#include "ui/hit.h"
#include "ui/prefetch_rules.h"
#include "ui/screens/painter.h"
#include "ui/tween.h"

#define RING_GAP BS_RING_GAP /* ring sits this far outside the card */
#define RING_WIDTH BS_RING_WIDTH
#define RING_GLOW BS_RING_GLOW
#define PREFETCH_ROWS 2
static const bs_prefetch_reach REACH = {.screens = 1.0f, .run_screens = 2.0f, .min_ahead = 2, .behind = 1};

#define HEADER_BASELINE 128.0f
#define HEADER_H 60.0f
#define HEADER_PAD 26.0f
#define HEADER_SIZE 30.0f
#define STRIP_TOP 58.0f
#define STRIP_BOTTOM (BS_CANVAS_H - BS_SAFE_Y + 8.0f)
#define STRIP_SIZE 31.0f
#define STRIP_PILL_W (2 * BS_SIDE_HALF_W)

typedef struct grid_paint {
    bs_grid_layout layout;
    int focus;     /* -1 = none */
    int last_focus; /* the last poster focused: keeps the scroll while focus is elsewhere */
    bs_tween ring_x, ring_y; /* content space, top-left of the focused card */
    bs_tween scroll;
    double fade_end; /* when the last poster fade drawn ends; -1 = none */
    bs_prefetch_track track; /* the scroll target's moves, in rows */
} grid_paint;

static void *create(void)
{
    grid_paint *p = calloc(1, sizeof(grid_paint));
    if (p)
        p->fade_end = -1;
    return p;
}
static void destroy(void *state) { free(state); }

static const bs_model_section *the_grid(const bs_screen_model *m, int *focus)
{
    const bs_model_section *g = bs_model_find_section(m, BS_SECTION_GRID);
    *focus = -1;
    if (g && m->focus.section >= 0 && &m->sections[m->focus.section] == g)
        *focus = m->focus.item;
    return g;
}

static void update(void *state, const bs_screen_model *m, double now, bool entered)
{
    grid_paint *p = state;
    int focus;
    const bs_model_section *g = the_grid(m, &focus);
    p->layout = bs_grid_layout_posters(g && g->columns > 0 ? g->columns : 7);
    int count = g ? (int)g->item_count : 0;
    if (focus >= 0)
        p->last_focus = focus;
    else if (entered || p->last_focus >= count)
        p->last_focus = count > 0 ? (entered ? 0 : count - 1) : 0;
    float scroll = bs_grid_scroll_for_focus(&p->layout, focus >= 0 ? focus : p->last_focus, count);
    bs_rect cell = bs_grid_cell(&p->layout, focus < 0 ? 0 : focus);
    bool snap = entered || p->focus < 0 || focus < 0;
    p->focus = focus;
    if (entered)
        p->track = (bs_prefetch_track){0};
    float pitch = bs_grid_row_pitch(&p->layout);
    float view = (p->layout.view_bottom - p->layout.top) / pitch; /* rows in view */
    bs_prefetch_note(&p->track, scroll / pitch, view, now);
    if (snap) {
        bs_tween_snap(&p->ring_x, cell.x);
        bs_tween_snap(&p->ring_y, cell.y);
        bs_tween_snap(&p->scroll, scroll);
        return;
    }
    bs_tween_retarget(&p->ring_x, cell.x, now, BS_FOCUS_SLIDE_MS);
    bs_tween_retarget(&p->ring_y, cell.y, now, BS_FOCUS_SLIDE_MS);
    bs_tween_retarget(&p->scroll, scroll, now, BS_FOCUS_SLIDE_MS);
}

static double animations_end(const void *state, double now)
{
    const grid_paint *p = state;
    const bs_tween *tw[] = {&p->ring_x, &p->ring_y, &p->scroll};
    double end = p->fade_end > now ? p->fade_end : -1;
    for (size_t i = 0; i < sizeof tw / sizeof tw[0]; i++)
        if (bs_tween_active(tw[i], now) && bs_tween_end_ms(tw[i]) > end)
            end = bs_tween_end_ms(tw[i]);
    return end;
}

static void draw_card(grid_paint *p, bs_paint_ctx *ctx, const bs_model_item *item, bs_rect r)
{
    double end = bs_card_draw_poster(ctx, item, r);
    if (end > p->fade_end)
        p->fade_end = end;
}

/* Whether the Screen Model's focus is in this section. */
static bool focus_in(const bs_screen_model *m, const bs_model_section *s, int *item)
{
    if (!s || m->focus.section < 0 || &m->sections[m->focus.section] != s)
        return false;
    *item = m->focus.item;
    return true;
}

/* Sort and Unwatched only, right-aligned to the grid's right edge, on the
 * heading's line. Each is a rounded button: dim label, bright value. */
static void draw_header(bs_paint_ctx *ctx, const bs_screen_model *m, const bs_grid_layout *L)
{
    const bs_model_section *h = bs_model_find_section(m, BS_SECTION_BUTTONS);
    if (!h || h->item_count == 0)
        return;
    int focus = -1;
    focus_in(m, h, &focus);
    float right = L->left + (float)L->columns * L->card_w + (float)(L->columns - 1) * L->gap_x;
    float widths[4] = {0};
    size_t n = h->item_count < 4 ? h->item_count : 4;
    for (size_t i = 0; i < n; i++) {
        const bs_model_item *b = &h->items[i];
        widths[i] = 2 * HEADER_PAD + bs_text_width(ctx->text, BS_FONT_MEDIUM, HEADER_SIZE, b->lines[0]) + 16 +
                    bs_text_width(ctx->text, BS_FONT_SEMIBOLD, HEADER_SIZE, b->lines[1] ? b->lines[1] : "");
    }
    float x = right;
    bs_rect ring = {0};
    for (size_t k = n; k-- > 0;) {
        const bs_model_item *b = &h->items[k];
        x -= widths[k];
        bs_rect r = {x, HEADER_BASELINE - 42, widths[k], HEADER_H};
        bool focused = (int)k == focus;
        bs_color fill = focused ? (bs_color){0.94f, 0.92f, 0.88f, 0.20f}
                                : b->selected ? bs_accent_tint(0.22f)
                                              : (bs_color){0.94f, 0.92f, 0.88f, 0.09f};
        bs_gfx_rrect(r, HEADER_H / 2, fill, fill);
        bs_hit_item(m, h, (int)k, r);
        float tx = x + HEADER_PAD;
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, HEADER_SIZE, tx, HEADER_BASELINE, b->lines[0], BS_COLOR_TEXT_DIM);
        tx += bs_text_width(ctx->text, BS_FONT_MEDIUM, HEADER_SIZE, b->lines[0]) + 16;
        bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, HEADER_SIZE, tx, HEADER_BASELINE, b->lines[1] ? b->lines[1] : "",
                     b->selected ? bs_accent() : BS_COLOR_TEXT);
        if (focused)
            ring = (bs_rect){r.x - 4, r.y - 4, r.w + 8, r.h + 8};
        x -= 18;
    }
    /* After every button, so the next one along doesn't cover its glow
     * (ticket 39). */
    if (focus >= 0 && (size_t)focus < n)
        bs_gfx_ring(ring, HEADER_H / 2 + 4, RING_WIDTH, RING_GLOW, bs_accent());
}

/* The letter strip: '#' and A-Z down the right edge, evenly spaced from the
 * top of the screen to the bottom of its safe area, mirroring the rail's
 * icons (grid_layout.h: the side columns). */
static void draw_strip(bs_paint_ctx *ctx, const bs_screen_model *m)
{
    const bs_model_section *s = bs_model_find_section(m, BS_SECTION_LETTER_STRIP);
    if (!s || s->item_count == 0)
        return;
    int focus = -1;
    bool has_focus = focus_in(m, s, &focus);
    float pitch = (STRIP_BOTTOM - STRIP_TOP) / (float)s->item_count;
    float cx = BS_CANVAS_W - BS_SIDE_CX;
    for (size_t i = 0; i < s->item_count; i++) {
        const bs_model_item *it = &s->items[i];
        float cy = STRIP_TOP + (float)i * pitch + pitch / 2;
        bs_hit_item(m, s, (int)i, (bs_rect){cx - STRIP_PILL_W / 2, cy - pitch / 2, STRIP_PILL_W, pitch});
        const char *letter = it->lines[0] ? it->lines[0] : "";
        bool here = has_focus && (int)i == focus;
        bs_color color = here ? bs_accent_on() : it->disabled ? (bs_color){0.94f, 0.92f, 0.88f, 0.28f}
                         : it->selected ? bs_accent() : BS_COLOR_TEXT;
        if (here)
            bs_gfx_rrect((bs_rect){cx - STRIP_PILL_W / 2, cy - pitch / 2 + 1, STRIP_PILL_W, pitch - 2}, pitch / 2,
                         bs_accent(), bs_accent());
        float w = bs_text_width(ctx->text, BS_FONT_SEMIBOLD, STRIP_SIZE, letter);
        bs_text_draw(ctx->text, here || it->selected ? BS_FONT_SEMIBOLD : BS_FONT_MEDIUM, STRIP_SIZE, cx - w / 2,
                     cy + STRIP_SIZE * 0.36f, letter, color);
    }
}

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    grid_paint *p = state;
    const bs_grid_layout *L = &p->layout;
    int focus;
    const bs_model_section *g = the_grid(m, &focus);
    const char *title = g && g->title ? g->title : "Movies";
    bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, 64, L->title_x, L->title_baseline, title, BS_COLOR_TEXT);
    draw_header(ctx, m, L);

    int count = g ? (int)g->item_count : 0;
    if (count == 0) {
        if (g && g->empty_text)
            bs_text_draw(ctx->text, BS_FONT_REGULAR, 40, L->left, L->top + 70, g->empty_text, BS_COLOR_TEXT);
        if (g && g->empty_hint)
            bs_text_draw(ctx->text, BS_FONT_REGULAR, 30, L->left, L->top + 130, g->empty_hint, BS_COLOR_TEXT_DIM);
        return;
    }

    /* Cards scroll under the heading: clip them where the first row rests,
     * so the margin under the header stays clear (ticket 62). */
    float scroll = (float)bs_tween_value(&p->scroll, ctx->now_ms);
    bs_rect cards_clip = bs_scroll_clip(L->top, scroll, 0);
    bs_gfx_clip(&cards_clip);
    int first, last;
    bs_grid_visible_rows(L, scroll, count, RING_GLOW, &first, &last);
    /* Rows just out of view load ahead, so scrolling finds them ready. */
    int rows = (count + L->columns - 1) / L->columns;
    if (bs_textures_directed(ctx->textures)) {
        /* The rows in view from the leading edge, then those ahead. */
        for (int k = 0; k <= last - first; k++) {
            int row = bs_prefetch_in_view(&p->track, first, last, k);
            for (int i = row * L->columns; i < (row + 1) * L->columns && i < count; i++)
                bs_textures_ask(ctx->textures, g->items[i].images[BS_IMAGE_POSTER], BS_ART_CARD);
        }
        int slots[64];
        int n = bs_prefetch_slots(&p->track, &REACH, first, last, rows, ctx->now_ms, slots, 64);
        int near = bs_prefetch_near(&p->track, first, last, rows); /* the row about to scroll in */
        for (int k = 0; k < n; k++)
            for (int i = slots[k] * L->columns; i < (slots[k] + 1) * L->columns && i < count; i++)
                (k < near ? bs_textures_prefetch_near : bs_textures_prefetch)(
                    ctx->textures, g->items[i].images[BS_IMAGE_POSTER], BS_ART_CARD);
    } else {
        for (int row = first - PREFETCH_ROWS; row <= last + PREFETCH_ROWS; row++) {
            if (row >= 0 && row < rows && (row < first || row > last))
                for (int i = row * L->columns; i < (row + 1) * L->columns && i < count; i++)
                    bs_textures_prefetch(ctx->textures, g->items[i].images[BS_IMAGE_POSTER], BS_ART_CARD);
        }
    }
    p->fade_end = -1;
    float alpha = bs_gfx_alpha();
    for (int row = first; row <= last; row++) {
        /* A row scrolling up under the heading fades out rather than
         * leaving a sliver of card below it. */
        float row_bottom = bs_grid_cell(L, row * L->columns).y + L->card_h - scroll;
        float fade = (row_bottom - L->top) / (L->card_h * 0.6f);
        fade = fade < 0 ? 0 : fade > 1 ? 1 : fade;
        if (fade <= 0)
            continue;
        bs_gfx_set_alpha(alpha * fade);
        for (int col = 0; col < L->columns; col++) {
            int i = row * L->columns + col;
            if (i >= count)
                break;
            bs_rect r = bs_grid_cell(L, i);
            r.y -= scroll;
            draw_card(p, ctx, &g->items[i], r);
            if (fade >= 0.5f) /* not a sliver under the heading */
                bs_hit_item(m, g, i, (bs_rect){r.x - L->gap_x / 2, r.y - L->gap_y / 2, r.w + L->gap_x, r.h + L->gap_y});
        }
    }
    bs_gfx_set_alpha(alpha);
    if (focus >= 0) {
        /* The ring's clip leaves the first row's glow room above it at
         * rest; the room scrolls away with that row. */
        bs_rect ring_clip = bs_scroll_clip(L->top, scroll, BS_FOCUS_REACH);
        bs_gfx_clip(&ring_clip);
        bs_rect r = {(float)bs_tween_value(&p->ring_x, ctx->now_ms), (float)bs_tween_value(&p->ring_y, ctx->now_ms),
                     L->card_w, L->card_h};
        r.y -= scroll;
        r.x -= RING_GAP;
        r.y -= RING_GAP;
        r.w += 2 * RING_GAP;
        r.h += 2 * RING_GAP;
        bs_gfx_ring(r, BS_CARD_RADIUS + RING_GAP, RING_WIDTH, RING_GLOW, bs_accent());
    }
    bs_gfx_clip(NULL);
    draw_strip(ctx, m);
}

const bs_painter bs_painter_movies_grid = {
    .name = "movies_grid",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
};

/* The Series grid draws the same way: its section carries the "Series"
 * heading and "No Series yet". */
const bs_painter bs_painter_series_grid = {
    .name = "series_grid",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
};
