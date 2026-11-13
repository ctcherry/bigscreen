/* The poster grids' focus ring and scroll; see grid_motion.h. */
#include "ui/grid_motion.h"

#include <stddef.h>

float bs_grid_motion_update(bs_grid_motion *gm, int columns, int focus, int count, double now_ms, bool entered,
                            bool by_pointer)
{
    gm->layout = bs_grid_layout_posters(columns > 0 ? columns : 7);
    if (focus >= 0)
        gm->last_focus = focus;
    else if (entered || gm->last_focus >= count)
        gm->last_focus = count > 0 ? (entered ? 0 : count - 1) : 0;
    int keep = focus >= 0 ? focus : gm->last_focus;
    float scroll = by_pointer && !entered ? bs_grid_scroll_for_pointer(&gm->layout, keep, count, (float)gm->scroll.to)
                                          : bs_grid_scroll_for_focus(&gm->layout, keep, count);
    bs_rect cell = bs_grid_cell(&gm->layout, focus < 0 ? 0 : focus);
    bool snap = entered || gm->focus < 0 || focus < 0;
    gm->focus = focus;
    if (snap) {
        bs_tween_snap(&gm->ring_x, cell.x);
        bs_tween_snap(&gm->ring_y, cell.y);
        bs_tween_snap(&gm->scroll, scroll);
    } else {
        bs_tween_retarget(&gm->ring_x, cell.x, now_ms, BS_FOCUS_SLIDE_MS);
        bs_tween_retarget(&gm->ring_y, cell.y, now_ms, BS_FOCUS_SLIDE_MS);
        bs_tween_retarget(&gm->scroll, scroll, now_ms, BS_FOCUS_SLIDE_MS);
    }
    return scroll;
}

float bs_grid_motion_scroll(const bs_grid_motion *gm, double now_ms)
{
    return (float)bs_tween_value(&gm->scroll, now_ms);
}

bs_rect bs_grid_motion_ring(const bs_grid_motion *gm, double now_ms)
{
    return (bs_rect){(float)bs_tween_value(&gm->ring_x, now_ms),
                     (float)bs_tween_value(&gm->ring_y, now_ms) - bs_grid_motion_scroll(gm, now_ms),
                     gm->layout.card_w, gm->layout.card_h};
}

double bs_grid_motion_end(const bs_grid_motion *gm, double now_ms)
{
    const bs_tween *tw[] = {&gm->ring_x, &gm->ring_y, &gm->scroll};
    double end = -1;
    for (size_t i = 0; i < sizeof tw / sizeof tw[0]; i++)
        if (bs_tween_active(tw[i], now_ms) && bs_tween_end_ms(tw[i]) > end)
            end = bs_tween_end_ms(tw[i]);
    return end;
}
