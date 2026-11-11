/*
 * Watch State rules for playback: the pure part of the Library Rules that
 * the Playback Controller (core/playback.h) applies while a Movie (later an
 * Episode) plays. Positions and durations are ms from the start of the
 * file; a duration <= 0 is unknown.
 *
 *   - A Resume Point is kept only from the smaller of 2 min or 5% of the
 *     duration (2 min while the duration is unknown); below that, saving
 *     clears it instead.
 *   - Watched once the position passes the watched threshold (config,
 *     percent), by mpv's percent-pos or by position over duration.
 *   - Resume starts 5 s before the Resume Point; Play from start at 0.
 */
#ifndef BS_WATCH_RULES_H
#define BS_WATCH_RULES_H

#include <stdbool.h>
#include <stdint.h>

/* The smallest position kept as a Resume Point. */
int64_t bs_watch_resume_minimum_ms(int64_t duration_ms);
/* Is `position_ms` far enough in to be saved as the Resume Point? */
bool bs_watch_keeps_resume_point(int64_t position_ms, int64_t duration_ms);
/* Has playback passed `threshold_pct`? `percent_pos` < 0 = unknown;
 * `position_ms` < 0 = unknown. */
bool bs_watch_passed_threshold(int64_t position_ms, int64_t duration_ms, double percent_pos, double threshold_pct);
/* Where playback starts, given the Resume Point (0 = none): BS_RESUME_REWIND_MS
 * (5 s) before it, on purpose, so the viewer sees the moment they left. */
int64_t bs_watch_start_ms(int64_t resume_ms, bool from_start);

#endif
