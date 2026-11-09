#include "core/screens/poster_grid.h"

#include "core/tunables.h"

int bs_poster_grid_move(int focus, int count, bs_action action)
{
    const int cols = BS_POSTER_GRID_COLUMNS;
    int col = focus % cols;
    switch (action) {
    case BS_ACTION_LEFT:
        return col > 0 ? focus - 1 : -1;
    case BS_ACTION_RIGHT:
        return col < cols - 1 && focus + 1 < count ? focus + 1 : -1;
    case BS_ACTION_UP:
        return focus >= cols ? focus - cols : -1;
    case BS_ACTION_DOWN:
        if (focus + cols < count)
            return focus + cols;
        /* The last row is short: go to its last poster. */
        return focus / cols < (count - 1) / cols ? count - 1 : -1;
    default:
        return -1;
    }
}
