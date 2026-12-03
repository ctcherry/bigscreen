/*
 * Refresh-rate rules for the Display Mode Switcher (spec module 14): pure
 * functions the Playback Controller (core/playback_switch.c) applies when a
 * file has loaded. Rates are in Hz; a frame rate <= 0 is unknown.
 *
 *   - A display shows content smoothly when its rate is a whole multiple
 *     (1x to 5x) of the frame rate, within 0.05% (so 23.976 and 24 differ,
 *     as do 59.94 and 60).
 *   - Otherwise the switch goes to the best match among 23.976, 24, 25,
 *     29.97, 50, 59.94 and 60 (the spec's six plus the desktop's 60, so 30
 *     and 60 fps content gets 60): the smallest whole multiple within
 *     0.05%, else (a noisy estimated-vf-fps) the nearest rate within 0.5%.
 *     Nothing within 0.5% (variable or odd frame rates): no switch.
 *   - A rate the Display has no mode at (the Display port refuses it) is
 *     skipped for the next that also plays the content evenly: 50 for 25,
 *     59.94 for 29.97 (PB-8). A noisy estimate has no next rate.
 *   - The re-lock hold after the compositor's applied() depends on the
 *     direction (wayfinder 15): between 59.94 and 60, relock_delay_59_60;
 *     back to 59.94/60, relock_delay_60; anything else (into a film rate),
 *     relock_delay_film. When the Display's HDR changes as well, the hold
 *     is at least relock_delay_hdr (the TV changes picture mode and the AVR
 *     re-locks its audio; ticket 03). All come from the config.
 */
#ifndef BS_DISPLAY_RULES_H
#define BS_DISPLAY_RULES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/config.h"

bool bs_display_rate_matches(double display_hz, double content_fps);
/* The rate to switch to, or 0 to stay: it already matches, the frame rate
 * is unknown, or no rate fits. */
double bs_display_switch_target(double display_hz, double content_fps);
/* As bs_display_switch_target, skipping the `refused` rates (asked for,
 * and the Display has no such mode): the next candidate, or 0. */
double bs_display_switch_target_except(double display_hz, double content_fps, const double *refused,
                                       size_t refused_count);
/* How long the TV/AVR needs after a change from `from_hz` to `to_hz`. */
int64_t bs_display_relock_delay_ms(double from_hz, double to_hz, const bs_playback_config *config);
/* The longest of the three re-lock holds the config sets: what a check
 * after any switch must wait past. */
int64_t bs_display_longest_relock_ms(const bs_playback_config *config);

#endif
