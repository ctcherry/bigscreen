/* Frame pacing on Windows; see pacer.h. Swap interval 1, as on X11 and
 * gamescope (spec module 16): ADR 0004's frame-callback pacing is
 * Wayland-only, so nothing is ever pending and the loop never stalls.
 *
 * Under DWM, swap interval 1 alone doesn't hold the loop to the display:
 * the driver queues SwapBuffers and returns at once, and only blocks a
 * later frame's GL calls once its queue of frames is full (winbox,
 * GTX 9xx: 16.6 ms of "CPU" per frame spent waiting inside the next
 * frame's draw, and the first frames of each burst queued faster than
 * 60 fps). So after each swap the pacer waits for DWM's next composition
 * with DwmFlush, as Firefox's Windows vsync source does: the next frame
 * starts just after a vblank with the queue empty, and is presented at the
 * one after it.
 *
 * A driver whose SwapBuffers already waited for the vblank needs no
 * second wait (it would halve the rate), so DwmFlush is skipped when a
 * vblank fell inside this SwapBuffers call and the one before
 * (pace_rules.h, from DWM's timing info). Dev: BIGSCREEN_DWM_FLUSH=0
 * turns the wait off, to compare with plain swap interval 1. */
#include "ui/pacer.h"

#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <dwmapi.h>

#include "core/log.h"
#include "core/util.h"
#include "platform/switches.h"
#include "ui/pace_rules.h"

struct bs_pacer {
    bool flush;          /* wait for DWM after each swap */
    LARGE_INTEGER swap0; /* QueryPerformanceCounter before the swap */
    bool warned;         /* DwmFlush failed once: logged */
    bool spanned;        /* the last swap spanned a vblank */
    long swaps, skipped; /* for the exit log line */
};

void bs_pacer_set_observer(bs_pacer *p, void (*fn)(void *user, uint32_t time_ms), void *user) {}
/* No presentation feedback here (DXGI's frame statistics would be the
 * equivalent; GL through WGL has none). */
bool bs_pacer_set_presentation(bs_pacer *p, void (*fn)(void *user, const bs_pacer_presented *pr), void *user)
{
    return false;
}
void bs_pacer_drain(bs_pacer *p, double ms) {}

bs_pacer *bs_pacer_create(SDL_Window *window)
{
    bs_pacer *p = bs_xcalloc(1, sizeof *p);
    if (!SDL_GL_SetSwapInterval(1))
        BS_LOG_W("ui", "swap interval 1 refused: %s", SDL_GetError());
    const char *driver = SDL_GetCurrentVideoDriver();
    bool wanted = bs_switch_on("BIGSCREEN_DWM_FLUSH");
    BOOL composited = FALSE;
    p->flush = wanted && SUCCEEDED(DwmIsCompositionEnabled(&composited)) && composited;
    BS_LOG_I("ui", "%s: swap interval 1%s", driver ? driver : "unknown video driver",
             p->flush  ? ", then DwmFlush after each swap"
             : !wanted ? " (DwmFlush off: BIGSCREEN_DWM_FLUSH=0)"
                       : " (no desktop composition: no DwmFlush)");
    return p;
}

void bs_pacer_destroy(bs_pacer *p)
{
    if (p && p->flush && p->swaps)
        BS_LOG_I("ui", "DwmFlush: skipped after %ld of %ld swaps (it and the swap before spanned a vblank)", p->skipped,
                 p->swaps);
    free(p);
}
bool bs_pacer_owns_frames(const bs_pacer *p) { return false; }

const char *bs_pacer_label(const bs_pacer *p, bool json)
{
    if (json)
        return p->flush ? "swap_interval_1_dwm_flush" : "swap_interval_1";
    return p->flush ? "swap interval 1, then DwmFlush" : "swap interval 1";
}

void bs_pacer_before_swap(bs_pacer *p, double now_ms) { QueryPerformanceCounter(&p->swap0); }

void bs_pacer_after_swap(bs_pacer *p)
{
    if (!p->flush)
        return;
    LARGE_INTEGER swap1;
    QueryPerformanceCounter(&swap1);
    p->swaps++;
    DWM_TIMING_INFO t = {.cbSize = sizeof t};
    bool spanned = SUCCEEDED(DwmGetCompositionTimingInfo(NULL, &t)) &&
                   bs_pace_swap_spans_vblank((int64_t)p->swap0.QuadPart, (int64_t)swap1.QuadPart,
                                             (int64_t)t.qpcVBlank, (int64_t)t.qpcRefreshPeriod);
    if (bs_pace_skip_flush(&p->spanned, spanned)) {
        p->skipped++;
        return; /* SwapBuffers waits for the vblank itself */
    }
    HRESULT hr = DwmFlush();
    if (FAILED(hr) && !p->warned) {
        BS_LOG_W("ui", "DwmFlush failed (0x%08lx): pacing by swap interval 1 alone while it fails",
                 (unsigned long)hr);
        p->warned = true;
    }
}

bool bs_pacer_pending(const bs_pacer *p) { return false; }
double bs_pacer_requested_ms(const bs_pacer *p) { return 0; }
void bs_pacer_forget(bs_pacer *p) { (void)p; }
bool bs_pacer_wait(bs_pacer *p, double deadline_ms) { return true; }
