/*
 * Frame pacing (ADR 0004 and its amendment).
 *
 * On Wayland bigscreen paces from its own wl_surface.frame callback: swap
 * interval 0, a frame callback requested on a private event queue before
 * each swap, and no new frame until it is answered. Elsewhere (X11,
 * gamescope, and Windows) it is swap interval 1. Per OS (ADR 0012):
 * pacer_linux.c has the Wayland frame callback and the X11 fallback, where
 * the pacer does nothing more; pacer_win32.c adds a DwmFlush after each
 * swap, so DWM's vblank, not the driver's queue, paces the loop.
 *
 * Dev flag BIGSCREEN_FRAMES_IN_FLIGHT=2 (ADR 0004 amendment, ticket 24):
 * the next frame may start while one callback is still unanswered; only
 * two outstanding make it wait. Default 1, the rule above.
 *
 * The stall rule (no answer within 100 ms: stop drawing, poll every 250 ms)
 * is applied by the loop with bs_pacer_wait.
 *
 * Presentation feedback (Wayland's presentation-time, tickets 42 and 43):
 * with --bench, or BIGSCREEN_PRESENTATION=1 for the log alone, every frame
 * also asks the compositor whether it reached the screen, when (and at
 * which vblank), and how (flags: vsync, hardware clock and completion,
 * zero copy = scanned out from our buffer, no composite). It only
 * observes: the pacing is the frame callback's either way. Off, nothing
 * is bound or requested.
 */
#ifndef BS_UI_PACER_H
#define BS_UI_PACER_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#include "ui/pace_rules.h" /* BS_PACE_STALL_MS, BS_PACE_STALLED_POLL_MS */

typedef struct bs_pacer bs_pacer;

/* Picks the mode from SDL's video driver and sets the swap interval. Needs
 * the window's GL context current. */
bs_pacer *bs_pacer_create(SDL_Window *window);
void bs_pacer_destroy(bs_pacer *p);

/* Called for each answered frame callback with the compositor's timestamp
 * (ms); used by --bench to count missed vsyncs. */
void bs_pacer_set_observer(bs_pacer *p, void (*fn)(void *user, uint32_t time_ms), void *user);
/* The protocol's flags (wp_presentation_feedback.kind). */
#define BS_PRESENT_VSYNC 0x1u
#define BS_PRESENT_HW_CLOCK 0x2u
#define BS_PRESENT_HW_COMPLETION 0x4u
#define BS_PRESENT_ZERO_COPY 0x8u

/* One frame's fate. */
typedef struct bs_pacer_presented {
    uint64_t frame;      /* the swap's number: 0 is the first swap after bs_pacer_set_presentation */
    bool presented;      /* false: discarded (replaced before it reached the screen) */
    double time_ms;      /* when it turned to light, ms on CLOCK_MONOTONIC (bs_mono_ms), or -1 on another clock */
    double refresh_ms;   /* the output's refresh period, 0 = unknown */
    uint64_t msc;        /* the output's vblank counter, 0 = none */
    uint32_t flags;      /* BS_PRESENT_* */
} bs_pacer_presented;

/* Asks for presentation feedback on every frame from now on, reported to
 * `fn` (from bs_pacer_wait, bs_pacer_before_swap or bs_pacer_drain). False
 * when there is none (not Wayland, no wp_presentation, Windows). */
bool bs_pacer_set_presentation(bs_pacer *p, void (*fn)(void *user, const bs_pacer_presented *pr), void *user);
/* Hands over the feedback that has come in, waiting up to `ms` for the
 * frames still on their way (the bench's end). */
void bs_pacer_drain(bs_pacer *p, double ms);
/* True when bigscreen owns the frame callback (Wayland). */
bool bs_pacer_owns_frames(const bs_pacer *p);
/* How it paces, for the bench's report ("swap interval 1") or its JSON
 * (`json`: "swap_interval_1"). */
const char *bs_pacer_label(const bs_pacer *p, bool json);
/* Call right before SDL_GL_SwapWindow: requests the next frame callback. */
void bs_pacer_before_swap(bs_pacer *p, double now_ms);
/* Call right after it. Windows: waits for DWM's next composition; nothing
 * elsewhere. */
void bs_pacer_after_swap(bs_pacer *p);
/* A requested callback hasn't been answered yet. */
bool bs_pacer_pending(const bs_pacer *p);
/* When the pending callback was requested. */
double bs_pacer_requested_ms(const bs_pacer *p);
/* Waits until the callback is answered or the monotonic deadline passes
 * (a deadline in the past just polls). True once answered. */
bool bs_pacer_wait(bs_pacer *p, double deadline_ms);
/* Drops the outstanding callbacks, unanswered. Only for the dev aid that
 * hides the window and shows it again (BIGSCREEN_ACTIONS "hide:<ms>"):
 * an unmapped surface's callbacks are never answered, and a remapped one
 * presents nothing until it is drawn, so the loop would stay stalled. */
void bs_pacer_forget(bs_pacer *p);

#endif
