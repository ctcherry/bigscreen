/*
 * The keys overlay's layout (help_overlay.c), pure (no SDL or GL) so
 * tests/ui/ checks it; the painter draws. Canvas units (grid_layout.h),
 * the same at 1080p and 4K.
 *
 * Two columns between BS_CONTENT_LEFT and BS_CONTENT_RIGHT: navigation on
 * the left, playback then the app on the right; the footer (how it closes)
 * on one line below them, and on the footer's baseline, right-aligned at
 * BS_CONTENT_RIGHT, the build line (ticket 164): small and dim, inside the
 * safe area so a TV that overscans can't crop it.
 */
#ifndef BS_UI_HELP_LAYOUT_H
#define BS_UI_HELP_LAYOUT_H

#include <stdbool.h>
#include <stddef.h>

#include "ui/grid_layout.h"

#define BS_HELP_TITLE_SIZE 64.0f
#define BS_HELP_TITLE_Y 150.0f
#define BS_HELP_NOTE_SIZE 30.0f
#define BS_HELP_NOTE_Y 206.0f
#define BS_HELP_COLUMNS_Y 290.0f /* the first group heading's baseline */
#define BS_HELP_COLUMN_GAP 100.0f
#define BS_HELP_HEADING_SIZE 34.0f
#define BS_HELP_HEADING_GAP 30.0f /* heading baseline to the first row's top */
#define BS_HELP_GROUP_GAP 44.0f   /* between groups in a column */
#define BS_HELP_ROW_H 58.0f
#define BS_HELP_FOOTER_SIZE 28.0f
#define BS_HELP_FOOTER_Y (BS_CANVAS_H - BS_SAFE_Y - 30.0f)
/* The build line: its size, and the least clear gap between the footer's
 * text and it. It shares the footer's baseline. */
#define BS_HELP_VERSION_SIZE 20.0f
#define BS_HELP_VERSION_GAP 40.0f
/* Inter's line extent (hhea), in ems: no glyph inks above the ascent or
 * below the descent, so a line on baseline b at size s spans
 * [b - s * ASCENT, b + s * DESCENT]. */
#define BS_HELP_INK_ASCENT 0.97f
#define BS_HELP_INK_DESCENT 0.25f

/* A column's width. */
float bs_help_column_w(void);
/* The baseline of the right column's second heading (the app's), below
 * `playback_rows` rows. */
float bs_help_app_heading_y(size_t playback_rows);
/* The lowest key row's bottom in either column. */
float bs_help_rows_bottom(size_t navigation_rows, size_t playback_rows, size_t app_rows);

/* Where the build line goes: a line `width` wide (bs_text_width at
 * BS_HELP_VERSION_SIZE), ending at BS_CONTENT_RIGHT on the footer's
 * baseline, beside a footer `footer_w` wide (bs_text_width at
 * BS_HELP_FOOTER_SIZE) drawn from BS_CONTENT_LEFT. `rect` is its whole line
 * extent; `fits` is whether at least BS_HELP_VERSION_GAP stays clear
 * between the two. The painter leaves the line out when it doesn't (a
 * [keys] remap long enough to stretch the footer): it never wraps it or
 * moves the footer. */
typedef struct bs_help_version_place {
    float x, baseline;
    bs_rect rect;
    bool fits;
} bs_help_version_place;

bs_help_version_place bs_help_version_place_for(float width, float footer_w);

#endif
