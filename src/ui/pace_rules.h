/*
 * Pacing arithmetic for pacer_win32.c (ADR 0004 on Windows): whether a
 * SwapBuffers call already waited for a vblank, so the DwmFlush after it
 * would be a second wait. Pure, so tests/ui/ runs it on every OS.
 */
#ifndef BS_UI_PACE_RULES_H
#define BS_UI_PACE_RULES_H

#include <stdbool.h>
#include <stdint.h>

/* The Wayland pacer's stall rule (ADR 0004; pacer.h): a frame callback
 * unanswered this long means the output isn't presenting, and drawing
 * stops; while stalled the loop wakes this often to see whether it
 * presents again (loop_rules.h). */
#define BS_PACE_STALL_MS 100.0
#define BS_PACE_STALLED_POLL_MS 250.0

/* True when a vblank fell after `start` and at or before `end` (one clock,
 * e.g. QueryPerformanceCounter ticks). The vblanks are `vblank` (any one
 * of them, earlier or later) plus whole `period`s. False for an unknown
 * period (<= 0) or an empty span. */
bool bs_pace_swap_spans_vblank(int64_t start, int64_t end, int64_t vblank, int64_t period);

/* Whether to skip the DwmFlush after this swap: only when this swap and
 * the one before both spanned a vblank. A driver that waits in SwapBuffers
 * spans one every frame; a quick swap that happens to straddle one (about
 * swap time over period of them) mustn't skip, or the next frame starts
 * early and is queued. `prev` carries the last swap's answer. */
bool bs_pace_skip_flush(bool *prev, bool spanned);

/* The vsync lie (research #7, after CUI's app loop): a driver setting can
 * force vsync off, or a sleeping TV make DwmFlush return at once, and the
 * loop then draws as fast as the GPU goes. The loop feeds every swap's
 * interval from the one before when the frames ran back to back (-1 when
 * not); two windows of BS_PACE_LIE_FRAMES such frames in a row, each
 * faster on average than BS_PACE_LIE_RATIO times the refresh rate, mean
 * the swap isn't waiting. Logged, once per run of them. */
#define BS_PACE_LIE_FRAMES 20
#define BS_PACE_LIE_RATIO 1.3
typedef struct bs_pace_lie {
    int n;         /* back-to-back intervals in this window */
    double sum;    /* their total, ms */
    int fast;      /* fast windows in a row */
    bool reported; /* this run of fast windows has been reported */
} bs_pace_lie;
/* True once when the lie is seen; `period_ms` is the refresh period. */
bool bs_pace_lie_feed(bs_pace_lie *l, double interval_ms, double period_ms);

/* While the lie is on (reported, and no window of normal intervals since),
 * how long to sleep after a swap so frames go out one refresh period apart:
 * `period_ms` minus `since_ms`, the time from the previous swap's return
 * to this one's (the loop's own earlier sleep not counted; -1 when the
 * frames weren't back to back). 0 when the lie is off, the period unknown
 * or the frame already took that long. The loop feeds bs_pace_lie_feed the
 * same unpaced interval, so the lie stays on while the swap really doesn't
 * wait and ends after one window of intervals at the refresh rate. */
double bs_pace_lie_sleep_ms(const bs_pace_lie *l, double since_ms, double period_ms);

#endif
