/*
 * When the loop calls SDL_UpdateJoysticks, and when it wakes for the pads
 * (ADR 0004; review finding UL-1). Pure, so tests/ui/ runs it on every OS;
 * devices.c carries it out.
 *
 * SDL_HINT_AUTO_UPDATE_JOYSTICKS is 0, so SDL reads the pads and finds new
 * ones only inside SDL_UpdateJoysticks(). It is called:
 *
 *   - every frame while drawing, if a pad is open;
 *   - every BS_PAD_POLL_MS while an open pad can't be watched (HIDAPI on
 *     Linux, every pad on Windows), from the pass that first sees it;
 *   - at each hot-plug recheck: a hot-plug source (inotify on /dev/input
 *     on Linux, WM_DEVICECHANGE on Windows) reports a change, and the
 *     loop checks again after each of the OS's delays
 *     (bs_pad_watcher_recheck_ms), because the new pad becomes visible to
 *     SDL a little later (udev's permissions; SDL's own 300 ms and 2 s
 *     timers on Windows). A later report replaces the pending rechecks;
 *   - the backstop: every BS_PAD_ENUM_POLL_MS while pads are on, there is
 *     no working hot-plug source and no poll is running (no unwatched pad
 *     open), so a pad that connects then is still found. SDL's own 3 s
 *     enumeration poll, which the hint turns off, does the same.
 *
 * Calling it on the watcher's own wake (pad input, a hot-plug) is
 * devices.c's, outside these rules.
 */
#ifndef BS_UI_PAD_POLL_RULES_H
#define BS_UI_PAD_POLL_RULES_H

#include <stdbool.h>

/* How often the loop updates the pads while one can't be watched. */
#define BS_PAD_POLL_MS 16
/* The backstop with no hot-plug source. */
#define BS_PAD_ENUM_POLL_MS 3000
/* At most this many rechecks after one hot-plug report. */
#define BS_PAD_MAX_RECHECKS 2

typedef struct bs_pad_poll {
    double next_poll_ms; /* the unwatched-pad poll; -1 = not running */
    double next_enum_ms; /* the backstop; -1 = not running */
    double recheck_ms[BS_PAD_MAX_RECHECKS]; /* -1 = none */
} bs_pad_poll;

/* What a pass knows. */
typedef struct bs_pad_poll_in {
    bool pads_on;        /* SDL_INIT_GAMEPAD is up */
    bool drawing;        /* this pass draws a frame */
    bool hotplug_source; /* something reports pads arriving */
    int open;            /* open pads */
    int unwatched;       /* open pads the watcher can't see */
    double now_ms;
} bs_pad_poll_in;

/* Nothing running, nothing pending. */
void bs_pad_poll_init(bs_pad_poll *p);
/* A hot-plug was reported at `now_ms`: rechecks at now + each of
 * `delays` (up to BS_PAD_MAX_RECHECKS; a delay <= 0 ends the list),
 * replacing any still pending. */
void bs_pad_poll_hotplug(bs_pad_poll *p, double now_ms, const double *delays, int count);
/* Once a loop pass: whether SDL_UpdateJoysticks is due now. Moves the
 * timers on. */
bool bs_pad_poll_pass(bs_pad_poll *p, const bs_pad_poll_in *in);
/* When the loop must wake for the pads next, or -1. After a pass with the
 * same inputs. */
double bs_pad_poll_next_ms(const bs_pad_poll *p, const bs_pad_poll_in *in);

#endif
