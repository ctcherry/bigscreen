#include "ui/rail_layout.h"

#include <math.h>

bs_rail_marks bs_rail_marks_at(float bar_cy, float ring_cy, bool focused, float open)
{
    bs_rail_marks m = {0};
    m.ring_shown = focused && open > 0.001f;
    m.ring = (bs_rect){BS_RAIL_RING_X, ring_cy - BS_RAIL_ROW_H / 2, BS_RAIL_RING_W, BS_RAIL_ROW_H};

    /* How much the ring sits on the bar's row: 1 on it, 0 a row away,
     * times the drawer's openness. */
    float on = 0;
    if (m.ring_shown) {
        float k = 1 - fabsf(ring_cy - bar_cy) / BS_RAIL_PITCH;
        on = open * (k < 0 ? 0 : k > 1 ? 1 : k);
    }
    float h = BS_RAIL_BAR_H + (BS_RAIL_BAR_SHORT_H - BS_RAIL_BAR_H) * on;
    m.bar = (bs_rect){BS_RAIL_BAR_X, bar_cy - h / 2, BS_RAIL_BAR_W, h};
    return m;
}
