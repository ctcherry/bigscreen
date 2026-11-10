/* Frame pacing on Windows; see pacer.h. Swap interval 1, as on X11 and
 * gamescope (spec module 16): ADR 0004's frame-callback pacing is
 * Wayland-only, so nothing is ever pending and the loop never stalls. */
#include "ui/pacer.h"

#include <stdlib.h>

#include "core/log.h"
#include "core/util.h"

struct bs_pacer {
    char unused;
};

void bs_pacer_set_observer(bs_pacer *p, void (*fn)(void *user, uint32_t time_ms), void *user) {}

bs_pacer *bs_pacer_create(SDL_Window *window)
{
    bs_pacer *p = bs_xcalloc(1, sizeof *p);
    if (!SDL_GL_SetSwapInterval(1))
        BS_LOG_W("ui", "swap interval 1 refused: %s", SDL_GetError());
    const char *driver = SDL_GetCurrentVideoDriver();
    BS_LOG_I("ui", "%s: swap interval 1", driver ? driver : "unknown video driver");
    return p;
}

void bs_pacer_destroy(bs_pacer *p) { free(p); }
bool bs_pacer_owns_frames(const bs_pacer *p) { return false; }
void bs_pacer_before_swap(bs_pacer *p, double now_ms) {}
bool bs_pacer_pending(const bs_pacer *p) { return false; }
double bs_pacer_requested_ms(const bs_pacer *p) { return 0; }
bool bs_pacer_wait(bs_pacer *p, double deadline_ms) { return true; }
