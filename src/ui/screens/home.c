/*
 * Home (visual reference home-A-cinematic): the focused Title's fanart full
 * screen behind everything (backdrop.h, cross-fading as focus moves), the
 * information area top left (info_area.h at a smaller scale: clearlogo or
 * styled title, details line, two-line overview), then the rows: a heading
 * and a line of cards each, landscape cards (cards.h) for Continue
 * Watching, Next Up and Recently Added Episodes, poster cards for Recently
 * Added Movies.
 *
 * The focused row always sits first under the information area: moving
 * down slides the rows up (rows above fade out under the information
 * area). Within a row, focus may sit on the first two cards; past that the
 * row slides left so the focused card stays second. The focus ring slides
 * with them (BS_FOCUS_SLIDE_MS). Each row keeps its own slide while
 * bigscreen runs. The rows run to the screen's right edge, past the safe
 * margin the text keeps, and slide under the left area to the rail's edge
 * (bs_row_layout, ticket 31).
 *
 * The mouse (Windows ticket 47): hovering a card moves focus without
 * sliding the row (bs_row_slide_for_pointer); resting in the strip at
 * either end of the focused row, where it has more that way, scrolls it
 * (the core times it; the zones go in with the hit rects).
 * BIGSCREEN_DEBUG_EDGE_ZONES=1 tints the zones, to check them by eye.
 *
 * Empty states: the section's sentence centred on the screen, no backdrop.
 */
#include <stdlib.h>
#include <string.h>

#include "core/util.h"
#include "ui/accent.h"
#include "ui/art_boxes.h"
#include "ui/hit.h"
#include "ui/backdrop.h"
#include "ui/cards.h"
#include "ui/gfx.h"
#include "ui/grid_layout.h"
#include "ui/home_rows.h"
#include "ui/info_area.h"
#include "ui/prefetch_rules.h"
#include "ui/screens/painter.h"
#include "ui/tween.h"

#define LEFT BS_CONTENT_LEFT /* the text margin; each row's first card rests here */
#define EMPTY_LEFT 640.0f /* right of the rail drawer and its fade */
#define INFO_SCALE 0.84f
#define LOGO_BOTTOM 142.0f
#define LOGO_MAX_W BS_ART_BOX_HOME_LOGO_W
#define LOGO_MAX_H BS_ART_BOX_HOME_LOGO_H
#define INFO_W 1150.0f
#define ROW_TITLE_Y 390.0f /* the focused row's heading baseline */
#define ROW_TITLE_SIZE 40.0f
#define TITLE_TO_CARD BS_TITLE_TO_CARD
#define CARD_TO_TITLE 72.0f /* a card's foot to the next heading's baseline */
#define LAND_W BS_ART_BOX_HOME_LANDSCAPE_W
#define LAND_H BS_ART_BOX_HOME_LANDSCAPE_H
#define POSTER_W BS_ART_BOX_HOME_POSTER_W
#define POSTER_H BS_ART_BOX_HOME_POSTER_H
#define CARD_GAP 22.0f
#define RING_GAP BS_RING_GAP
#define RING_WIDTH BS_RING_WIDTH
#define RING_GLOW BS_RING_GLOW
#define MAX_ROWS 4
#define PREFETCH_CARDS 3 /* to the right (BIGSCREEN_EXP_PREFETCH=0) */
/* Directed (prefetch_rules.h): about a screen of cards the way the row
 * slides, two while a key repeats, one behind. */
static const bs_prefetch_reach REACH = {.screens = 1.0f, .run_screens = 2.0f, .min_ahead = 3, .behind = 1};

typedef struct home_paint {
    bs_backdrop backdrop;
    bs_tween scroll_y;               /* how far the rows have slid up */
    bs_tween scroll_x[MAX_ROWS];     /* each row's slide, by row slot */
    bs_prefetch_track track[MAX_ROWS]; /* each row's slide target's moves, in cards */
    bs_tween ring_x, ring_y, ring_w, ring_h;
    bool have_ring;
    double fade_end;
} home_paint;

static void *create(void)
{
    home_paint *p = bs_xcalloc(1, sizeof(home_paint));
    if (p)
        p->fade_end = -1;
    return p;
}

static void destroy(void *state)
{
    home_paint *p = state;
    if (p)
        bs_backdrop_clear(&p->backdrop);
    free(p);
}

/* A row's slot by its heading, so each keeps its own slide when rows come
 * and go. */
static int slot_of(const bs_model_section *s)
{
    static const char *const titles[MAX_ROWS] = {"Continue Watching", "Next Up", "Recently Added Episodes",
                                                 "Recently Added Movies"};
    for (int i = 0; s->title && i < MAX_ROWS; i++)
        if (strcmp(s->title, titles[i]) == 0)
            return i;
    return 0;
}

static bool posters(const bs_model_section *s) { return s->item_count && s->items[0].card == BS_CARD_POSTER; }
static float card_w(const bs_model_section *s) { return posters(s) ? POSTER_W : LAND_W; }
static float card_h(const bs_model_section *s) { return posters(s) ? POSTER_H : LAND_H; }

/* Content-space heading baselines: row i's is title_y[i] (row 0 at
 * ROW_TITLE_Y). */
static void row_positions(const bs_screen_model *m, float *title_y)
{
    float y = ROW_TITLE_Y;
    for (size_t i = 0; i < m->section_count; i++) {
        title_y[i] = y;
        y += TITLE_TO_CARD + card_h(&m->sections[i]) + CARD_TO_TITLE;
    }
}

/* Row `s` with its first card's top at card_y (grid_layout.h: cards run to
 * the screen's right edge and slide under the left area, clipped at the
 * rail's edge). */
static bs_row_layout row_layout(const bs_model_section *s, float card_y)
{
    return (bs_row_layout){.left = LEFT, .top = card_y, .card_w = card_w(s), .card_h = card_h(s), .gap = CARD_GAP};
}

static bool is_empty_state(const bs_screen_model *m)
{
    return m->section_count == 1 && m->sections[0].item_count == 0;
}

static void update(void *state, const bs_screen_model *m, double now, bool entered)
{
    home_paint *p = state;
    if (entered)
        bs_backdrop_reset(&p->backdrop);
    if (m->info.present)
        bs_backdrop_set_images(&p->backdrop, m->info.images);
    if (m->section_count > 8 || is_empty_state(m) || m->focus.section < 0) {
        p->have_ring = false;
        return;
    }
    float title_y[8];
    row_positions(m, title_y);
    const bs_model_section *s = &m->sections[m->focus.section];
    float sy = title_y[m->focus.section] - ROW_TITLE_Y;
    bs_row_layout row = row_layout(s, ROW_TITLE_Y + TITLE_TO_CARD);
    int slot = slot_of(s);
    float sx = m->focus_by_pointer ? bs_row_slide_for_pointer(&row, m->focus.item, (float)p->scroll_x[slot].to)
                                   : bs_row_slide_for_focus(&row, m->focus.item);
    if (entered)
        for (int i = 0; i < MAX_ROWS; i++)
            p->track[i] = (bs_prefetch_track){0};
    float pitch = row.card_w + row.gap;
    bs_prefetch_note(&p->track[slot], sx / pitch, (BS_CANVAS_W - BS_ROW_CLIP_LEFT) / pitch, now);
    /* Where the focused card lands once the slides end. */
    bs_rect at = bs_row_card(&row, m->focus.item, sx);
    float x = at.x, y = at.y;
    bool snap = entered || !p->have_ring;
    if (snap) {
        bs_tween_snap(&p->scroll_y, sy);
        bs_tween_snap(&p->scroll_x[slot], sx);
        bs_tween_snap(&p->ring_x, x);
        bs_tween_snap(&p->ring_y, y);
        bs_tween_snap(&p->ring_w, card_w(s));
        bs_tween_snap(&p->ring_h, card_h(s));
    } else {
        bs_tween_retarget(&p->scroll_y, sy, now, BS_FOCUS_SLIDE_MS);
        bs_tween_retarget(&p->scroll_x[slot], sx, now, BS_FOCUS_SLIDE_MS);
        bs_tween_retarget(&p->ring_x, x, now, BS_FOCUS_SLIDE_MS);
        bs_tween_retarget(&p->ring_y, y, now, BS_FOCUS_SLIDE_MS);
        bs_tween_retarget(&p->ring_w, card_w(s), now, BS_FOCUS_SLIDE_MS);
        bs_tween_retarget(&p->ring_h, card_h(s), now, BS_FOCUS_SLIDE_MS);
    }
    p->have_ring = true;
}

static double animations_end(const void *state, double now)
{
    const home_paint *p = state;
    double end = bs_backdrop_animations_end(&p->backdrop, now);
    if (p->fade_end > now && p->fade_end > end)
        end = p->fade_end;
    const bs_tween *tw[] = {&p->scroll_y, &p->ring_x, &p->ring_y, &p->ring_w, &p->ring_h,
                            &p->scroll_x[0], &p->scroll_x[1], &p->scroll_x[2], &p->scroll_x[3]};
    for (size_t i = 0; i < sizeof tw / sizeof tw[0]; i++)
        if (bs_tween_active(tw[i], now) && bs_tween_end_ms(tw[i]) > end)
            end = bs_tween_end_ms(tw[i]);
    return end;
}

/* BIGSCREEN_DEBUG_EDGE_ZONES=1: the edge zones tinted (ticket 47). */
static bool debug_zones(void)
{
    static int on = -1;
    if (on < 0) {
        const char *v = getenv("BIGSCREEN_DEBUG_EDGE_ZONES");
        on = v && strcmp(v, "1") == 0;
    }
    return on;
}

/* The focused row's edge zones, where it has more that way, for the
 * pointer (Windows ticket 47). */
static void edge_zones(home_paint *p, const bs_screen_model *m, const bs_model_section *s, const bs_row_layout *row)
{
    float target = (float)p->scroll_x[slot_of(s)].to;
    for (int dir = -1; dir <= 1; dir += 2) {
        int item = bs_row_edge_item(row, target, (int)s->item_count, dir);
        if (item < 0)
            continue;
        bs_rect zone = bs_row_edge_zone(row, dir);
        bs_hit_edge(m, s, dir, item, zone);
        if (debug_zones()) {
            bs_gfx_rrect(zone, 0, (bs_color){1, 0, 0.8f, 0.35f}, (bs_color){1, 0, 0.8f, 0.35f});
            float x = dir < 0 ? zone.x + zone.w : zone.x;
            bs_gfx_line(x, zone.y, x, zone.y + zone.h, 3, (bs_color){1, 0, 0.8f, 1});
        }
    }
}

enum { WANT_SOON, WANT_VIEW, WANT_NEAR };

/* A card's art: loaded ahead of need (the card about to slide in first),
 * or (in view) asked for in order. */
static void want_card(bs_paint_ctx *ctx, const bs_model_item *item, int how)
{
    bool land = item->card != BS_CARD_POSTER;
    const char *h = land && item->images[BS_IMAGE_FANART] ? item->images[BS_IMAGE_FANART]
                                                           : item->images[BS_IMAGE_POSTER];
    bs_art_variant v = land ? (item->images[BS_IMAGE_FANART] ? BS_ART_LANDSCAPE : BS_ART_BACKDROP) : BS_ART_CARD;
    if (how == WANT_VIEW)
        bs_textures_ask(ctx->textures, h, v);
    else if (how == WANT_NEAR)
        bs_textures_prefetch_near(ctx->textures, h, v);
    else
        bs_textures_prefetch(ctx->textures, h, v);
}

static void draw_row(home_paint *p, bs_paint_ctx *ctx, const bs_screen_model *m, const bs_model_section *s,
                     float title_y)
{
    float alpha = bs_gfx_alpha();
    float ch = card_h(s);
    float card_y = title_y + TITLE_TO_CARD;
    /* A row sliding up under the information area fades out. */
    float fade = (card_y + ch * 0.5f - (ROW_TITLE_Y - 40)) / (ch * 0.5f);
    fade = fade < 0 ? 0 : fade > 1 ? 1 : fade;
    if (fade <= 0 || title_y - ROW_TITLE_SIZE > BS_CANVAS_H)
        return;
    bs_gfx_set_alpha(alpha * fade);
    bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, ROW_TITLE_SIZE, LEFT, title_y, s->title ? s->title : "", BS_COLOR_TEXT);
    float slide = (float)bs_tween_value(&p->scroll_x[slot_of(s)], ctx->now_ms);
    bs_row_layout row = row_layout(s, card_y);
    bs_home_row_plan plan = bs_home_row_plan_for(&row, slide, (int)s->item_count);
    int first = plan.first, last = plan.last;
    if (!plan.draw_cards) {
        /* The cards are wholly below the canvas: heading only, and their
         * art loaded ahead of need so a move Down finds it (US-8). */
        for (int i = first; first >= 0 && i <= last; i++)
            want_card(ctx, &s->items[i], WANT_SOON);
        bs_gfx_set_alpha(alpha);
        return;
    }
    bool directed = bs_textures_directed(ctx->textures);
    int prefetched = 0;
    if (directed) {
        /* The cards in view, asked for from the leading edge. */
        for (int k = 0; first >= 0 && k <= last - first; k++)
            want_card(ctx, &s->items[bs_prefetch_in_view(&p->track[slot_of(s)], first, last, k)], WANT_VIEW);
    }
    for (size_t i = 0; i < s->item_count; i++) {
        const bs_model_item *item = &s->items[i];
        bs_rect r = bs_row_card(&row, (int)i, slide);
        if (r.x >= BS_CANVAS_W) {
            /* Just out of view: load ahead so sliding finds them ready. */
            if (directed)
                break;
            if (prefetched++ < PREFETCH_CARDS)
                want_card(ctx, item, WANT_SOON);
            continue;
        }
        /* A card sliding under the rail's edge fades away, so no sliver is
         * left beside the rail. */
        float out = bs_row_card_alpha(r);
        if (out <= 0)
            continue;
        bs_gfx_set_alpha(alpha * fade * out);
        if (fade >= 0.5f && out >= 0.5f)
            bs_hit_item(m, s, (int)i, bs_row_visible((bs_rect){r.x - CARD_GAP / 2, r.y, r.w + CARD_GAP, r.h}));
        double end = item->card == BS_CARD_POSTER ? bs_card_draw_poster(ctx, item, r, BS_FIT_CARD)
                                                  : bs_card_draw_landscape(ctx, item, r);
        bs_gfx_set_alpha(alpha * fade);
        if (end > p->fade_end)
            p->fade_end = end;
    }
    /* Only the focused row has zones: a first step on another row would
     * slide the rows up from under the pointer. */
    if (fade >= 0.5f && m->focus.section >= 0 && s == &m->sections[m->focus.section])
        edge_zones(p, m, s, &row);
    if (directed && first >= 0) {
        /* Ahead the way the row slides, nearest first, and one behind. */
        int slots[32];
        int n = bs_prefetch_slots(&p->track[slot_of(s)], &REACH, first, last, (int)s->item_count, ctx->now_ms,
                                  slots, 32);
        int near = bs_prefetch_near(&p->track[slot_of(s)], first, last, (int)s->item_count);
        for (int k = 0; k < n; k++)
            want_card(ctx, &s->items[slots[k]], k < near ? WANT_NEAR : WANT_SOON);
    }
    bs_gfx_set_alpha(alpha);
}

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    home_paint *p = state;
    p->fade_end = -1;
    if (is_empty_state(m)) {
        const char *text = m->sections[0].empty_text ? m->sections[0].empty_text : "";
        /* Centred in the space right of the rail's open drawer (the rail
         * holds focus in both empty states), wrapped into short lines. */
        float x = EMPTY_LEFT, w = BS_CONTENT_RIGHT - EMPTY_LEFT;
        bs_text_draw_wrapped(ctx->text, BS_FONT_REGULAR, 42, x, BS_CANVAS_H / 2 - 30, w, 60, 3, BS_ALIGN_CENTER, text,
                             BS_COLOR_TEXT_DIM);
        return;
    }
    bs_backdrop_draw(&p->backdrop, ctx->textures, ctx->now_ms);
    bs_info_layout layout = {
        .x = LEFT,
        .logo_bottom = LOGO_BOTTOM,
        .logo_max_w = LOGO_MAX_W,
        .logo_max_h = LOGO_MAX_H,
        .width = INFO_W,
        .overview_lines = 2,
        .scale = INFO_SCALE,
    };
    bs_info_area_draw(&m->info, &layout, ctx, &p->fade_end);
    if (m->section_count > 8)
        return;

    float title_y[8];
    row_positions(m, title_y);
    float scroll = (float)bs_tween_value(&p->scroll_y, ctx->now_ms);
    float clip_top = ROW_TITLE_Y - ROW_TITLE_SIZE - RING_GAP - RING_GLOW * 2;
    /* The rows' window: from the rail's edge to the screen's right edge. */
    bs_rect window = bs_row_visible((bs_rect){0, clip_top, BS_CANVAS_W, BS_CANVAS_H - clip_top});
    bs_gfx_clip(&window);
    for (size_t i = 0; i < m->section_count; i++)
        draw_row(p, ctx, m, &m->sections[i], title_y[i] - scroll);
    bs_gfx_clip(NULL);
    /* The ring outside the rows' window (ticket 39): the focused card rests
     * at LEFT or one card right of it, so only its glow crosses the rail's
     * edge, and the clip cut it there. The rail is drawn after the screen,
     * so its icons and open drawer still go over it. */
    if (p->have_ring && m->focus.section >= 0) {
        bs_rect r = {(float)bs_tween_value(&p->ring_x, ctx->now_ms) - RING_GAP,
                     (float)bs_tween_value(&p->ring_y, ctx->now_ms) - RING_GAP,
                     (float)bs_tween_value(&p->ring_w, ctx->now_ms) + 2 * RING_GAP,
                     (float)bs_tween_value(&p->ring_h, ctx->now_ms) + 2 * RING_GAP};
        bs_gfx_ring(r, BS_CARD_RADIUS + RING_GAP, RING_WIDTH, RING_GLOW, bs_accent());
    }
}

const bs_painter bs_painter_home = {
    .name = "home",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
};
