/*
 * The pads and the mouse in the Platform Loop (ticket 23): SDL's gamepad
 * and mouse events into the core (bs_core_on_pad, bs_core_on_mouse), the
 * pad watcher's wakeups, and the pointer's hiding. The loop owns one.
 *
 * Pads: SDL's gamepad API, Xbox layout; the core maps them (pad_mapper.h).
 * SDL_HINT_AUTO_UPDATE_JOYSTICKS is 0 (set before SDL_Init), so the pads
 * are read, and new ones found, only by SDL_UpdateJoysticks(): on the pad
 * watcher's wake, and as pad_poll_rules.h says (every frame while drawing,
 * every BS_PAD_POLL_MS while a pad the watcher can't see is connected,
 * the rechecks after a hot-plug, and the backstop poll with no hot-plug
 * source).
 *
 * Mouse: the pointer is hit-tested against the last frame's rects
 * (hit.h). Hover moves focus only when the mouse itself moves; left click
 * selects, right click is the Menu, the side (X1) button Back, the wheel
 * scrolls what is under the pointer.
 *
 * Pointer: shown when the mouse moves; hidden BS_POINTER_HIDE_MS after it
 * stops (BS_POINTER_HIDE_PLAYBACK_MS while a playback session is on), and
 * at once on any other input (keys, text, pads).
 */
#ifndef BS_UI_DEVICES_H
#define BS_UI_DEVICES_H

#include <SDL3/SDL.h>
#include <stdbool.h>

#include "core/core.h"

#define BS_POINTER_HIDE_MS 3000.0
#define BS_POINTER_HIDE_PLAYBACK_MS 1000.0

typedef struct bs_devices bs_devices;

/* After SDL_Init with SDL_INIT_GAMEPAD (or without: then no pads). Starts
 * the pad watcher and hides the pointer until the mouse moves. */
bs_devices *bs_devices_start(SDL_Window *window, bool pads);
void bs_devices_stop(bs_devices *d);
/* SDL_INIT_GAMEPAD came up after the start (the loop defers it past the
 * first frame): the pads from now on. */
void bs_devices_enable_pads(bs_devices *d);

/* A pad or mouse event: hands it to the core and returns true; false for
 * any other event (untouched). `fb_w`/`fb_h` are the framebuffer's size,
 * for the hit test. */
bool bs_devices_on_event(bs_devices *d, bs_core *core, const SDL_Event *e, int fb_w, int fb_h, double now_ms);
/* Some other input (a key, typed text): the pointer goes at once. */
void bs_devices_other_input(bs_devices *d);
/* On the loop's wake (bs_ui_wake): if the watcher saw pad input or a
 * hot-plug, SDL_UpdateJoysticks() queues the events. */
void bs_devices_on_wake(bs_devices *d, double now_ms);
/* Once a loop pass: updates the pads while drawing (`drawing`) or when a
 * poll, a hot-plug recheck or the backstop is due, and applies the pointer rule to the
 * model (`playback`: a session is on). */
void bs_devices_pass(bs_devices *d, bool drawing, bool playback, double now_ms);
/* When the loop must wake for the devices (a poll, a recheck, the
 * backstop, the pointer to hide), or -1. */
double bs_devices_next_ms(const bs_devices *d, bool playback);

#endif
