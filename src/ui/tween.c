#include "ui/tween.h"

double bs_ease_out_cubic(double t)
{
    if (t <= 0)
        return 0;
    if (t >= 1)
        return 1;
    double u = 1 - t;
    return 1 - u * u * u;
}

void bs_tween_snap(bs_tween *tw, double v) { *tw = (bs_tween){.from = v, .to = v, .t0_ms = 0, .dur_ms = 0}; }

double bs_tween_value(const bs_tween *tw, double now_ms)
{
    if (tw->dur_ms <= 0 || now_ms >= tw->t0_ms + tw->dur_ms)
        return tw->to;
    return tw->from + (tw->to - tw->from) * bs_ease_out_cubic((now_ms - tw->t0_ms) / tw->dur_ms);
}

void bs_tween_retarget(bs_tween *tw, double to, double now_ms, double dur_ms)
{
    if (to == tw->to)
        return;
    tw->from = bs_tween_value(tw, now_ms);
    tw->to = to;
    tw->t0_ms = now_ms;
    tw->dur_ms = dur_ms;
}

bool bs_tween_active(const bs_tween *tw, double now_ms) { return tw->dur_ms > 0 && now_ms < tw->t0_ms + tw->dur_ms; }

double bs_tween_end_ms(const bs_tween *tw) { return tw->t0_ms + tw->dur_ms; }
