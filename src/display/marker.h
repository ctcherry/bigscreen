/*
 * The display-mode marker (ADR 0006): before every refresh-rate switch the
 * app writes the mode the display had before the first one, and deletes
 * the marker once that mode is back. Whoever finds it left over puts that
 * mode back: the supervisor after the app exits (ticket 11), and the app
 * at startup, as a backstop for when the supervisor itself was killed.
 *
 * It lives at <cache dir>/display-mode (the cache dir is
 * $XDG_CACHE_HOME/bigscreen, the same folder inside the Flatpak as on the
 * host). The format is a few key=value lines, unknown keys ignored:
 *
 *     # bigscreen: the display mode to put back (ADR 0006)
 *     version=1
 *     output=HDMI-A-2
 *     width=3840
 *     height=2160
 *     refresh_mhz=60000
 *
 * Plain C over libc and display.h, like the rest of src/display/.
 */
#ifndef BS_DISPLAY_MARKER_H
#define BS_DISPLAY_MARKER_H

#include <stddef.h>
#include <stdint.h>

#include "display/display.h"

#define BS_DISPLAY_MARKER_FILE "display-mode"

typedef struct bs_display_marker {
    char output[BS_DISPLAY_NAME_MAX]; /* "" = the default output */
    int32_t width;
    int32_t height;
    int32_t refresh_mhz;
} bs_display_marker;

/* <cache_dir>/display-mode, malloc'd. */
char *bs_display_marker_path(const char *cache_dir);

/* The text above; malloc'd. */
char *bs_display_marker_format(const bs_display_marker *m);
/* 0, or EINVAL when the text isn't a version-1 marker with a whole mode. */
int bs_display_marker_parse(const char *text, bs_display_marker *out);

/* Atomically and durably (osfile.h's replace, synced). 0 or an errno value. */
int bs_display_marker_write(const char *path, const bs_display_marker *m);
/* 0, ENOENT when there is none, EINVAL when it is unreadable as a marker,
 * or another errno value. */
int bs_display_marker_read(const char *path, bs_display_marker *out);
/* 0, also when there was none; else an errno value. */
int bs_display_marker_remove(const char *path);

typedef enum bs_display_restore {
    BS_DISPLAY_RESTORE_NONE,     /* no marker */
    BS_DISPLAY_RESTORE_DONE,     /* applied; the marker is gone */
    BS_DISPLAY_RESTORE_ALREADY,  /* the output already had that mode; the marker is gone */
    BS_DISPLAY_RESTORE_INVALID,  /* the marker was unreadable; it is gone */
    BS_DISPLAY_RESTORE_FAILED,   /* refused, timed out, or no such mode or output; the marker stays */
} bs_display_restore;

/* Puts back the mode a leftover marker names and waits up to timeout_ms
 * for the answer (blocking; the answer takes about 10 ms on KWin). Writes a
 * one-line account to `detail` for the log. Used by the supervisor and by
 * the app's startup and shutdown. */
bs_display_restore bs_display_restore_marker(bs_display *d, const char *path, int timeout_ms, char *detail,
                                             size_t detail_size);

#endif
