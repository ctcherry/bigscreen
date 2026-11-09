/*
 * Pure layout math for the renderer, in logical 1920x1080 units ("the
 * canvas"). The canvas is scaled to the window's pixel size, so every number
 * here is the same at 1080p and 4K.
 *
 * No SDL or GL, so tests/ui/ can check it directly.
 */
#ifndef BS_UI_GRID_LAYOUT_H
#define BS_UI_GRID_LAYOUT_H

#define BS_CANVAS_W 1920.0f
#define BS_CANVAS_H 1080.0f
/* 5% overscan-safe margins. */
#define BS_SAFE_X 96.0f
#define BS_SAFE_Y 54.0f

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

bs_grid_layout bs_grid_layout_posters(int columns);
/* The same, narrowed to leave BS_GRID_STRIP_W on the right for the grids'
 * enlarged letter strip (ticket 19). */
bs_grid_layout bs_grid_layout_posters_with_strip(int columns);
#define BS_GRID_STRIP_W 112.0f
bs_rect bs_grid_cell(const bs_grid_layout *g, int index);
float bs_grid_row_pitch(const bs_grid_layout *g);
/* The scroll that keeps `focus` in view: the focused row is the second
 * visible row once past the first (one row of context above), clamped so
 * the last row never scrolls further up than the bottom of the view. */
float bs_grid_scroll_for_focus(const bs_grid_layout *g, int focus, int count);
/* Rows [first, last] that touch the canvas at this scroll; last < first
 * when there are none. `pad` widens the window (for the focus glow). */
void bs_grid_visible_rows(const bs_grid_layout *g, float scroll, int count, float pad, int *first, int *last);

#endif
