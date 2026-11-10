/* The pad watcher on Windows; see pad_watcher.h. There is none (spec
 * module 16, wayfinder ticket "Input on Windows"): no Windows pad backend
 * wakes SDL_WaitEvent, so SDL_HINT_AUTO_UPDATE_JOYSTICKS stays 0 and the
 * loop polls every open pad every BS_PAD_POLL_MS (devices.c). With no pad
 * open the loop sleeps. */
#include "ui/pad_watcher.h"

#include <stddef.h>

bs_pad_watcher *bs_pad_watcher_start(void) { return NULL; }
void bs_pad_watcher_stop(bs_pad_watcher *w) {}
bool bs_pad_watcher_add(bs_pad_watcher *w, uint32_t id, const char *path) { return false; }
void bs_pad_watcher_remove(bs_pad_watcher *w, uint32_t id) {}
const char *bs_pad_watcher_unwatched_why(void) { return "can't be watched on Windows"; }
bool bs_pad_watcher_take_input(bs_pad_watcher *w) { return false; }
bool bs_pad_watcher_take_hotplug(bs_pad_watcher *w) { return false; }
unsigned long bs_pad_watcher_wakeups(const bs_pad_watcher *w) { return 0; }
