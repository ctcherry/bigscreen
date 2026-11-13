/*
 * The pad watcher (spec module 15, ADR 0004; ticket 23). SDL runs with
 * SDL_HINT_AUTO_UPDATE_JOYSTICKS=0, so nothing polls the pads behind the
 * loop's back. Instead this thread epolls each open pad's evdev node and
 * inotify on /dev/input (hot-plug), and wakes the loop (bs_ui_wake) once
 * per burst; the loop then calls SDL_UpdateJoysticks(), which reads the
 * events and queues SDL's gamepad events.
 *
 * A pad SDL opens without an evdev node (HIDAPI, hidraw) can't be watched:
 * the loop polls instead while one is connected (bs_pad_watcher_polling).
 * An idle pad on evdev costs no wakeups.
 *
 * The watcher is Linux-only (pad_watcher_linux.c). Windows has no wake to
 * watch (spec module 16): pad_watcher_win32.c starts nothing, so every
 * open pad is polled every BS_PAD_POLL_MS, as an unwatched pad is on
 * Linux, and idle with no pad open costs nothing.
 */
#ifndef BS_UI_PAD_WATCHER_H
#define BS_UI_PAD_WATCHER_H

#include <stdbool.h>
#include <stdint.h>

/* How often the loop updates the pads while one can't be watched. */
#define BS_PAD_POLL_MS 16
/* Hot-plug: udev may set a new node's permissions a moment after it
 * appears, so the loop checks again this long after inotify fires. */
#define BS_PAD_HOTPLUG_RECHECK_MS 500

typedef struct bs_pad_watcher bs_pad_watcher;

/* Starts the thread. NULL (logged) if epoll or the thread can't be had,
 * and always on Windows: the loop then polls while any pad is connected. */
bs_pad_watcher *bs_pad_watcher_start(void);
void bs_pad_watcher_stop(bs_pad_watcher *w);

/* A pad SDL opened (`id` its instance id, `path` SDL_GetJoystickPathForID,
 * may be NULL). False when it can't be watched (no evdev node): the caller
 * polls while it is connected. */
bool bs_pad_watcher_add(bs_pad_watcher *w, uint32_t id, const char *path);
/* Stops watching: marks the pad and pokes the thread, which closes the fd
 * itself (never the caller: a read in flight must not meet a reused fd). */
void bs_pad_watcher_remove(bs_pad_watcher *w, uint32_t id);
/* The same, for an open nonblocking fd (Linux only; takes ownership, closes
 * it on failure). The seam the race test feeds pipes through. */
bool bs_pad_watcher_add_fd(bs_pad_watcher *w, uint32_t id, int fd);
/* Why a pad isn't watched, for the log line "pad <id> <why>: polling ...". */
const char *bs_pad_watcher_unwatched_why(void);

/* On the loop's wake: whether a pad had input since the last call
 * (SDL_UpdateJoysticks is due), and whether /dev/input changed (hot-plug). */
bool bs_pad_watcher_take_input(bs_pad_watcher *w);
bool bs_pad_watcher_take_hotplug(bs_pad_watcher *w);
/* The watcher's own wakeups so far (for the idle measurement). */
unsigned long bs_pad_watcher_wakeups(const bs_pad_watcher *w);

#endif
