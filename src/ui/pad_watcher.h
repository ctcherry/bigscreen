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
 * The watcher thread is Linux-only (pad_watcher_linux.c). Windows has no
 * pad input to watch (spec module 16): pad_watcher_win32.c starts nothing,
 * so every open pad is polled every BS_PAD_POLL_MS, as an unwatched pad is
 * on Linux. Its hot-plug source is the window's WM_DEVICECHANGE
 * (window_os_win32.c), so idle with no pad open costs nothing there
 * either. When and how often the loop updates the pads: pad_poll_rules.h.
 */
#ifndef BS_UI_PAD_WATCHER_H
#define BS_UI_PAD_WATCHER_H

#include <stdbool.h>
#include <stdint.h>

#include "ui/pad_poll_rules.h"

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
/* Whether a hot-plug source works (pad_poll_rules.h's backstop runs
 * while none does): Linux, inotify on /dev/input in a running watcher;
 * Windows, the window taking WM_DEVICECHANGE. */
bool bs_pad_watcher_hotplug_watched(const bs_pad_watcher *w);
/* How long after a hot-plug the loop checks again, in ms (count in
 * *count). Linux: udev may set a new node's permissions a moment after it
 * appears. Windows: SDL raises its "devices changed" flag 300 ms and 2 s
 * after the message. */
const double *bs_pad_watcher_recheck_ms(int *count);
/* Windows only, from the window's subclass (window_os_win32.c) on the
 * loop thread: whether it takes WM_DEVICECHANGE, and that one came (a
 * hot-plug: wakes the loop). */
void bs_pad_watcher_device_listener(bool on);
void bs_pad_watcher_device_changed(void);
/* The watcher's own wakeups so far (for the idle measurement). */
unsigned long bs_pad_watcher_wakeups(const bs_pad_watcher *w);

#endif
