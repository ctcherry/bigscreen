/*
 * Where the rail's two marks go (rail.c draws them): the accent bar at the
 * current section, and the open rail's focus ring with its fill (ticket
 * 69). Canvas units, placed from the icon column's centre (grid_layout.h).
 *
 * The ring starts BS_RAIL_RING_CLEAR left of the bar, so its stroke, which
 * lies just outside the ring's rect, never touches the bar. When the ring
 * sits on the bar's row the bar shortens to BS_RAIL_BAR_SHORT_H, inside
 * the ring's straight left side, clear of its rounded corners. Elsewhere,
 * and on the closed rail, the bar is its full BS_RAIL_BAR_H.
 *
 * Pure (no SDL or GL), so tests/ui/ can check it.
 */
#ifndef BS_UI_RAIL_LAYOUT_H
#define BS_UI_RAIL_LAYOUT_H

#include <stdbool.h>

#include "ui/grid_layout.h"

#define BS_RAIL_ICON_CX BS_SIDE_CX
#define BS_RAIL_PITCH 104.0f                      /* from one entry's centre to the next */
#define BS_RAIL_BAR_X (BS_RAIL_ICON_CX - 34.0f)   /* the current-section bar, left of the icon */
#define BS_RAIL_BAR_W 5.0f
#define BS_RAIL_BAR_H 64.0f
#define BS_RAIL_BAR_SHORT_H 32.0f                 /* with the ring on its row */
#define BS_RAIL_ROW_X (BS_RAIL_BAR_X - 2.0f)      /* an open row: its hit area and the drawer's width */
#define BS_RAIL_ROW_W 276.0f
#define BS_RAIL_ROW_H 76.0f
#define BS_RAIL_RING_CLEAR 10.0f                  /* from the ring's inner edge to the bar */
#define BS_RAIL_RING_X (BS_RAIL_BAR_X - BS_RAIL_RING_CLEAR)
#define BS_RAIL_RING_W (BS_RAIL_ROW_X + BS_RAIL_ROW_W - BS_RAIL_RING_X) /* same right edge as the row */
#define BS_RAIL_RING_RADIUS 18.0f
#define BS_RAIL_RING_WIDTH 3.5f
#define BS_RAIL_RING_GLOW 8.0f

typedef struct bs_rail_marks {
    bs_rect bar;
    bs_rect ring; /* the ring goes round it, the fill covers it */
    bool ring_shown;
} bs_rail_marks;

/* The marks at one moment: bar_cy and ring_cy are the centres of the
 * current row and the focused row (each mid-slide while it tweens),
 * `focused` whether the rail has focus, `open` 0 (collapsed) .. 1 (open).
 * The bar shortens as the ring comes onto its row and the drawer opens,
 * so it follows those tweens with no state of its own. */
bs_rail_marks bs_rail_marks_at(float bar_cy, float ring_cy, bool focused, float open);

#endif
