/*
 * Pacing arithmetic for pacer_win32.c (ADR 0004 on Windows): whether a
 * SwapBuffers call already waited for a vblank, so the DwmFlush after it
 * would be a second wait. Pure, so tests/ui/ runs it on every OS.
 */
#ifndef BS_UI_PACE_RULES_H
#define BS_UI_PACE_RULES_H

#include <stdbool.h>
#include <stdint.h>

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

#endif
