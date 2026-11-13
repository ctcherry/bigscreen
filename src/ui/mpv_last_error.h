/*
 * What the Player adapter sends with an end-file as `detail` (ticket 21;
 * the code review's PB-4): the line the core classifies a failure by
 * (core/failure.h).
 *
 * mpv's error-level and warning-level lines are kept apart, each with the
 * time it was read. The detail is the last error-level line, and only
 * when it was read in the BS_MPV_LAST_ERROR_WINDOW_NS before the end:
 * an MKV's harmless index warning at the start, or an error mpv got past
 * an hour ago, must not be attached to an end an hour later. Warnings are
 * never the detail; the adapter logs the last one with the end for
 * diagnosis.
 *
 * Pure, so tests/ui/ can drive it with a fake clock.
 */
#ifndef BS_MPV_LAST_ERROR_H
#define BS_MPV_LAST_ERROR_H

#include <stddef.h>
#include <stdint.h>

/* "The final few seconds" before an end-file. */
#define BS_MPV_LAST_ERROR_WINDOW_NS (5LL * 1000000000LL)

typedef enum bs_mpv_line_level {
    BS_MPV_LINE_ERROR, /* mpv's fatal and error levels */
    BS_MPV_LINE_WARN,
    BS_MPV_LINE_OTHER, /* info and below: not kept */
} bs_mpv_line_level;

typedef struct bs_mpv_last_line {
    char text[256]; /* "[prefix] text"; "" = none */
    int64_t at_ns;
} bs_mpv_last_line;

typedef struct bs_mpv_last_error {
    bs_mpv_last_line error;
    bs_mpv_last_line warning;
} bs_mpv_last_error;

/* Forgets both (at each load). */
void bs_mpv_last_error_reset(bs_mpv_last_error *le);

/* One line mpv logged, read at now_ns: `text` is n bytes, without its
 * newline. An empty line is ignored. */
void bs_mpv_last_error_feed(bs_mpv_last_error *le, bs_mpv_line_level level, const char *prefix, const char *text,
                            size_t n, int64_t now_ns);

/* The detail for an end-file read at now_ns: the last error-level line
 * if it came within the window, else NULL. */
const char *bs_mpv_last_error_detail(const bs_mpv_last_error *le, int64_t now_ns);

/* The last warning-level line since the load (any age), or NULL: for the
 * end-file's log line only. */
const char *bs_mpv_last_error_warning(const bs_mpv_last_error *le);

#endif
