/*
 * Presentation tweens: time-based, ease-out cubic, retargeting from the
 * current value when a new target arrives mid-flight (wayfinder 12). Times
 * are monotonic milliseconds from the platform loop's clock, so a tween keeps
 * running while the output is stalled and the screen comes back at the end
 * state (ADR 0004 amendment).
 *
 * Pure math: no SDL or GL, so tests/ui/ can check it directly.
 */
#ifndef BS_UI_TWEEN_H
#define BS_UI_TWEEN_H

#include <stdbool.h>

/* Focus outline slide and the grid scroll that goes with it. */
#define BS_FOCUS_SLIDE_MS 120.0

typedef struct bs_tween {
    double from;
    double to;
    double t0_ms;
    double dur_ms; /* 0 = already at `to` */
} bs_tween;

double bs_ease_out_cubic(double t);

/* Jumps straight to v, with nothing animating. */
void bs_tween_snap(bs_tween *tw, double v);
/* Animates from the current value to `to` over dur_ms starting at now.
 * Retargeting to the value it is already heading for changes nothing, so
 * the clock isn't restarted by a model rebuild that moved nothing. */
void bs_tween_retarget(bs_tween *tw, double to, double now_ms, double dur_ms);
double bs_tween_value(const bs_tween *tw, double now_ms);
bool bs_tween_active(const bs_tween *tw, double now_ms);
/* When it reaches `to` (t0 + dur). */
double bs_tween_end_ms(const bs_tween *tw);

#endif
