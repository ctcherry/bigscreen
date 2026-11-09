/* Focus movement shared by the poster grids (Movies, Series). */
#ifndef BS_SCREENS_POSTER_GRID_H
#define BS_SCREENS_POSTER_GRID_H

#include "core/action.h"

/* The index focus moves to in a grid of `count` items, BS_POSTER_GRID_COLUMNS
 * a row, or -1 at an edge (never wrapping). Down from a row whose cell
 * below is empty lands on the last item of the short last row. */
int bs_poster_grid_move(int focus, int count, bs_action action);

#endif
