/*
 * What the loop keeps awake, and when (ticket 65). Pure, so tests/ui/
 * runs it on every OS; loop.c carries it out with SDL and keep_awake_os.h.
 *
 *   - A playback session (spec story 33, v1 ticket 12): any phase but OFF.
 *   - `--bench`: its whole run, so the screensaver or the display's sleep
 *     can't cut into a phase (winbox's 60 s Mystify did, ticket 65).
 *   - Otherwise (browsing) nothing: the TV sleeps as the OS says
 *     (SDL_HINT_VIDEO_ALLOW_SCREENSAVER).
 *
 * Three holds:
 *   screensaver  SDL_DisableScreenSaver. Linux: the screensaver D-Bus (or
 *                the portal's) idle inhibit, which holds off dimming, the
 *                lock and the display's sleep. Windows: ES_DISPLAY_REQUIRED,
 *                and SDL swallows SC_SCREENSAVE and SC_MONITORPOWER.
 *   display      Windows ES_DISPLAY_REQUIRED (keep_awake_win32.c).
 *   system       Windows ES_SYSTEM_REQUIRED: the PC doesn't sleep.
 *
 * The bench's standby phase with BIGSCREEN_BENCH_DPMS turns the display off
 * itself: the display hold is let go first, so nothing argues with the off;
 * the screensaver and system holds stay (an explicit off isn't the idle
 * timeout they hold off).
 */
#ifndef BS_UI_KEEP_AWAKE_H
#define BS_UI_KEEP_AWAKE_H

#include <stdbool.h>

typedef struct bs_keep_awake {
    bool screensaver;
    bool display;
    bool system;
} bs_keep_awake;

/* `playing`: a playback session; `bench`: --bench runs; `display_off`: the
 * bench is turning the display off (its standby phase). */
bs_keep_awake bs_keep_awake_want(bool playing, bool bench, bool display_off);
bool bs_keep_awake_same(bs_keep_awake a, bs_keep_awake b);
/* Anything held. */
bool bs_keep_awake_any(bs_keep_awake k);

#endif
