/*
 * What Home does with a row (US-8): the cards in view across, and whether
 * they are drawn at all. A row whose cards are wholly below the canvas (the
 * row two below the focused one, under two landscape rows) shows only its
 * heading; its cards' art is prefetched, not asked for as visible, so it
 * does not compete with the cards on screen, and is loaded when a move
 * Down brings the row up.
 *
 * Pure (no SDL or GL), so tests/ui/ can check it.
 */
#ifndef BS_UI_HOME_ROWS_H
#define BS_UI_HOME_ROWS_H

#include <stdbool.h>

#include "ui/grid_layout.h"

typedef struct bs_home_row_plan {
    bool draw_cards; /* false: the cards are wholly below the canvas; heading only */
    int first, last; /* the cards in view across at this slide; -1, -1 for none */
} bs_home_row_plan;

/* Row `row` (its cards' top at row->top) slid by `slide`, of `count`
 * cards. */
bs_home_row_plan bs_home_row_plan_for(const bs_row_layout *row, float slide, int count);

#endif
