/*
 * The display-mode marker (ADR 0006): before every refresh-rate switch the
 * app writes the mode the display had before the first one, and deletes
 * the marker once that mode is back. Whoever finds it left over puts that
 * mode back (display/backstop.h): the Supervisor after the app exits
 * (cli/watcher.h, Linux), and the app at startup, as a backstop for when
 * the Supervisor itself was killed. The same rules hold on every OS.
 *
 * It lives at <cache dir>/display-mode (the cache dir is
 * $XDG_CACHE_HOME/bigscreen, the same folder inside the Flatpak as on the
 * host). The format is a few key=value lines, unknown keys ignored:
 *
 *     # bigscreen: the display mode to put back (ADR 0006)
 *     version=1
 *     display=HDMI-A-2
 *     width=3840
 *     height=2160
 *     refresh_mhz=60000
 *
 * `display` is the Display's name as the OS gives it (display_os.h): the
 * Wayland output name on Linux, the CCD friendly name on Windows. Where
 * the Display's id differs from it (Windows: the device), a `device=` line
 * follows `display` with the id (Codex PX-3: two TVs of one model share a
 * friendly name):
 *
 *     display=KYREL-AVR
 *     device=\\.\DISPLAY2
 *
 * When bigscreen turns HDR on (ticket 03, ADR 0014), `hdr=` and `wcg=`
 * lines (on or off) record the output's HDR and wide colour gamut to put
 * back; without them the restore leaves both as they are:
 *
 *     hdr=off
 *     wcg=off
 *
 * The Display is looked up by `device`, else (no such device any more, or
 * a marker from before, with no `device` line) by `display`, which with
 * two Displays of that name is the first Windows lists; putting a Display
 * back that wasn't switched leaves it at its own desktop mode. Markers
 * written before `display` was added carry `output=` (the Wayland output
 * name) instead, or no name at all; both are still read, and no name means
 * the default Display.
 *
 * Plain C over libc, like the rest of src/display/.
 */
#ifndef BS_DISPLAY_MARKER_H
#define BS_DISPLAY_MARKER_H

#include <stddef.h>
#include <stdint.h>

#include "display/display_os.h"

#define BS_DISPLAY_MARKER_FILE "display-mode"

typedef struct bs_display_marker {
    char display[BS_DISPLAY_NAME_MAX]; /* "" = the default Display */
    char device[BS_DISPLAY_NAME_MAX];  /* the Display's id where it differs from `display`; "" = none */
    int32_t width;
    int32_t height;
    int32_t refresh_mhz;
    /* HDR output (ticket 03): the HDR and wide colour gamut to put back,
     * BS_DISPLAY_FLAG_ON/OFF; KEEP (0) when bigscreen didn't change them
     * (no line: markers from before, and switches of the rate alone). */
    uint8_t hdr;
    uint8_t wcg;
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

#endif
