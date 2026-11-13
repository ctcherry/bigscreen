/*
 * Pure layout math for the renderer, in logical 1920x1080 units ("the
 * canvas"). The canvas is scaled to the window's pixel size, so every number
 * here is the same at 1080p and 4K.
 *
 * No SDL or GL, so tests/ui/ can check it directly.
 */
#ifndef BS_UI_GRID_LAYOUT_H
#define BS_UI_GRID_LAYOUT_H

#include "ui/info_extent.h"

#define BS_CANVAS_W 1920.0f
#define BS_CANVAS_H 1080.0f
/* 5% overscan-safe margins: text, buttons and chrome stay inside them.
 * Card rows run past the right one to the canvas's edge (ticket 31).
 * Across, every page now places its content from BS_CONTENT_LEFT and
 * BS_CONTENT_RIGHT (below), which sit inside BS_SAFE_X. */
#define BS_SAFE_X 96.0f
#define BS_SAFE_Y 54.0f

/* The side columns (ticket 29): the rail's icons down the left edge and
 * the grids' letter strip down the right, mirror images of each other.
 * The Household's displays don't crop, so both sit outside the safe margin,
 * near the edges. These three numbers place them and the content between:
 *   BS_SIDE_CX     a column's centre, from its edge of the canvas
 *   BS_SIDE_HALF_W half a column's width (the strip's pill, the rail's
 *                  collapsed hit strip)
 *   BS_SIDE_GAP    from a column's inner edge to the content beside it
 * The rail draws its bar, ring and labels from BS_SIDE_CX (rail.c,
 * rail_layout.h). */
#define BS_SIDE_CX 64.0f
#define BS_SIDE_HALF_W 38.0f
#define BS_SIDE_GAP 28.0f
#define BS_SIDE_EDGE (BS_SIDE_CX + BS_SIDE_HALF_W) /* a column's inner edge */
/* Content's left edge, beside the rail, on every page: the grids, Home,
 * the Movie and Series pages, Search, Notices, the Error page and the
 * playback overlay. The right edge is its mirror, beside the grids' letter
 * strip; text blocks, lists and toasts end there. */
#define BS_CONTENT_LEFT (BS_SIDE_EDGE + BS_SIDE_GAP)
#define BS_CONTENT_RIGHT (BS_CANVAS_W - BS_CONTENT_LEFT)

/* The focus ring (Home, Search): its gap from the card, its width and its
 * glow. The ring and the bright part of its glow reach BS_FOCUS_OUTSET
 * past a card's edge (the room layout leaves for them). */
#define BS_RING_GAP 5.0f
#define BS_RING_WIDTH 4.0f
#define BS_RING_GLOW 10.0f
#define BS_FOCUS_OUTSET (BS_RING_GAP + BS_RING_WIDTH + BS_RING_GLOW)
/* How far a ring `width` wide with a `glow` (bs_gfx_ring) reaches past its
 * rect: the glow's tail fades out at three times `glow`. */
#define BS_RING_REACH(width, glow) ((width) + 3.0f * (glow))
/* The whole reach of the focus ring past an item's edge, the glow's tail
 * included (ticket 39). A clip that holds a focused item grows by this,
 * or the ring is drawn outside the clip, so its glow is never cut. Every
 * page's ring (gap 5, width 4, glow 10) reaches this far. */
#define BS_FOCUS_REACH (BS_RING_GAP + BS_RING_REACH(BS_RING_WIDTH, BS_RING_GLOW))
/* Home's heading baseline to its cards' tops: the clear space a card gets
 * below the text above it. */
#define BS_TITLE_TO_CARD 30.0f
/* Search (ticket 38): the information area's logo line and overview length,
 * and the results' top below them: the worst case's lowest ink, then the
 * focus ring and glow, then BS_TITLE_TO_CARD clear. */
#define BS_SEARCH_LOGO_BOTTOM 210.0f
#define BS_SEARCH_OVERVIEW_LINES 2
#define BS_SEARCH_RESULTS_TOP \
    (BS_INFO_OVERVIEW_BOTTOM(BS_SEARCH_LOGO_BOTTOM, BS_SEARCH_OVERVIEW_LINES) + BS_FOCUS_OUTSET + BS_TITLE_TO_CARD)

typedef struct bs_rect {
    float x, y, w, h;
} bs_rect;

/* Canvas -> pixels: uniform scale, centred (letterboxed if the aspect isn't
 * 16:9). pixel = canvas * scale + offset. */
typedef struct bs_view {
    float scale;
    float off_x, off_y;
} bs_view;

bs_view bs_view_fit(int fb_w, int fb_h);

/* Full bleed (ticket 30). The canvas is letterboxed, but the window has no
 * bands: a full-screen layer (the backdrop, a scrim, a dim) runs on to the
 * window's edges.
 *
 * bs_view_bleed: canvas rect r in window pixels, with each side that
 * reaches the canvas's edge (x <= 0, y <= 0, x + w >= BS_CANVAS_W,
 * y + h >= BS_CANVAS_H) moved out to `margin` pixels past the window's
 * edge. The other sides are where bs_view_fit puts them. */
bs_rect bs_view_bleed(bs_view v, int fb_w, int fb_h, bs_rect r, float margin);

/* An image img_w x img_h scaled, keeping its aspect, to the smallest rect
 * that covers `dst`, centred on it (what's outside dst is cropped). A
 * degenerate image or dst gives dst. */
bs_rect bs_cover_rect(float img_w, float img_h, bs_rect dst);

/* r grown by d on every side: a clip around focusable items, grown by
 * BS_FOCUS_REACH, holds their ring and glow whole (ticket 39). */
bs_rect bs_rect_outset(bs_rect r, float d);

/* A poster grid. Cells are in content space (scroll 0); the screen position
 * is y - scroll. Rows below the view are drawn partly, as in the visual
 * reference, so the Household can see there is more. */
typedef struct bs_grid_layout {
    int columns;
    float left, top;    /* first cell's top-left on the canvas */
    float card_w, card_h;
    float gap_x, gap_y;
    float view_bottom;  /* canvas y the focused row must stay above */
    float title_x, title_baseline; /* section heading ("Movies") */
} bs_grid_layout;

/* A scrolling list's or grid's clip (ticket 62): everything from the line
 * where its first row rests (`rest_top`) down to the canvas's bottom, so
 * rows scrolling up are cut there and the margin above (between the
 * heading and the first row) stays clear at all times. `reach` is room
 * above that line for the first row's focus glow (BS_FOCUS_REACH for the
 * ring, 0 for the cards): it is whole at rest (scroll 0) and slides away
 * with the first row as the list scrolls, gone once scroll >= reach, so
 * the glow never pops and nothing is drawn in the margin mid-scroll. */
bs_rect bs_scroll_clip(float rest_top, float scroll, float reach);

/* Columns across [BS_CONTENT_LEFT, BS_CONTENT_RIGHT]: between the rail and
 * the letter strip (ticket 19), the same gap from each. */
bs_grid_layout bs_grid_layout_posters(int columns);
bs_rect bs_grid_cell(const bs_grid_layout *g, int index);
float bs_grid_row_pitch(const bs_grid_layout *g);
/* The scroll that keeps `focus` in view: the focused row is the second
 * visible row once past the first (one row of context above), clamped so
 * the last row never scrolls further up than the bottom of the view. */
float bs_grid_scroll_for_focus(const bs_grid_layout *g, int focus, int count);
/* The same with focus moved by the pointer (US-2; the model's
 * focus_by_pointer): hovering a card must not scroll the grid from under
 * the pointer. The grid keeps `current` (the scroll it is heading for)
 * while the focused row is wholly shown there, between the first row's
 * resting top (the clip line) and the canvas's bottom; else it scrolls the
 * least that shows the row whole (so it may rest between rows), within the
 * same clamps. Whatever part of the row the pointer was over is then still
 * on that row. `focus` -1 keeps `current`. bs_row_slide_for_pointer's
 * rule, turned vertical. */
float bs_grid_scroll_for_pointer(const bs_grid_layout *g, int focus, int count, float current);
/* Rows [first, last] that touch the canvas at this scroll; last < first
 * when there are none. `pad` widens the window (for the focus glow). */
void bs_grid_visible_rows(const bs_grid_layout *g, float scroll, int count, float pad, int *first, int *last);

/* A horizontal card row (Home's rows; ticket 31). The first card rests at
 * the text margin (`left`); the row runs on to the canvas's right edge, so
 * a card cut by the edge shows there is more. Sliding left, cards pass
 * under the left area and are clipped at the rail's edge
 * (BS_ROW_CLIP_LEFT), fading out as the last of them goes under it, so no
 * sliver is left beside the rail. */
#define BS_ROW_CLIP_LEFT BS_SIDE_EDGE /* clear of the collapsed rail's icons (rail.c) */
typedef struct bs_row_layout {
    float left, top; /* the first card's top-left at slide 0 */
    float card_w, card_h;
    float gap;
} bs_row_layout;

/* How far the row slides for `focus`: none for the first two cards, then
 * enough to keep the focused card second. */
float bs_row_slide_for_focus(const bs_row_layout *r, int focus);
/* Card `index` on the canvas at this slide (unclipped). */
bs_rect bs_row_card(const bs_row_layout *r, int index, float slide);
/* The card's opacity where it is: 1 while at least half of it shows right
 * of the rail's edge, fading to 0 as it goes under that edge; 0 once it is
 * wholly off the canvas. A card cut by the right edge stays whole. */
float bs_row_card_alpha(bs_rect card);
/* `r` cut to the row's window across, [BS_ROW_CLIP_LEFT, BS_CANVAS_W] (the
 * clip, and where the pointer finds a card). w <= 0 when none of it shows. */
bs_rect bs_row_visible(bs_rect r);

/* The mouse on a row (Windows ticket 47). Hovering a card moves focus but
 * must not slide the row from under the pointer, so with focus moved by
 * the pointer the row keeps `current` (its slide now, a whole number of
 * cards) while the focused card is wholly in view, else slides the least
 * whole number of cards that brings it in. */
float bs_row_slide_for_pointer(const bs_row_layout *r, int focus, float current);
/* The card a step of the edge scroll brings into view at this slide: dir
 * -1 the one just gone under the left area, +1 the first not wholly in
 * view on the right. -1 when there is none (the zone is then left out). */
int bs_row_edge_item(const bs_row_layout *r, float slide, int count, int dir);
/* The edge zone at the row's left end (dir -1: from the rail's edge) or
 * right end (+1: the canvas's edge), BS_EDGE_ZONE_W wide, as tall as the
 * cards. */
bs_rect bs_row_edge_zone(const bs_row_layout *r, int dir);

#endif
