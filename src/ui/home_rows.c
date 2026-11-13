#include "ui/home_rows.h"

bs_home_row_plan bs_home_row_plan_for(const bs_row_layout *row, float slide, int count)
{
    bs_home_row_plan p = {.draw_cards = row->top < BS_CANVAS_H, .first = -1, .last = -1};
    for (int i = 0; i < count; i++) {
        bs_rect r = bs_row_card(row, i, slide);
        if (r.x >= BS_CANVAS_W)
            break;
        if (bs_row_card_alpha(r) <= 0)
            continue;
        if (p.first < 0)
            p.first = i;
        p.last = i;
    }
    return p;
}
