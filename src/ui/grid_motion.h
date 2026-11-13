/*
 * The Movies and Series grids' motion: the focus ring sliding between
 * cards and the grid scrolling under it (screens/movies_grid.c draws them).
 * Both tween to where the focused card rests, over BS_FOCUS_SLIDE_MS from
 * the same moment, so mid-slide the ring can sit between two rows, but
 * once every tween has ended the ring is exactly on the focused card and
 * the scroll is bs_grid_scroll_for_focus (ticket 63), or, with focus
 * moved by the pointer, bs_grid_scroll_for_pointer's (US-2).
 *
 * Pure (no SDL or GL), so tests can drive it with the core's focus and a
 * fake clock.
 */
#ifndef BS_UI_GRID_MOTION_H
#define BS_UI_GRID_MOTION_H

#include <stdbool.h>

#include "ui/grid_layout.h"
#include "ui/tween.h"

typedef struct bs_grid_motion {
    bs_grid_layout layout;
    int focus;               /* -1 = none */
    int last_focus;          /* the last poster focused: keeps the scroll while focus is elsewhere */
    bs_tween ring_x, ring_y; /* content space, top-left of the focused card */
    bs_tween scroll;
} bs_grid_motion;

/* A new Screen Model: `focus` is the focused poster, or -1 when focus is
 * elsewhere (the header, the letter strip, the rail); `entered` when the
 * grid has just come up; `by_pointer` the model's focus_by_pointer (the
 * scroll then follows bs_grid_scroll_for_pointer from where it is heading,
 * so hovering never scrolls the grid from under the pointer; US-2). Snaps
 * when focus comes from elsewhere, else slides. Returns the scroll it
 * heads for. */
float bs_grid_motion_update(bs_grid_motion *gm, int columns, int focus, int count, double now_ms, bool entered,
                            bool by_pointer);
float bs_grid_motion_scroll(const bs_grid_motion *gm, double now_ms);
/* The rect the ring goes round (before its gap) on the canvas at now_ms:
 * the focused card's once the slide is over. */
bs_rect bs_grid_motion_ring(const bs_grid_motion *gm, double now_ms);
/* When the slide ends, or -1 when nothing moves at now_ms. */
double bs_grid_motion_end(const bs_grid_motion *gm, double now_ms);

#endif
