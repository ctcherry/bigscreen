/*
 * The one monotonic clock (XC-14): nanoseconds from an origin fixed for
 * the process, never going back. Everything that measures time or sets a
 * deadline outside the core reads it: the Clock port's monotonic_ms
 * (platform/clock_*.c), the loop's bs_mono_ms (ui/mono.h), the Display
 * adapter and library, the Player adapter and the art timings. So the
 * core's deadlines (from the Clock port) and the loop's times compare
 * directly on every OS, by construction rather than by a third-party
 * library's choice of clock.
 *
 * mono_posix.c: CLOCK_MONOTONIC, the clock Wayland's presentation times
 * are given on (ui/pacer_linux.c compares them with bs_mono_ms).
 * mono_win32.c: QueryPerformanceCounter.
 *
 * Plain C, like the rest of src/osfile/, so the Supervisor and the display
 * library can link it.
 */
#ifndef BS_OSFILE_MONO_H
#define BS_OSFILE_MONO_H

#include <stdint.h>

int64_t bs_mono_ns(void);

#endif
