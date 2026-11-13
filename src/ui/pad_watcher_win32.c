/* The pad watcher on Windows; see pad_watcher.h. There is no thread (spec
 * module 16, wayfinder ticket "Input on Windows"): no Windows pad backend
 * wakes SDL_WaitEvent, so SDL_HINT_AUTO_UPDATE_JOYSTICKS stays 0 and the
 * loop polls every open pad every BS_PAD_POLL_MS (devices.c).
 *
 * Hot-plug (review finding UL-1): SDL finds a new pad only inside
 * SDL_UpdateJoysticks, after its own thread has raised a "devices changed"
 * flag 300 ms and 2 s after Windows' device message. The window's subclass
 * (window_os_win32.c) takes WM_DEVICECHANGE and reports it here; the loop
 * wakes, and checks again 350 ms and 2.1 s later (pad_poll_rules.h). With
 * no pad open the loop sleeps until then. Without the subclass the loop
 * falls back to its 3 s backstop poll while no pad is open. */
#include "ui/pad_watcher.h"

#include <stdatomic.h>
#include <stddef.h>

#include "ui/ui.h"

/* Set and read on the loop thread (the subclass runs while it pumps
 * SDL's messages); atomic all the same. */
static atomic_bool listening, changed;

bs_pad_watcher *bs_pad_watcher_start(void) { return NULL; }
void bs_pad_watcher_stop(bs_pad_watcher *w) {}
bool bs_pad_watcher_add(bs_pad_watcher *w, uint32_t id, const char *path) { return false; }
void bs_pad_watcher_remove(bs_pad_watcher *w, uint32_t id) {}
const char *bs_pad_watcher_unwatched_why(void) { return "can't be watched on Windows"; }
bool bs_pad_watcher_take_input(bs_pad_watcher *w) { return false; }
bool bs_pad_watcher_take_hotplug(bs_pad_watcher *w) { return atomic_exchange(&changed, false); }
bool bs_pad_watcher_hotplug_watched(const bs_pad_watcher *w) { return atomic_load(&listening); }

const double *bs_pad_watcher_recheck_ms(int *count)
{
    static const double delays[] = {350, 2100};
    *count = 2;
    return delays;
}

void bs_pad_watcher_device_listener(bool on) { atomic_store(&listening, on); }

void bs_pad_watcher_device_changed(void)
{
    atomic_store(&changed, true);
    bs_ui_wake();
}

unsigned long bs_pad_watcher_wakeups(const bs_pad_watcher *w) { return 0; }
